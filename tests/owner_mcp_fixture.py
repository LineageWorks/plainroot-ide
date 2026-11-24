#!/usr/bin/env python3
"""Deterministic local stdio peer implementing the document owner contract."""

import json
import os
import sys

assert sys.argv[1] == "--mcp-stdio"
assert os.path.basename(sys.argv[2]) == "agent.sock"
owner = os.environ["PLAINROOT_TEST_OWNER"]
mode = os.environ.get("PLAINROOT_TEST_OWNER_MODE", "accepted")
designer = owner == "designer"
document = 41 if designer else "notes-example"
revision = 13
ready = False
proposal = None


def reply(identifier, body):
    line = json.dumps({"jsonrpc": "2.0", "id": identifier, "result": body})
    sys.stdout.write(line[:14])
    sys.stdout.flush()
    sys.stdout.write(line[14:] + "\n")
    sys.stdout.flush()


for line in sys.stdin:
    obj = json.loads(line)
    assert obj["jsonrpc"] == "2.0"
    method = obj["method"]
    if method == "initialize":
        assert not ready
        assert obj["params"]["protocolVersion"] == "2025-11-25"
        reply(obj["id"], {"protocolVersion": "2025-11-25", "serverInfo": {"name": f"plainroot-{owner}"},
                          "capabilities": {"tools": {}}})
        continue
    if method == "notifications/initialized":
        ready = True
        continue
    assert ready
    if method == "tools/list":
        declared = ["read", "propose", "proposal_status"]
        if mode == "missing-tool":
            declared.remove("propose")
        reply(obj["id"], {"tools": [
            {"name": f"{owner}_{name}", "inputSchema": {"type": "object"},
             "annotations": {"readOnlyHint": name != "propose"}}
            for name in declared
        ]})
        continue
    assert method == "tools/call"
    params = obj["params"]
    tool = params["name"]
    args = params["arguments"]
    if tool == f"{owner}_read":
        if mode == "closed":
            break
        assert 0 <= args["offset"] < 65536 and args["limit"] == 8
        offset = args["offset"]
        prefix = [{"id": 1 + i, "kind": "label" if designer else "person",
                   "label" if designer else "name": f"Café {i + 1}"}
                  for i in range(offset, min(offset + 8, 9))]
        body = {"documentId": document, "baseRevision" if designer else "revision": revision,
                "nodes" if designer else "elements": prefix}
        if designer and offset == 0:
            body["nextOffset"] = 8
        if not designer:
            body["elementCount"] = 9
    elif tool == f"{owner}_propose":
        assert args["documentId"] == document and args["baseRevision"] == revision
        expected = {"kind": "rename", "nodeId" if designer else "elementId": 1,
                    "label" if designer else "name": "Updated"}
        assert args["edits"] == [expected]
        if not designer:
            assert args["summary"] == "Updated"
        if proposal is None:
            proposal = args["requestId"]
        else:
            assert args["requestId"] == proposal
        body = {"requestId": proposal, "status": "stale" if mode == "stale" else "pending"}
    elif tool == f"{owner}_proposal_status":
        if args["requestId"] != proposal:
            reply(obj["id"], {"isError": True, "content": []})
            continue
        body = {"requestId": proposal, "status": mode}
    else:
        raise AssertionError(tool)
    reply(obj["id"], {"structuredContent": body, "content": []})
