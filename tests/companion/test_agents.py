"""Runs, approvals and the assistant, with fakes at the adapter boundary."""

from __future__ import annotations

import asyncio
import json
from pathlib import Path
from typing import Any

import pytest
from conftest import Connect, FakeAgent, FakeBackend, until

from pocketos_companion.agents.base import AgentInfo, InfoCache, RunHandle
from pocketos_companion.agents.runs import Run
from pocketos_companion.capabilities import ALL
from pocketos_companion.events import EventLog
from pocketos_companion.service import Service
from pocketos_companion.testclient import CallError, Client


async def start(client: Client, project: str, text: str = "hello", **extra: Any) -> str:
    return (await client.call("agent.start", agent="claude", project=project, text=text, **extra))["run"]


async def collect(client: Client, last: str = "state") -> list[dict[str, Any]]:
    """Events of a run until it ends."""
    events = []
    while True:
        e = await client.event("agent.event")
        events.append(e)
        if e["kind"] == "state" and e["state"] in ("done", "failed", "cancelled"):
            return events


async def refused(client: Client, method: str, **params: Any) -> str:
    with pytest.raises(CallError) as e:
        await client.call(method, **params)
    return e.value.code


async def test_a_run_from_start_to_end(client: Client, agent: FakeAgent, project: str, tmp_path: Path) -> None:
    run = await start(client, project)
    attached = await client.call("agent.attach", run=run, **{"from": 1})
    assert attached["run"] == run
    events = await collect(client)
    assert [e["n"] for e in events] == list(range(1, len(events) + 1))
    assert [e["kind"] for e in events] == ["state", "state", "text", "result", "state"]
    assert [e["state"] for e in events if e["kind"] == "state"] == ["starting", "working", "done"]
    assert events[1]["session"] == "s-1" and events[2]["text"] == "you said hello"
    assert agent.started == [(str((tmp_path / "project").resolve()), "hello", None)]
    listed = (await client.call("agent.runs"))["runs"]
    assert listed[0]["state"] == "done" and listed[0]["last_n"] == len(events) and listed[0]["title"] == "hello"


async def test_listing(client: Client, project: str) -> None:
    listed = (await client.call("agent.list"))["agents"][0]
    assert listed["available"] is True and set(listed["can"]) == {"resume", "cancel", "approve", "usage"}
    assert len((await client.call("agent.sessions", agent="claude", project=project))["sessions"]) == 20
    messages = (await client.call("agent.history", agent="claude", project=project, session="s-1"))["messages"]
    assert len(messages) == 20 and messages[-1]["text"].startswith("29 ")
    assert (await client.call("agent.usage", agent="claude"))["available"] is False


async def test_only_approved_projects(service: Service, client: Client, agent: FakeAgent, project: str) -> None:
    for bad in ("nope", str(service.config_dir), "../x"):
        assert await refused(client, "agent.start", agent="claude", project=bad, text="x") in ("not_found", "bad_request")
    service.config.remove("projects", project)
    assert await refused(client, "agent.start", agent="claude", project=project, text="x") == "not_found"
    assert agent.started == []


async def test_unavailable_agents(service: Service, client: Client, agent: FakeAgent, project: str) -> None:
    agent.reason = "not signed in"
    assert await refused(client, "agent.start", agent="claude", project=project, text="x") == "unavailable"
    agent.reason = None
    service.config.current.agents["claude"] = False
    assert await refused(client, "agent.start", agent="claude", project=project, text="x") == "unavailable"
    assert (await client.call("agent.list"))["agents"][0]["available"] is False
    assert await refused(client, "agent.start", agent="gpt", project=project, text="x") == "not_found"


async def test_run_survives_a_lost_link(service: Service, connect: Connect, agent: FakeAgent, project: str) -> None:
    go = asyncio.Event()

    async def script(run: RunHandle, prompt: str) -> bool:
        run.set_session("s")
        run.text("before")
        await go.wait()
        run.text("after")
        return True

    agent.script = script
    first = await connect(set(ALL))
    run = await start(first, project)
    await first.call("agent.attach", run=run, **{"from": 1})
    seen = [await first.event("agent.event") for _ in range(3)]
    assert seen[-1]["text"] == "before"
    first.writer.transport.abort()
    go.set()
    await until(lambda: not service.runs.get(run).active)
    second = await connect(creds=first.creds)
    await second.call("agent.attach", run=run, **{"from": seen[-1]["n"] + 1})
    rest = await collect(second)
    assert rest[0]["n"] == 4 and rest[0]["text"] == "after" and rest[-1]["state"] == "done"


async def test_text_is_coalesced_and_clean(client: Client, agent: FakeAgent, project: str) -> None:
    async def script(run: RunHandle, prompt: str) -> bool:
        run.set_session("s")
        for i in range(300):
            run.text(f"\x1b[3{i % 8}m{i} ")
            await asyncio.sleep(0.002)
        return True

    agent.script = script
    run = await start(client, project)
    await client.call("agent.attach", run=run, **{"from": 1})
    texts = [e["text"] for e in await collect(client) if e["kind"] == "text"]
    assert "".join(texts) == "".join(f"{i} " for i in range(300))
    assert len(texts) < 70  # 300 pieces


async def test_large_text_is_split(client: Client, agent: FakeAgent, project: str) -> None:
    blob = "\"\n\u00e9" * 10000

    async def script(run: RunHandle, prompt: str) -> bool:
        run.text(blob)
        return True

    agent.script = script
    run = await start(client, project)
    await client.call("agent.attach", run=run, **{"from": 1})
    assert "".join(e["text"] for e in await collect(client) if e["kind"] == "text") == blob


async def test_event_ring_is_bounded() -> None:
    log = EventLog(max_events=500)
    for i in range(1200):
        log.emit("tool", i=i)
    assert log.last_n == 1200 and len(log._events) == 500
    first = log.next_from(1)
    assert first is not None and first["n"] == 701
    assert log.next_from(1000)["n"] == 1000 and log.next_from(1201) is None  # type: ignore[index]


def asks(detail: str, seen: list[bool]) -> Any:
    async def script(run: RunHandle, prompt: str) -> bool:
        run.set_session("s")
        run.tool("t1", "Shell", detail, "running")
        seen.append(await run.approve("Run a command", detail))
        run.tool("t1", "", "", "ok" if seen[-1] else "error")
        return True

    return script


@pytest.mark.parametrize("decision", ["allow", "deny"])
async def test_approval(service: Service, client: Client, agent: FakeAgent, project: str, decision: str) -> None:
    seen: list[bool] = []
    agent.script = asks("rm -rf \u202ebuild", seen)
    run = await start(client, project)
    await client.call("agent.attach", run=run, **{"from": 1})
    while (e := await client.event("agent.event"))["kind"] != "approval":
        pass
    assert e["detail"] == "rm -rf \\u202ebuild" and 295 <= e["expires_in"] <= 300
    assert service.runs.get(run).state == "waiting"
    await client.call("agent.approve", run=run, req=e["req"], decision=decision)
    done = await client.event("agent.event")
    assert (done["kind"], done["decision"], done["by"]) == ("approval_done", decision, "device")
    await collect(client)
    assert seen == [decision == "allow"]
    assert await refused(client, "agent.approve", run=run, req=e["req"], decision="allow") == "not_found"
    assert "rm -rf" not in json.dumps(service.audit.tail(50))


async def test_approval_needs_its_own_capability(
    service: Service, connect: Connect, agent: FakeAgent, project: str
) -> None:
    seen: list[bool] = []
    agent.script = asks("ls", seen)
    client = await connect()
    run = await start(client, project)
    approval = await until(lambda: next(iter(service.runs.get(run).approvals.values()), None))
    assert await refused(client, "agent.approve", run=run, req=approval.req, decision="allow") == "denied"
    service.runs.get(run).decide(approval.req, False, "computer")
    await until(lambda: seen == [False])


async def test_unanswered_approval_is_denied(service: Service, client: Client, agent: FakeAgent, project: str) -> None:
    service.runs._timeout = 0.3
    seen: list[bool] = []
    agent.script = asks("ls", seen)
    run = await start(client, project)
    await client.call("agent.attach", run=run, **{"from": 1})
    done = [e for e in await collect(client) if e["kind"] == "approval_done"]
    assert seen == [False] and done[0]["by"] == "timeout" and done[0]["decision"] == "deny"


async def test_replayed_approval_shows_the_time_left() -> None:
    run = Run("claude", "p", "x", None, 300)
    task = asyncio.create_task(run.approve("t", "d"))
    await asyncio.sleep(0)
    approval = next(iter(run.approvals.values()))
    approval.expires_at -= 250
    event = run.log.next_from(3)
    assert event is not None and event["kind"] == "approval" and event["expires_in"] == 300
    assert 48 <= run.render(event)["expires_in"] <= 50
    run.decide(approval.req, True, "device")
    assert await task is True
    assert run.render(event)["expires_in"] == 0


async def test_long_approval_says_that_it_is_cut() -> None:
    run = Run("claude", "p", "x", None, 300)
    task = asyncio.create_task(run.approve("t", "echo " + "x" * 20000))
    await asyncio.sleep(0)
    approval = next(iter(run.approvals.values()))
    assert approval.detail.startswith("[Cut: ") and len(approval.detail) < 6200
    run.request_cancel("device")
    assert await task is False


async def test_cancel(service: Service, client: Client, agent: FakeAgent, project: str) -> None:
    async def script(run: RunHandle, prompt: str) -> bool:
        run.set_session("s")
        run.tool("t", "Shell", "sleep", "running")
        await run.cancelled.wait()
        return False

    agent.script = script
    run = await start(client, project)
    await client.call("agent.attach", run=run, **{"from": 1})
    await client.call("agent.cancel", run=run)
    events = await collect(client)
    assert events[-1]["state"] == "cancelled" and events[-2]["status"] == "error"
    assert not any(e["kind"] == "error" for e in events)
    await client.call("agent.cancel", run=run)  # harmless


async def test_cancel_while_waiting_for_approval(client: Client, agent: FakeAgent, project: str) -> None:
    seen: list[bool] = []
    agent.script = asks("ls", seen)
    run = await start(client, project)
    await client.call("agent.attach", run=run, **{"from": 1})
    while (await client.event("agent.event"))["kind"] != "approval":
        pass
    await client.call("agent.cancel", run=run)
    assert (await collect(client))[-1]["state"] == "cancelled" and seen == [False]


async def test_cancel_forces_an_adapter_that_hangs(
    service: Service, client: Client, agent: FakeAgent, project: str
) -> None:
    async def script(run: RunHandle, prompt: str) -> bool:
        await asyncio.sleep(60)
        return True

    agent.script = script
    service.runs._grace = 0.2
    run = await start(client, project)
    await client.call("agent.cancel", run=run)
    await until(lambda: service.runs.get(run).state == "cancelled")


async def test_crash_in_an_adapter(client: Client, agent: FakeAgent, project: str) -> None:
    async def script(run: RunHandle, prompt: str) -> bool:
        raise ValueError("secret detail")

    agent.script = script
    run = await start(client, project)
    await client.call("agent.attach", run=run, **{"from": 1})
    events = await collect(client)
    assert events[-1]["state"] == "failed" and "secret detail" not in json.dumps(events)


async def test_limits_on_runs(service: Service, client: Client, agent: FakeAgent, project: str) -> None:
    async def script(run: RunHandle, prompt: str) -> bool:
        await run.cancelled.wait()
        return False

    agent.script = script
    await start(client, project, session="same")
    assert await refused(client, "agent.start", agent="claude", project=project, text="x", session="same") == "busy"
    for _ in range(3):
        await start(client, project)
    assert await refused(client, "agent.start", agent="claude", project=project, text="x") == "busy"
    for r in service.runs.runs.values():
        r.request_cancel("device")
    await until(lambda: not any(r.active for r in service.runs.runs.values()))
    agent.script = agent.echo
    for i in range(25):
        await service.runs.start("claude", project, f"{i}", None, "d")
        await until(lambda: not any(r.active for r in service.runs.runs.values()))
    assert len(service.runs.runs) == 20 and service.runs.list()[0]["title"] == "24"


async def test_notifications_go_to_devices_that_are_not_watching(
    service: Service, client: Client, agent: FakeAgent, project: str
) -> None:
    await start(client, project, "tidy up")
    note = await client.event("notify")
    assert note["title"] == "Fake Agent finished" and note["body"] == "tidy up" and note["level"] == "success"


async def test_prompts_are_not_logged(service: Service, client: Client, project: str) -> None:
    await start(client, project, "my private prompt")
    entry = next(e for e in service.audit.tail(20) if e["event"] == "agent.start")
    assert entry["prompt_chars"] == 17 and "private" not in json.dumps(service.audit.tail(20))


async def test_assistant(client: Client, backend: FakeBackend) -> None:
    models = (await client.call("assistant.models"))["backends"]
    assert models[0]["models"] == ["default", "small"]
    for expected in (None, "chat-1"):  # the second question continues the chat
        run = (await client.call("assistant.ask", chat="c", text="hi", model="small"))["run"]
        events = [await client.event("assistant.event") for _ in range(2)]
        assert [(e["run"], e["n"], e["kind"]) for e in events] == [(run, 1, "text"), (run, 2, "done")]
        assert backend.seen[-1] == ("hi", expected, "small")
    await client.call("assistant.reset", chat="c")
    await client.call("assistant.ask", chat="c", text="hi")
    await client.event("assistant.event")
    assert backend.seen[-1][1] is None
    assert await refused(client, "assistant.ask", chat="c", text="hi", model="huge") == "not_found"
    assert await refused(client, "assistant.ask", chat="c", text="hi", backend="other") == "not_found"


async def test_assistant_cancel_and_lost_link(service: Service, client: Client, backend: FakeBackend) -> None:
    backend.hang = True
    run = (await client.call("assistant.ask", chat="c", text="hi"))["run"]
    await client.call("assistant.cancel", run=run)
    assert [(await client.event("assistant.event"))["kind"] for _ in range(2)] == ["text", "done"]
    await client.call("assistant.ask", chat="c", text="hi")
    client.writer.transport.abort()
    await until(lambda: not service.assistant._active)


async def test_agent_checks_are_shared_and_do_not_block() -> None:
    calls = 0
    go = asyncio.Event()

    async def probe() -> AgentInfo:
        nonlocal calls
        calls += 1
        await go.wait()
        return AgentInfo(calls > 1, None if calls > 1 else "Not signed in")

    cache = InfoCache(probe)
    waiting = [asyncio.create_task(cache.get()) for _ in range(5)]
    await asyncio.sleep(0.01)
    go.set()
    assert [i.reason for i in await asyncio.gather(*waiting)] == ["Not signed in"] * 5 and calls == 1
    go.clear()
    cache._until = 0
    assert (await asyncio.wait_for(cache.get(), 0.1)).available is False  # the old answer, at once
    go.set()
    await until(lambda: cache._task is None)
    assert (await cache.get()).available is True and calls == 2
