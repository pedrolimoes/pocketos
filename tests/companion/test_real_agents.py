"""Against the installed agents.

`-m real_cli`: the real claude CLI and SDK with a scripted model on localhost. It
uses its own CLAUDE_CONFIG_DIR and a placeholder key, so no account is involved.
`-m real_agent`: signed-in agents, two or three tiny prompts that cost quota."""

from __future__ import annotations

import asyncio
import json
import threading
from collections.abc import Iterator
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any

import pytest
from claude_agent_sdk import ClaudeAgentOptions, ClaudeSDKClient
from conftest import until

from pocketos_companion.agents.claude import ClaudeAdapter, find_cli
from pocketos_companion.agents.codex import CodexAdapter
from pocketos_companion.agents.runs import Run
from pocketos_companion.assistant import CodexBackend, Exchange


class Model(BaseHTTPRequestHandler):
    """Asks to write a file, then says done. With `hang`, it never finishes a reply."""

    protocol_version = "HTTP/1.1"
    target = ""
    hang = False

    def log_message(self, *_: Any) -> None: ...

    def do_POST(self) -> None:
        body = json.loads(self.rfile.read(int(self.headers["content-length"])))
        if "count_tokens" in self.path or not body.get("stream"):
            data = b'{"input_tokens":1}'
            self.send_response(200)
            self.send_header("content-length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            return
        blocks = [b for m in body["messages"] if isinstance(m["content"], list) for b in m["content"]]
        answered = any(b.get("type") == "tool_result" for b in blocks)
        self.send_response(200)
        self.send_header("content-type", "text/event-stream")
        self.send_header("connection", "close")
        self.end_headers()
        usage = {"input_tokens": 3, "output_tokens": 1}
        self.event("message_start", message={"id": "m", "type": "message", "role": "assistant", "model": body["model"],
                                             "content": [], "stop_reason": None, "usage": usage})  # fmt: skip
        if self.hang:
            self.event("content_block_start", index=0, content_block={"type": "text", "text": ""})
            self.event("content_block_delta", index=0, delta={"type": "text_delta", "text": "thinking"})
            threading.Event().wait(30)
            return
        if answered:
            self.event("content_block_start", index=0, content_block={"type": "text", "text": ""})
            self.event("content_block_delta", index=0, delta={"type": "text_delta", "text": "done"})
        else:
            call = json.dumps({"file_path": self.target, "content": "hi"})
            self.event("content_block_start", index=0, content_block={"type": "tool_use", "id": "toolu_1", "name": "Write", "input": {}})
            self.event("content_block_delta", index=0, delta={"type": "input_json_delta", "partial_json": call})
        self.event("content_block_stop", index=0)
        self.event("message_delta", delta={"stop_reason": "end_turn" if answered else "tool_use", "stop_sequence": None}, usage={"output_tokens": 5})
        self.event("message_stop")
        self.close_connection = True

    def event(self, kind: str, **fields: Any) -> None:
        self.wfile.write(f"event: {kind}\ndata: {json.dumps({'type': kind, **fields})}\n\n".encode())
        self.wfile.flush()


@pytest.fixture
def scripted(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Iterator[ClaudeAdapter]:
    if find_cli() is None:
        pytest.skip("claude is not installed")
    server = ThreadingHTTPServer(("127.0.0.1", 0), Model)
    server.daemon_threads = True
    server.block_on_close = False
    threading.Thread(target=server.serve_forever, daemon=True).start()
    monkeypatch.setattr(Model, "target", str(tmp_path / "work" / "hello.txt"))
    (tmp_path / "work").mkdir()

    def factory(options: ClaudeAgentOptions) -> ClaudeSDKClient:
        options.env = {
            "ANTHROPIC_BASE_URL": f"http://127.0.0.1:{server.server_port}",
            "ANTHROPIC_API_KEY": "placeholder-for-local-test",
            "CLAUDE_CONFIG_DIR": str(tmp_path / "claude-config"),
            "CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC": "1",
            "DISABLE_AUTOUPDATER": "1",
        }
        return ClaudeSDKClient(options)

    yield ClaudeAdapter(factory)
    server.shutdown()


@pytest.mark.real_cli
@pytest.mark.parametrize("allow", [True, False])
async def test_claude_asks_before_writing(scripted: ClaudeAdapter, tmp_path: Path, allow: bool) -> None:
    target = tmp_path / "work" / "hello.txt"
    run = Run("claude", "p", "x", None, 30)
    task = asyncio.create_task(scripted.run(run, str(tmp_path / "work"), "create hello.txt", None))
    approval = await until(lambda: next(iter(run.approvals.values()), None), 30)
    assert approval.detail == f"{target}\nContent:\nhi" and not target.exists()
    run.decide(approval.req, allow, "device")
    assert await asyncio.wait_for(task, 30) is True
    assert target.exists() is allow
    run.log.flush()
    kinds = [(e["kind"], e.get("status")) for e in run.log._events]
    assert ("tool", "running") in kinds and ("tool", "ok" if allow else "error") in kinds
    assert "".join(e.get("text") or "" for e in run.log._events if e["kind"] == "text") == "done"


@pytest.mark.real_cli
async def test_claude_interrupt(scripted: ClaudeAdapter, tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(Model, "hang", True)
    run = Run("claude", "p", "x", None, 30)
    task = asyncio.create_task(scripted.run(run, str(tmp_path / "work"), "think", None))
    await until(lambda: any(e["kind"] == "text" for e in run.log._events), 30)
    run.request_cancel("device")
    assert await asyncio.wait_for(task, 15) is False


@pytest.mark.real_agent
async def test_claude_for_real(tmp_path: Path) -> None:
    adapter = ClaudeAdapter()
    info = await adapter.info()
    if not info.available:
        pytest.skip(f"claude: {info.reason}")
    run = Run("claude", "p", "x", None, 60)
    prompt = "Use the Write tool to create hello.txt containing just: hi. Then reply with the word done."
    task = asyncio.create_task(adapter.run(run, str(tmp_path), prompt, None))
    approval = await until(lambda: next(iter(run.approvals.values()), None), 60)
    run.decide(approval.req, True, "device")
    assert await asyncio.wait_for(task, 60) and (tmp_path / "hello.txt").exists()


@pytest.mark.real_agent
async def test_codex_for_real(tmp_path: Path) -> None:
    adapter = CodexAdapter()
    info = await adapter.info()
    if not info.available:
        pytest.skip(f"codex: {info.reason}")
    try:
        run = Run("codex", "p", "x", None, 60)
        prompt = "Run exactly this one shell command, requesting permission to run it outside the sandbox: echo pocketos"
        task = asyncio.create_task(adapter.run(run, str(tmp_path), prompt, None))
        approval = await until(lambda: next(iter(run.approvals.values()), None), 90)
        assert "echo pocketos" in approval.detail
        run.decide(approval.req, False, "device")
        await asyncio.wait_for(task, 60)
        run.finish("done")
        print([(e["kind"], e.get("status") or e.get("decision") or e.get("state")) for e in run.log._events])
        sessions = await adapter.sessions(str(tmp_path))
        assert run.session in [s.id for s in sessions]
        assert (await adapter.history(str(tmp_path), run.session or ""))[0].role == "user"
        chat = Exchange("d", "c")
        assert await CodexBackend(adapter, tmp_path).ask(chat, "What is 2+2? Answer with the digit only.", None, None)
        chat.log.flush()
        answer = "".join(e["text"] for e in chat.log._events if e["kind"] == "text")
        print("assistant:", answer)
        assert "4" in answer
        assert (await adapter.usage()).available
    finally:
        await adapter.close()
