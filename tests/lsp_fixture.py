#!/usr/bin/env python3
"""Deterministic local JSON-RPC peer for clangd client tests."""

import json
import os
import sys
import time


def read_message():
    headers = {}
    while True:
        row = sys.stdin.buffer.readline()
        if not row:
            return None
        if row == b"\r\n":
            break
        key, value = row.split(b":", 1)
        headers[key.lower()] = value.strip()
    return json.loads(sys.stdin.buffer.read(int(headers[b"content-length"])))


def send(message):
    body = json.dumps({"jsonrpc": "2.0", **message}).encode()
    data = f"Content-Length: {len(body)}\r\n\r\n".encode() + body
    sys.stdout.buffer.write(data[:11])
    sys.stdout.buffer.flush()
    sys.stdout.buffer.write(data[11:])
    sys.stdout.buffer.flush()


case = os.getenv("PLAINROOT_TEST_LSP_CASE", "malformed")
active = False
while message := read_message():
    method = message["method"]
    params = message["params"]
    if method == "initialize":
        assert params["capabilities"]["general"]["positionEncodings"] == ["utf-8", "utf-16"]
        send({"id": message["id"], "result": {"capabilities": {"positionEncoding": "utf-16"}}})
    if method == "textDocument/didClose":
        active = False
    if method == "textDocument/didOpen":
        document = params["textDocument"]
        assert not active
        active = True
        current = document["languageId"] if case == "mode" else "current"
        for version, error in [(document["version"] - 1, "stale"), (document["version"], current)]:
            send(
                {"method": "textDocument/publishDiagnostics",
                 "params": {"uri": document["uri"], "version": version,
                            "diagnostics": [{"message": error, "severity": 1,
                                             "range": {"start": {"line": 0, "character": 2},
                                                       "end": {"line": 0, "character": 3}}}]}}
            )
    if method == "textDocument/completion":
        assert params["position"] == {"line": 0, "character": 2}
        if case == "malformed":
            sys.stdout.buffer.write(b"Content-Length: 99999999\r\n\r\n")
            sys.stdout.buffer.flush()
        if case == "invalid-json":
            sys.stdout.buffer.write(b"Content-Length: 2\r\n\r\n{x")
            sys.stdout.buffer.flush()
        if case == "exit":
            break
        if case == "hang":
            time.sleep(10)
