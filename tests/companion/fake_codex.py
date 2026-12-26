"""A scripted `codex app-server`. Message shapes are copied from a real session
with codex 0.167.0. The prompt selects what happens. Argument 1 is a log file."""

import json
import sys
import threading
import time

log = open(sys.argv[1], "a", encoding="utf-8", buffering=1)
config = json.loads(sys.argv[2]) if len(sys.argv) > 2 else {}
lock = threading.Lock()
answers: dict = {}
interrupted = threading.Event()
THREAD, TURN = "t-1", "u-1"
WRAPPED = r""""C:\\WINDOWS\\System32\\WindowsPowerShell\\v1.0\\powershell.exe" -Command 'echo hi'"""


def send(message):
    with lock:
        sys.stdout.write(json.dumps(message) + "\n")
        sys.stdout.flush()


def note(method, **params):
    send({"method": method, "params": {"threadId": THREAD, "turnId": TURN, **params}})


def ask(request_id, method, **params):
    answers[request_id] = threading.Event()
    send({"id": request_id, "method": method, "params": {"threadId": THREAD, "turnId": TURN, "startedAtMs": 1, **params}})
    answers[request_id].wait(20)
    return answers[request_id].reply


def say(item, text):
    for i in range(0, len(text), 4):
        note("item/agentMessage/delta", itemId=item, delta=text[i : i + 4])
    note("item/completed", item={"type": "agentMessage", "id": item, "text": text}, completedAtMs=1)


def tokens(total_in, total_out, last_in, last_out):
    note("thread/tokenUsage/updated", tokenUsage={
        "total": {"inputTokens": total_in, "outputTokens": total_out},
        "last": {"inputTokens": last_in, "outputTokens": last_out}})  # fmt: skip


def play(prompt):
    status, error = "completed", None
    command = {"type": "commandExecution", "id": "c1", "command": WRAPPED, "status": "inProgress"}
    if prompt in ("command", "command, may decline"):
        note("item/started", item=command, startedAtMs=1)
        reply = ask(900, "item/commandExecution/requestApproval", itemId="c1", command=WRAPPED, reason="Allow echo?", **config.get("request", {}),
                    availableDecisions=["accept", "cancel"] + ["decline"] * ("may decline" in prompt))  # fmt: skip
        ok = reply["result"]["decision"] == "accept"
        note("item/completed", item={**command, "status": "completed" if ok else "declined", "exitCode": 0 if ok else None})
        status = "interrupted" if reply["result"]["decision"] == "cancel" else "completed"
    elif prompt == "interrupted":
        status = "interrupted"
    elif prompt == "edit":
        item = {"type": "fileChange", "id": "f1", "changes": [
            {"path": p, "diff": "", "kind": {"type": "add"}} for p in config["edits"]], "status": "inProgress"}
        note("item/started", item=item, startedAtMs=1)
        if "patched" in config:
            note("item/fileChange/patchUpdated", itemId="f1", changes=config["patched"])
        reply = ask(901, "item/fileChange/requestApproval", itemId="f1", **config.get("request", {}))
        note("item/completed", item={**item, "status": "completed" if reply["result"]["decision"] == "accept" else "declined"})
    elif prompt == "requests":
        for i, method in enumerate((
            "item/permissions/requestApproval", "item/tool/requestUserInput", "mcpServer/elicitation/request",
            "item/tool/call", "execCommandApproval", "account/chatgptAuthTokens/refresh", "brand/new",
        )):  # fmt: skip
            log.write(json.dumps({"asked": method, "reply": ask(910 + i, method)}) + "\n")
    elif prompt == "wait":
        say("m1", "thinking")
        interrupted.wait(20)
        status = "interrupted"
    elif prompt == "die":
        sys.stdout.flush()
        import os

        os._exit(3)
    elif prompt == "fail":
        status, error = "failed", {"message": "usage limit reached"}
    elif prompt == "tool in chat":
        note("item/started", item=command, startedAtMs=1)
        interrupted.wait(20)
        status = "interrupted"
    if status == "completed":
        tokens(1100, 60, 100, 10)
        say("m2", "part one \x1b[31mred\x1b[0m")
        say("m3", "part two")
        tokens(1250, 80, 150, 20)
    note("turn/completed", turn={"id": TURN, "items": [], "status": status, "error": error, "durationMs": 42})


def thread(cwd):
    turns = [{"items": [
        {"type": "userMessage", "content": [{"type": "text", "text": "question"}]},
        {"type": "reasoning", "summary": ["hidden"]},
        {"type": "agentMessage", "text": "answer"}]}]  # fmt: skip
    return {"id": THREAD, "cwd": cwd, "preview": "First\nprompt", "name": None, "updatedAt": 1700000000, "turns": turns}


CWD = config.get("thread_cwd", "")
for line in sys.stdin:
    message = json.loads(line)
    log.write(json.dumps(message) + "\n")
    method, params = message.get("method"), message.get("params") or {}
    if method is None:
        event = answers[message["id"]]
        event.reply = message
        event.set()
        continue
    if "id" not in message:
        continue
    result = None
    if method == "initialize":
        result = {"userAgent": "fake"}
    elif method == "config/read":
        result = {"config": config.get("config", {}), "origins": {}}
    elif method in ("thread/start", "thread/resume"):
        kinds = {"workspace-write": "workspaceWrite", "read-only": "readOnly"}
        result = {
            "thread": thread(params.get("cwd")),
            "approvalPolicy": config.get("force_policy", params["approvalPolicy"]),
            "approvalsReviewer": params["approvalsReviewer"],
            "sandbox": {"type": kinds[params.get("sandbox", "read-only")]},
        }
    elif method == "thread/read":
        result = {"thread": thread(CWD)}
    elif method == "thread/list":
        result = {"data": [thread(CWD)]}
    elif method == "turn/start":
        interrupted.clear()
        send({"id": message["id"], "result": {"turn": {"id": TURN, "items": [], "status": "inProgress"}}})
        threading.Thread(target=play, args=(params["input"][0]["text"],), daemon=True).start()
        continue
    elif method == "turn/interrupt":
        interrupted.set()
        result = {}
    elif method == "account/rateLimits/read":
        result = {"rateLimits": {"primary": {"usedPercent": 3, "windowDurationMins": 300, "resetsAt": 1798258398},
                                 "secondary": {"usedPercent": 1, "windowDurationMins": 10080, "resetsAt": None}}}  # fmt: skip
    elif method == "model/list":
        result = {"data": [{"id": "small", "isDefault": False}, {"id": "big", "isDefault": True}]}
    if result is None:
        send({"id": message["id"], "error": {"code": -32600, "message": f"no {method}"}})
    else:
        send({"id": message["id"], "result": result})
