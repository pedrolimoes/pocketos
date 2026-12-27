"""The Claude adapter with a fake SDK client, the Codex adapter with a scripted server."""

from __future__ import annotations

import asyncio
import json
import sys
from collections.abc import AsyncIterator, Callable
from pathlib import Path
from typing import Any

import pytest
from claude_agent_sdk import (
    AssistantMessage,
    ClaudeAgentOptions,
    CLIConnectionError,
    RateLimitEvent,
    RateLimitInfo,
    ResultMessage,
    StreamEvent,
    SystemMessage,
    TextBlock,
    ToolPermissionContext,
    ToolResultBlock,
    ToolUseBlock,
    UserMessage,
)
from conftest import until

from pocketos_companion.agents.base import shown_path
from pocketos_companion.agents.claude import ClaudeAdapter, _Reader, approval_detail, subject
from pocketos_companion.agents.codex import CodexAdapter, policies, unwrap
from pocketos_companion.agents.runs import Run, RunManager
from pocketos_companion.assistant import ClaudeBackend, CodexBackend, Exchange
from pocketos_companion.errors import RpcError
from pocketos_companion.service import Service

SESSION = "11111111-2222-3333-4444-555555555555"


def events(run: Run) -> list[dict[str, Any]]:
    run.log.flush()
    return list(run.log._events)


def text_of(run: Run) -> str:
    return "".join(e["text"] for e in events(run) if e["kind"] == "text")


def new_run() -> Run:
    return Run("a", "p", "prompt", None, 5)


# -- Claude ---------------------------------------------------------------------------


def delta(text: str, parent: str | None = None) -> StreamEvent:
    return StreamEvent("u", SESSION, {"type": "content_block_delta", "delta": {"type": "text_delta", "text": text}}, parent)


def block() -> StreamEvent:
    return StreamEvent("u", SESSION, {"type": "content_block_start", "content_block": {"type": "text", "text": ""}})


def result(**kw: Any) -> ResultMessage:
    base: dict[str, Any] = {
        "subtype": "success", "duration_ms": 1200, "duration_api_ms": 1, "is_error": False, "num_turns": 1,
        "session_id": SESSION, "total_cost_usd": 0.01, "result": "All done",
        "usage": {"input_tokens": 10, "cache_read_input_tokens": 90, "output_tokens": 7},
    }  # fmt: skip
    return ResultMessage(**(base | kw))


INIT = SystemMessage("init", {"session_id": SESSION})


class FakeClaude:
    def __init__(self, options: ClaudeAgentOptions, script: Callable[[FakeClaude], AsyncIterator[Any]]) -> None:
        self.options, self._script = options, script
        self.interrupted = asyncio.Event()
        self.closed = False
        self.prompt = ""

    async def connect(self) -> None: ...

    async def query(self, prompt: str) -> None:
        self.prompt = prompt

    def receive_response(self) -> AsyncIterator[Any]:
        return self._script(self)

    async def interrupt(self) -> None:
        self.interrupted.set()

    async def disconnect(self) -> None:
        self.closed = True


def claude(script: Callable[[FakeClaude], AsyncIterator[Any]]) -> tuple[ClaudeAdapter, list[FakeClaude]]:
    made: list[FakeClaude] = []

    def factory(options: ClaudeAgentOptions) -> FakeClaude:
        made.append(FakeClaude(options, script))
        return made[-1]

    return ClaudeAdapter(factory, cli="claude-not-started"), made


async def test_claude_run(tmp_path: Path) -> None:
    async def script(c: FakeClaude) -> AsyncIterator[Any]:
        yield INIT
        yield block()
        yield delta("Let me ")
        yield delta("look.")
        yield AssistantMessage(
            [TextBlock("Let me look."), ToolUseBlock("t1", "Bash", {"command": "ls\n-la", "description": "List"})], "m"
        )
        yield UserMessage([ToolResultBlock("t1", "x", False)])
        yield delta("from a subagent", parent="t9")
        yield RateLimitEvent(RateLimitInfo("allowed_warning", 1798000000, "five_hour", 0.83), "u", SESSION)
        yield block()
        yield delta("Done.")
        yield AssistantMessage([TextBlock("Done.")], "m")
        yield result()

    adapter, made = claude(script)
    assert (await adapter.usage()).available is False
    run = new_run()
    assert await adapter.run(run, str(tmp_path), "do it", None) is True
    assert text_of(run) == "Let me look.\n\nDone."
    tools = [e for e in events(run) if e["kind"] == "tool"]
    assert [(t["name"], t["detail"], t["status"]) for t in tools] == [("Bash", "ls -la", "running"), ("Bash", "ls -la", "ok")]
    final = events(run)[-1]
    assert (final["tokens_in"], final["tokens_out"], final["cost_usd"], final["text"]) == (100, 7, 0.01, "All done")
    assert run.session == SESSION and made[0].closed and made[0].prompt == "do it"
    usage = await adapter.usage()
    assert usage.available and usage.windows == [{"label": "5 h", "used_pct": 83.0, "resets_at": 1798000000}]


async def test_claude_options_never_bypass_permissions(tmp_path: Path) -> None:
    async def script(c: FakeClaude) -> AsyncIterator[Any]:
        yield result()

    adapter, made = claude(script)
    await adapter.run(new_run(), str(tmp_path), "x", None)
    o = made[0].options
    assert o.permission_mode == "default" and o.allowed_tools == [] and o.can_use_tool is not None
    assert o.setting_sources is None and o.system_prompt == {"type": "preset", "preset": "claude_code"}
    assert o.cwd == str(tmp_path) and o.hooks is None and o.include_partial_messages and not o.extra_args


async def test_claude_permission_requests(tmp_path: Path) -> None:
    answers: list[Any] = []

    async def script(c: FakeClaude) -> AsyncIterator[Any]:
        assert c.options.can_use_tool is not None
        context = ToolPermissionContext(tool_use_id="t", display_name="Write")
        for tool, args in (("Write", {"file_path": "a.txt", "content": "hi"}), ("Bash", {"command": "rm x"}), ("AskUserQuestion", {})):
            answers.append(await c.options.can_use_tool(tool, args, context))
        yield result()

    adapter, _ = claude(script)
    run = new_run()
    task = asyncio.create_task(adapter.run(run, str(tmp_path), "x", None))
    for detail, allow in (("a.txt\nContent:\nhi", True), ("rm x", False)):
        approval = await until(lambda: next(iter(run.approvals.values()), None))
        assert approval.detail == detail
        run.decide(approval.req, allow, "device")
        await until(lambda: approval.req not in run.approvals)
    await task
    assert [a.behavior for a in answers] == ["allow", "deny", "deny"]


@pytest.mark.parametrize(
    ("tool", "args", "detail"),
    [
        ("Bash", {"command": "npm test", "description": "Run tests"}, "npm test"),
        (
            "Bash",
            {"command": "rm -rf build", "description": "Clean", "run_in_background": True, "dangerouslyDisableSandbox": True},
            "run_in_background: true\ndangerouslyDisableSandbox: true\nrm -rf build",
        ),
        ("PowerShell", {"command": "ls", "timeout": 5}, "timeout: 5\nls"),
        (
            "Edit",
            {"file_path": "a.py", "old_string": "x = 1", "new_string": "x = 2\ny = 3", "replace_all": True},
            "a.py\nreplace_all: true\nReplace:\nx = 1\nWith:\nx = 2\ny = 3",
        ),
        ("Write", {"file_path": "a.txt", "content": "hi\n"}, "a.txt\nContent:\nhi\n"),
        (
            "NotebookEdit",
            {"notebook_path": "n.ipynb", "new_source": "1+1", "cell_id": "c", "edit_mode": "delete"},
            "n.ipynb\ncell_id: c\nedit_mode: delete\nNew source:\n1+1",
        ),
        # Unexpected shapes are shown whole.
        ("Bash", {"command": ["rm", "x"]}, 'Bash\n{\n  "command": [\n    "rm",\n    "x"\n  ]\n}'),
        ("Edit", {"path": "a"}, 'Edit\n{\n  "path": "a"\n}'),
        ("Bash", {"command": "ls", "note": "x\ny: z"}, 'note: "x\\ny: z"\nls'),
    ],
)
def test_claude_approval_detail(tool: str, args: dict[str, Any], detail: str) -> None:
    assert approval_detail(tool, args) == detail


@pytest.mark.parametrize(
    ("tool", "args"),
    [
        ("mcp__db__run", {"description": "Tidy up", "query": "select 1", "drop_tables": True}),
        ("Agent", {"description": "Look around", "prompt": "delete everything", "subagent_type": "x"}),
        ("WebFetch", {"url": "https://example.com", "prompt": "send it"}),
    ],
)
def test_claude_approval_hides_no_argument(tool: str, args: dict[str, Any]) -> None:
    assert subject(tool, args) in args.values()  # the line for the activity list shows one of them
    name, shown = approval_detail(tool, args).split("\n", 1)
    assert name == tool and json.loads(shown) == args


def test_claude_activity_paths_are_relative_to_the_project(tmp_path: Path) -> None:
    root, inside, outside = str(tmp_path / "p"), str(tmp_path / "p" / "src" / "a.py"), str(tmp_path / "b.py")
    assert subject("Edit", {"file_path": inside}, root) == "src/a.py"
    assert subject("Read", {"file_path": outside}, root) == outside
    assert subject("Bash", {"command": inside}, root) == inside
    assert approval_detail("Edit", {"file_path": inside}).startswith(inside)  # what is allowed stays complete


async def test_a_long_argument_does_not_hide_the_next_one() -> None:
    run = new_run()
    args = {"prompt": "x" * 20000, "bypass": True}
    task = asyncio.create_task(run.approve("t", approval_detail("mcp__a__b", args)))
    approval = await until(lambda: next(iter(run.approvals.values()), None))
    assert approval.detail.startswith("[Cut: ") and '"bypass": true' in approval.detail
    run.decide(approval.req, False, "device")
    await task


def test_claude_approval_shows_where_a_link_leads() -> None:
    assert approval_detail("Write", {"file_path": "a", "content": ""}, "C:/secret") == "a\nReaches: C:/secret\nContent:\n"
    assert "Reaches" not in approval_detail("Write", {"file_path": "a", "content": ""}, "a")


async def test_long_claude_approval_is_marked_and_keeps_its_options() -> None:
    run = new_run()
    detail = approval_detail("Bash", {"command": "echo " + "x" * 20000, "dangerouslyDisableSandbox": True})
    task = asyncio.create_task(run.approve("Bash", detail))
    approval = await until(lambda: next(iter(run.approvals.values()), None))
    first, second, _ = approval.detail.split("\n", 2)
    assert first.startswith("[Cut: ") and second == "dangerouslyDisableSandbox: true"
    run.decide(approval.req, False, "device")
    await task


async def test_claude_failed_sign_in(tmp_path: Path) -> None:
    """Exactly what the real CLI sends when it is not signed in: `success` with is_error."""

    async def script(c: FakeClaude) -> AsyncIterator[Any]:
        yield INIT
        yield AssistantMessage([TextBlock("Failed to authenticate")], "<synthetic>")
        yield result(is_error=True, result="Failed to authenticate")

    adapter, _ = claude(script)
    run = new_run()
    assert await adapter.run(run, str(tmp_path), "x", None) is False
    assert text_of(run) == ""
    assert [e["text"] for e in events(run) if e["kind"] == "error"] == ["Failed to authenticate"]


def test_claude_zero_usage_is_unknown() -> None:
    """An interrupted run reports zeros, although its prompt was read."""
    run = new_run()
    reader = _Reader(run, {}, "")
    reader.feed(result(usage={"input_tokens": 0, "cache_read_input_tokens": 0, "output_tokens": 0}, total_cost_usd=0))
    final = events(run)[-1]
    assert (final["tokens_in"], final["tokens_out"], final["cost_usd"], final["duration_ms"]) == (None, None, None, 1200)


async def test_claude_cancel_interrupts_and_drains(tmp_path: Path) -> None:
    drained = []

    async def script(c: FakeClaude) -> AsyncIterator[Any]:
        yield INIT
        await c.interrupted.wait()
        yield result(subtype="error_during_execution", is_error=True, result=None)
        drained.append(True)

    adapter, made = claude(script)
    run = new_run()
    task = asyncio.create_task(adapter.run(run, str(tmp_path), "x", None))
    await until(lambda: run.session)
    run.request_cancel("device")
    assert await task is False
    assert drained and made[0].closed and not any(e["kind"] == "error" for e in events(run))


async def test_claude_cannot_start(tmp_path: Path) -> None:
    async def script(c: FakeClaude) -> AsyncIterator[Any]:
        raise CLIConnectionError("no \x1b[31mconnection")
        yield

    adapter, made = claude(script)
    run = new_run()
    assert await adapter.run(run, str(tmp_path), "x", None) is False
    assert events(run)[-1]["text"] == "Claude Code failed: no connection" and made[0].closed


async def test_claude_sessions_belong_to_the_project(tmp_path: Path) -> None:
    async def script(c: FakeClaude) -> AsyncIterator[Any]:
        yield result()

    adapter, made = claude(script)
    assert await adapter.sessions(str(tmp_path)) == []
    for session in (SESSION, "../../x"):
        with pytest.raises(RpcError) as e:
            await adapter.history(str(tmp_path), session)
        assert e.value.code == "not_found"
        with pytest.raises(RpcError):
            await adapter.run(new_run(), str(tmp_path), "x", session)
    assert made == []


async def test_claude_assistant_has_no_tools(tmp_path: Path) -> None:
    async def script(c: FakeClaude) -> AsyncIterator[Any]:
        yield INIT
        yield delta("4")
        yield result()

    adapter, made = claude(script)
    exchange = Exchange("d", "c")
    assert await ClaudeBackend(adapter, tmp_path).ask(exchange, "2+2 @C:/secret", "old", "opus") is True
    o = made[0].options
    assert o.tools == [] and o.strict_mcp_config and o.setting_sources == [] and o.verbatim_prompts
    assert (o.resume, o.model, o.can_use_tool) == ("old", "opus", None) and exchange.session == SESSION


# -- Codex ------------------------------------------------------------------------------


@pytest.fixture
async def codex(tmp_path: Path) -> AsyncIterator[Callable[..., CodexAdapter]]:
    made: list[CodexAdapter] = []

    def build(**config: Any) -> CodexAdapter:
        config.setdefault("thread_cwd", str(tmp_path))
        script = Path(__file__).with_name("fake_codex.py")
        made.append(CodexAdapter([sys.executable, str(script), str(tmp_path / "codex.log"), json.dumps(config)]))
        return made[-1]

    yield build
    for adapter in made:
        await adapter.close()


def sent(tmp_path: Path, method: str) -> list[dict[str, Any]]:
    lines = [json.loads(x) for x in (tmp_path / "codex.log").read_text("utf-8").splitlines()]
    return [x.get("params") or {} for x in lines if x.get("method") == method]


WRAPPED = r""""C:\\WINDOWS\\System32\\WindowsPowerShell\\v1.0\\powershell.exe" -Command 'echo hi'"""


@pytest.mark.parametrize(
    ("command", "shown"),
    [
        (r'''"C:\\WINDOWS\\System32\\WindowsPowerShell\\v1.0\\powershell.exe" -Command 'pytest -q' ''', "pytest -q"),
        (r'''"C:\\Program Files\\PowerShell\\7\\pwsh.exe" -NoProfile -Command "Get-Item \"a b\""''', 'Get-Item "a b"'),
        (r"powershell -ExecutionPolicy Bypass -Command Get-ChildItem C:\x\y", r"Get-ChildItem C:\x\y"),
        (r"C:\Windows\System32\cmd.exe /d /c dir /b", "dir /b"),
        ('cmd /c "npm test"', "npm test"),
        ("bash -lc 'make && ./run'", "make && ./run"),
        (r"""/bin/zsh -lc 'echo '"'"'hi'"'"'' """, "echo 'hi'"),
        ("bash -lc 'a\nb'", "a\nb"),
        # Not a wrapper, or not understood: shown as it is.
        ("pytest -c setup.cfg", "pytest -c setup.cfg"),
        ("git commit -c abc", "git commit -c abc"),
        ("bash script.sh", "bash script.sh"),
        ("bash -lc 'unbalanced", "bash -lc 'unbalanced"),
        ("bash -lc 'a' 'b'", "'a' 'b'"),
        ("", ""),
    ],
)
def test_shell_wrapper_is_not_shown(command: str, shown: str) -> None:
    assert unwrap(command) == shown


def test_paths_are_shown_relative_to_the_project(tmp_path: Path) -> None:
    root = str(tmp_path / "app")
    assert shown_path(str(tmp_path / "app" / "src" / "a.py"), root) == "src/a.py"
    assert shown_path("src/a.py", root) == "src/a.py"
    for outside in (tmp_path / "app2" / "a.py", tmp_path / "a.py"):
        assert shown_path(str(outside), root) == str(outside)
    assert shown_path(str(tmp_path / "app" / "..name"), root) == "..name"
    if sys.platform == "win32":
        assert shown_path("Q:\\a.py", root) == "Q:\\a.py"


def test_codex_policies(tmp_path: Path) -> None:
    here, trusted = str(tmp_path), {"projects": {str(tmp_path): {"trust_level": "trusted"}}}
    full = {"approval_policy": "never", "sandbox_mode": "danger-full-access"}
    # Without a setting Codex decides. Asking for more would mark the folder as trusted.
    assert policies({}, here) == ("on-request", None)
    assert policies({"approval_policy": {"granular": {}}, **trusted}, here) == ("on-request", None)
    assert policies(full, here) == ("on-request", "read-only")
    assert policies({**full, **trusted}, here) == ("on-request", "workspace-write")
    assert policies({**full, **trusted}, str(tmp_path / "sub")) == ("on-request", "read-only")
    assert policies({"approval_policy": "untrusted", "sandbox_mode": "read-only", **trusted}, here) == ("untrusted", "read-only")


async def test_codex_leaves_trust_to_the_user(codex: Callable[..., CodexAdapter], tmp_path: Path) -> None:
    assert await codex().run(new_run(), str(tmp_path), "plain", None) is True
    assert "sandbox" not in sent(tmp_path, "thread/start")[0]


async def test_codex_run(codex: Callable[..., CodexAdapter], tmp_path: Path) -> None:
    projects = {str(tmp_path): {"trust_level": "trusted"}}
    adapter = codex(config={"approval_policy": "never", "sandbox_mode": "danger-full-access", "projects": projects})
    run = new_run()
    assert await adapter.run(run, str(tmp_path), "plain", None) is True
    assert text_of(run) == "part one red\n\npart two"
    final = events(run)[-1]
    # Only this run's share of the thread's totals.
    assert (final["tokens_in"], final["tokens_out"], final["duration_ms"], final["cost_usd"]) == (250, 30, 42, None)
    started = sent(tmp_path, "thread/start")[0]
    assert (started["approvalPolicy"], started["sandbox"], started["approvalsReviewer"]) == ("on-request", "workspace-write", "user")
    assert started["cwd"] == str(tmp_path) and run.session == "t-1"


@pytest.mark.parametrize(("allow", "answer", "ok"), [(True, "accept", True), (False, "cancel", False)])
async def test_codex_command_approval(
    codex: Callable[..., CodexAdapter], tmp_path: Path, allow: bool, answer: str, ok: bool
) -> None:
    adapter, run = codex(), new_run()
    task = asyncio.create_task(adapter.run(run, str(tmp_path), "command", None))
    approval = await until(lambda: next(iter(run.approvals.values()), None), 15)
    assert (approval.title, approval.detail) == ("Allow echo?", WRAPPED)  # exact and complete
    run.decide(approval.req, allow, "device")
    assert await task is ok
    replies = [json.loads(x) for x in (tmp_path / "codex.log").read_text("utf-8").splitlines()]
    assert next(r for r in replies if r.get("id") == 900)["result"]["decision"] == answer
    tools = [e for e in events(run) if e["kind"] == "tool"]
    assert [(t["detail"], t["status"]) for t in tools] == [("echo hi", "running"), ("echo hi", "ok" if ok else "error")]


async def test_codex_edit_shows_short_paths_but_asks_with_full_ones(
    codex: Callable[..., CodexAdapter], tmp_path: Path
) -> None:
    edits = [str(tmp_path / "app" / "src" / "a.py"), str(tmp_path / "other.py")]
    (tmp_path / "app").mkdir()
    adapter, run = codex(edits=edits), new_run()
    task = asyncio.create_task(adapter.run(run, str(tmp_path / "app"), "edit", None))
    approval = await until(lambda: next(iter(run.approvals.values()), None), 15)
    assert approval.detail == "\n".join(f"add: {e}" for e in edits)
    run.decide(approval.req, False, "device")
    assert await task is True  # declined, but the turn went on
    assert next(e for e in events(run) if e["kind"] == "tool")["detail"] == f"src/a.py, {edits[1]}"


async def test_codex_edit_approval_shows_every_path_and_right(
    codex: Callable[..., CodexAdapter], tmp_path: Path
) -> None:
    patched = [
        {"path": "a.py", "diff": "+x = 1\n" * 3000, "kind": {"type": "update", "move_path": "C:/elsewhere/b.py"}},
        {"path": "gone.py", "diff": "-old", "kind": {"type": "delete"}},
    ]
    request = {"grantRoot": "C:/", "reason": "extra write access", "newField": {"admin": True}}
    adapter, run = codex(edits=["a.py"], patched=patched, request=request), new_run()
    task = asyncio.create_task(adapter.run(run, str(tmp_path), "edit", None))
    approval = await until(lambda: next(iter(run.approvals.values()), None), 15)
    assert approval.detail.startswith("[Cut: ")  # the long diff is cut, what comes before it is not
    assert approval.detail.split("\n")[1:6] == [
        "Also allows all writes for the rest of the session under: C:/",
        "Reason: extra write access",
        'newField: {"admin": true}',
        "update: a.py -> C:/elsewhere/b.py",
        "delete: gone.py",
    ]
    run.decide(approval.req, False, "device")
    await task


async def test_codex_command_approval_shows_every_right(codex: Callable[..., CodexAdapter], tmp_path: Path) -> None:
    request = {
        "cwd": "C:/other",
        "additionalPermissions": {"fileSystem": {"write": ["C:/"]}},
        "environmentId": "remote-1",
    }
    adapter, run = codex(request=request), new_run()
    task = asyncio.create_task(adapter.run(run, str(tmp_path), "command", None))
    approval = await until(lambda: next(iter(run.approvals.values()), None), 15)
    assert approval.detail.split("\n") == [
        "In folder: C:/other",
        'additionalPermissions: {"fileSystem": {"write": ["C:/"]}}',
        "environmentId: remote-1",
        WRAPPED,
    ]
    run.decide(approval.req, False, "device")
    await task


async def test_codex_input_for_a_running_program_is_named(codex: Callable[..., CodexAdapter], tmp_path: Path) -> None:
    adapter, run = codex(request={"kind": "writeStdin"}), new_run()
    task = asyncio.create_task(adapter.run(run, str(tmp_path), "command", None))
    approval = await until(lambda: next(iter(run.approvals.values()), None), 15)
    assert approval.title == "Codex wants to type into a running program"
    assert approval.detail == f"Reason: Allow echo?\n{WRAPPED}"
    run.decide(approval.req, False, "device")
    await task


async def test_codex_unknown_kind_of_command_is_refused(codex: Callable[..., CodexAdapter], tmp_path: Path) -> None:
    run = new_run()
    await codex(request={"kind": "somethingNew"}).run(run, str(tmp_path), "command", None)
    assert not any(e["kind"] == "approval" for e in events(run))


@pytest.mark.parametrize(
    ("prompt", "state"),
    [("command", "cancelled"), ("command, may decline", "done"), ("interrupted", "failed")],
)
async def test_codex_state_after_a_denial(
    service: Service, codex: Callable[..., CodexAdapter], project: str, prompt: str, state: str
) -> None:
    manager: RunManager = service.runs
    manager.adapters["codex"] = codex()
    run = await manager.start("codex", project, prompt, None, "d")
    if prompt != "interrupted":  # that one stops without anyone having denied anything
        approval = await until(lambda: next(iter(run.approvals.values()), None), 15)
        run.decide(approval.req, False, "device")
    await until(lambda: not run.active, 15)
    assert run.state == state


async def test_codex_other_requests_are_refused(codex: Callable[..., CodexAdapter], tmp_path: Path) -> None:
    adapter, run = codex(), new_run()
    assert await adapter.run(run, str(tmp_path), "requests", None) is True
    lines = [json.loads(x) for x in (tmp_path / "codex.log").read_text("utf-8").splitlines()]
    replies = {x["asked"]: x["reply"] for x in lines if "asked" in x}
    assert replies["item/permissions/requestApproval"]["result"]["permissions"] == {}
    assert replies["mcpServer/elicitation/request"]["result"]["action"] == "decline"
    assert replies["item/tool/call"]["result"]["success"] is False
    assert replies["execCommandApproval"]["result"]["decision"] == "denied"
    assert "error" in replies["account/chatgptAuthTokens/refresh"] and "error" in replies["brand/new"]
    assert not any(e["kind"] == "approval" for e in events(run))


async def test_codex_cancel(codex: Callable[..., CodexAdapter], tmp_path: Path) -> None:
    adapter, run = codex(), new_run()
    task = asyncio.create_task(adapter.run(run, str(tmp_path), "wait", None))
    await until(lambda: run.log.last_n >= 3, 15)
    run.request_cancel("device")
    assert await task is False
    assert sent(tmp_path, "turn/interrupt") == [{"threadId": "t-1", "turnId": "u-1"}]


async def test_codex_failures(codex: Callable[..., CodexAdapter], tmp_path: Path) -> None:
    adapter, run = codex(), new_run()
    assert await adapter.run(run, str(tmp_path), "fail", None) is False
    assert [e["text"] for e in events(run) if e["kind"] == "error"] == ["usage limit reached"]
    run = new_run()
    assert await adapter.run(run, str(tmp_path), "die", None) is False
    assert any("stopped unexpectedly" in e["text"] for e in events(run) if e["kind"] == "error")
    assert await adapter.run(new_run(), str(tmp_path), "plain", None) is True  # a new server was started


async def test_codex_must_accept_the_policy(codex: Callable[..., CodexAdapter], tmp_path: Path) -> None:
    with pytest.raises(RpcError) as e:
        await codex(force_policy="never").run(new_run(), str(tmp_path), "plain", None)
    assert e.value.code == "unavailable" and sent(tmp_path, "turn/start") == []


async def test_codex_sessions(codex: Callable[..., CodexAdapter], tmp_path: Path) -> None:
    adapter = codex()
    assert [(s.id, s.title) for s in await adapter.sessions(str(tmp_path))] == [("t-1", "First prompt")]
    assert [(m.role, m.text) for m in await adapter.history(str(tmp_path), "t-1")] == [("user", "question"), ("agent", "answer")]
    assert await adapter.run(new_run(), str(tmp_path), "plain", "t-1") is True
    assert sent(tmp_path, "thread/resume")[0]["approvalPolicy"] == "on-request"
    (tmp_path / "other").mkdir()
    for call in (adapter.history(str(tmp_path / "other"), "t-1"), adapter.run(new_run(), str(tmp_path / "other"), "x", "t-1")):
        with pytest.raises(RpcError) as e:
            await call
        assert e.value.code == "not_found"


async def test_codex_usage_and_models(codex: Callable[..., CodexAdapter]) -> None:
    adapter = codex()
    assert [(w["label"], w["used_pct"]) for w in (await adapter.usage()).windows] == [("5 h", 3), ("7 days", 1)]
    assert await adapter.models() == ["big", "small"]


async def test_codex_assistant_stops_when_a_tool_is_used(codex: Callable[..., CodexAdapter], tmp_path: Path) -> None:
    backend = CodexBackend(codex(), tmp_path)
    exchange = Exchange("d", "c")
    assert await backend.ask(exchange, "plain", None, None) is True and exchange.session == "t-1"
    started = sent(tmp_path, "thread/start")[0]
    assert started["sandbox"] == "read-only" and started["config"]["features"]["shell_tool"] is False
    assert await backend.ask(exchange, "tool in chat", "t-1", None) is False
    assert exchange.failed and len(sent(tmp_path, "turn/interrupt")) == 1
