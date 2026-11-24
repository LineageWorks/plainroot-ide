"""Deterministic stdio app-server peer. The fixture never opens a socket."""

import json
from pathlib import Path
import sys

mode = sys.argv[1]
ready = False
logged_in = mode not in {"unsigned", "login", "cancel-login", "login-url", "bad-profile"}
login_id = "fixture-login"


def emit(message):
    record = json.dumps(message, ensure_ascii=False)
    sys.stdout.write(record[:13])
    sys.stdout.flush()
    sys.stdout.write(record[13:] + "\n")
    sys.stdout.flush()


def result(msg, value):
    emit({"id": msg["id"], "result": value})


def notify(method, **params):
    emit({"method": method, "params": params})


def delta(value, thread="thread-1", turn="turn-1"):
    notify("item/agentMessage/delta", delta=value, threadId=thread, turnId=turn, itemId="item-1")


def complete(status):
    notify("turn/completed", threadId="thread-1", turn={"id": "turn-1", "status": status, "items": []})


def marker(name):
    Path(name).touch()


for line in sys.stdin:
    msg = json.loads(line)
    assert "jsonrpc" not in msg
    method = msg.get("method")
    params = msg.get("params", {})
    if method == "initialize":
        assert params["clientInfo"]["name"] == "plainroot_ide"
        result(msg, {"userAgent": "fixture", "platformFamily": "unix", "platformOs": "linux",
                     "codexHome": "/wrong" if mode == "bad-profile" else "/profile"})
        continue
    if method == "initialized":
        ready = True
        continue
    assert ready
    if method == "config/read":
        assert params == {"cwd": "/empty", "includeLayers": False}
        features = {feature: False for feature in ("apps", "plugins", "remote_plugin", "hooks", "shell_tool",
                                                    "view_image", "multi_agent", "goals", "memories")}
        if mode == "tool-policy":
            features["shell_tool"] = True
        result(msg, {"config": {"web_search": "disabled", "mcp_servers": {}, "features": features}})
    elif method == "account/read":
        assert params == {"refreshToken": False}
        if mode == "wrong-id":
            emit({"id": msg["id"] + 1, "result": {}})
        else:
            account = {"type": "chatgpt", "email": None, "planType": "plus"} if logged_in else None
            result(msg, {"requiresOpenaiAuth": True, "account": account})
    elif method == "account/login/start":
        assert params == {"type": "chatgptDeviceCode"}
        assert not logged_in
        url = "https://auth.openai.com/codex/device" if mode != "login-url" else "https://example.invalid"
        if mode == "login":
            notify("account/login/completed", loginId="old-login", success=False)
            notify("account/login/completed", loginId=login_id, success=True)
            logged_in = True
        result(msg, {"type": "chatgptDeviceCode", "loginId": login_id, "verificationUrl": url,
                     "userCode": "MOCK-1234"})
    elif method == "account/login/cancel":
        assert params == {"loginId": login_id}
        marker("canceled-login")
        result(msg, {"status": "canceled"})
    elif method == "account/logout":
        assert logged_in
        marker("logged-out")
        result(msg, {})
    elif method == "thread/start":
        assert params == {"cwd": "/empty", "approvalPolicy": "never", "sandbox": "read-only",
                          "ephemeral": True, "modelProvider": "openai"}
        marker("opened-" + mode)
        result(msg, {"thread": {"id": "thread-1", "ephemeral": True}, "cwd": "/empty",
                     "instructionSources": ["/unexpected/AGENTS.md"] if mode == "policy" else [],
                     "modelProvider": "openai", "approvalPolicy": "never",
                     "sandbox": {"type": "readOnly", "networkAccess": False}})
    elif method == "turn/start":
        assert params == {"threadId": "thread-1", "input": [
            {"type": "text", "text": "Answer café\nwith detail.", "text_elements": []}]}
        marker("submitted-" + mode)
        if mode == "closed":
            break
        if mode == "stream":
            delta("old thread", thread="stale")
            delta("Café")
        result(msg, {"turn": {"id": "turn-1", "status": "inProgress", "items": []}})
        if mode == "stream":
            delta("old turn", turn="stale")
            delta(" detail")
            notify("item/completed", threadId="thread-1", turnId="turn-1",
                   item={"id": "item-1", "type": "agentMessage", "text": "Café detail!"})
            complete("completed")
        elif mode == "cancel":
            delta("Started")
        elif mode in {"denied-command", "denied-tool"}:
            remote_method = ("item/commandExecution/requestApproval" if mode == "denied-command"
                             else "item/tool/call")
            emit({"method": remote_method, "id": "remote-1", "params": {}})
        elif mode == "large-frame":
            delta("X" * (256 * 1024))
        elif mode == "unexpected-item":
            notify("item/started", threadId="thread-1", turnId="turn-1",
                   item={"id": "unexpected", "type": "imageView"})
        elif mode == "failed":
            complete("failed")
    elif method == "turn/interrupt":
        assert params == {"threadId": "thread-1", "turnId": "turn-1"}
        marker("interrupted")
        complete("interrupted")
        result(msg, {})
    else:
        assert msg["id"] == "remote-1"
        if mode == "denied-command":
            assert msg["result"] == {"decision": "decline"}
        else:
            assert msg["error"]["code"] == -32601
        marker(mode)
