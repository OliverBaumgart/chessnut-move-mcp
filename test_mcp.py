# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the MCP server over Wi-Fi. Moves no piece. test_mcp.py [address]"""
import asyncio
import functools
import json
import sys
import threading
import time
import urllib.error
import urllib.request

from mcp import Client

from call import URL, Wifi, by_address, call

url = by_address(sys.argv[1] if len(sys.argv) > 1 else URL)
print = functools.partial(print, flush=True)
TOOLS = {"get_state", "new_game", "play_move", "wait_for_move", "take_back", "pause_game", "resume_game", "end_game",
         "set_position", "set_lights", "stop_pieces", "sleep_pieces"}
NEW = "2026-07-28"
META = {"io.modelcontextprotocol/protocolVersion": NEW, "io.modelcontextprotocol/clientCapabilities": {}}


def post(body, method="POST", **headers):
    headers = {"Content-Type": "application/json", "Accept": "application/json, text/event-stream",
               **{k.replace("_", "-"): v for k, v in headers.items()}}
    data = None if method != "POST" else body if isinstance(body, bytes) else json.dumps(body).encode()
    try:
        with urllib.request.urlopen(urllib.request.Request(url, data, headers, method=method), timeout=60) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()
    except (ConnectionError, urllib.error.URLError) as e:
        return 0, repr(e).encode()


def code(answer):
    return answer[0], json.loads(answer[1]).get("error", {}).get("code")


def rpc(method, params=None, **more):
    return {"jsonrpc": "2.0", "id": 1, "method": method, "params": params or {}, **more}


# The newest revision
link = Wifi(url)
found = link.ask("server/discover")["result"]
assert found["resultType"] == "complete" and NEW in found["supportedVersions"] and found["instructions"], found
listed = link.ask("tools/list")["result"]
assert {t["name"] for t in listed["tools"]} == TOOLS and listed["cacheScope"] == "public"
worked, text, data = call(link, "get_state")
assert worked and "phase" in data, text
print("newest revision ok; phase:", data["phase"], "| chessboard connected:", data["connected"])

# What must be refused
H = {"MCP_Protocol_Version": NEW, "Mcp_Method": "tools/list"}
assert code(post(rpc("tools/list", {"_meta": META}), Mcp_Method="tools/list")) == (400, -32020)
assert code(post(rpc("tools/list", {"_meta": META}), **{**H, "Mcp_Method": "ping"})) == (400, -32020)
assert code(post(rpc("tools/call", {"name": "stop_pieces", "_meta": META}), **{**H, "Mcp_Method": "tools/call", "Mcp_Name": "get_state"})) == (400, -32020)
old = {**META, "io.modelcontextprotocol/protocolVersion": "1999-01-01"}
assert code(post(rpc("tools/list", {"_meta": old}), **{**H, "MCP_Protocol_Version": "1999-01-01"})) == (400, -32022)
assert code(post(rpc("tools/list"), **H)) == (400, -32602)
assert code(post(rpc("nonsense", {"_meta": META}), **{**H, "Mcp_Method": "nonsense"})) == (404, -32601)
assert code(post(b"{not json")) == (400, -32700) and code(post(b"[]")) == (400, -32600)
assert code(post(rpc("tools/call", {"name": "switch_off_pieces"})))[1] == -32602
assert post(rpc("tools/list"), Origin="http://example.com")[0] == 403, "a web page got in"
assert post(rpc("tools/list"), Origin="null")[0] == 403, "a web page got in"
assert post(rpc("tools/list"), Content_Type="text/plain")[0] == 415
assert post(b" " * 20000)[0] in (413, 0)  # 0: hung up before everything was sent
assert post(None, "GET")[0] == 405 and post(None, "DELETE")[0] == 405
assert post({"jsonrpc": "2.0", "method": "notifications/initialized"}) == (202, b"")
print("wrong requests and web pages refused")


# The official Python package, as the newest and as an older agent program
async def official(mode):
    async with Client(url, mode=mode) as client:
        tools = await client.list_tools()
        assert {t.name for t in tools.tools} == TOOLS
        for name, arguments in [("get_state", {"piece_batteries": True}), ("wait_for_move", {"seconds": 0}),
                                ("play_move", {"game_id": 0, "move": "e4"}), ("set_lights", {"squares": []})]:
            r = await client.call_tool(name, arguments)
            assert r.content[0].text, name
        return client.protocol_version
for mode in ("auto", "legacy"):
    print(f"official Python package ok, {mode}: revision", asyncio.run(official(mode)))

# The pieces must not be switched off without the human, nor in the middle of a game
assert not call(link, "sleep_pieces")[0] and not call(link, "sleep_pieces", human_agreed=False)[0]
if data["phase"] == "playing":
    assert not call(link, "sleep_pieces", human_agreed=True)[0]
    print("sleep refused during a game")

# Several agents at once: waiting for a move must not block the others
if data["phase"] == "playing" and data["turn"] == "human":
    waits = []
    threads = [threading.Thread(target=lambda: waits.append(call(Wifi(url), "wait_for_move", seconds=15))) for _ in range(3)]
    [t.start() for t in threads]
    time.sleep(1)
    slowest = 0
    for _ in range(20):
        a = time.time()
        assert call(link, "get_state")[0]
        slowest = max(slowest, time.time() - a)
    [t.join() for t in threads]
    assert len(waits) == 3 and all(w[0] for w in waits)
    print(f"three agents waited, a fourth got 20 answers, the slowest after {slowest:.2f} s")
else:
    print("not checked: several agents waiting at once (needs a running game on the human's turn)")

times = []
for _ in range(60):
    a = time.time()
    assert call(link, "get_state")[0]
    times.append(time.time() - a)
print(f"60 answers in a row, typical {sorted(times)[30]:.2f} s, slowest {max(times):.2f} s")
