# SPDX-License-Identifier: GPL-3.0-or-later
"""Use the chessboard from a terminal: call.py [--cable] TOOL [name=value ...]

  call.py get_state
  call.py new_game human_color=white
  call.py play_move game_id=1 move=Nf6
  call.py set_lights squares=e2,e4 color=blue

Without --cable it goes over Wi-Fi to http://chessboard.local/mcp, like every agent.
"""
import itertools
import json
import socket
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

URL = "http://chessboard.local/mcp"
CABLE_BAUD = 115200
USB_CHIPS = {(0x10C4, 0xEA60), (0x1A86, 0x7523), (0x1A86, 0x55D4)}  # CP210x, CH340 and CH9102, as on most ESP32 boards


def by_address(url):
    """Look the name up once: Windows can need seconds for a .local name, and would do it again for every request."""
    u = urllib.parse.urlsplit(url)
    try:
        address = socket.getaddrinfo(u.hostname, u.port or 80, socket.AF_INET, socket.SOCK_STREAM)[0][4]
    except OSError:
        sys.exit(f"{u.hostname} is not in this network. Is the ESP32 on, and in the same Wi-Fi?")
    return u._replace(netloc="%s:%d" % address).geturl()


class Wifi:
    """The newest MCP revision: no handshake, every request stands alone."""

    def __init__(self, url=URL):
        self.url, self.ids = by_address(url), itertools.count(1)

    def ask(self, method, params=None, timeout=90):
        params = dict(params or {}, _meta={"io.modelcontextprotocol/protocolVersion": "2026-07-28",
                                           "io.modelcontextprotocol/clientCapabilities": {}})
        headers = {"Content-Type": "application/json", "Accept": "application/json, text/event-stream",
                   "MCP-Protocol-Version": "2026-07-28", "Mcp-Method": method}
        if method == "tools/call":
            headers["Mcp-Name"] = params["name"]
        body = json.dumps({"jsonrpc": "2.0", "id": next(self.ids), "method": method, "params": params}).encode()
        try:
            with urllib.request.urlopen(urllib.request.Request(self.url, body, headers), timeout=timeout) as r:
                return json.load(r)
        except urllib.error.HTTPError as e:
            return json.load(e)


class Cable:
    """The same requests over the USB cable, in the older form without headers."""

    def __init__(self, show=None):
        import serial
        from serial.tools import list_ports
        device = next((p.device for p in list_ports.comports() if (p.vid, p.pid) in USB_CHIPS), None)
        if not device:
            sys.exit("The ESP32 is not plugged into this computer")
        self.port = serial.Serial(baudrate=CABLE_BAUD, timeout=0.3)
        self.port.port = device
        self.port.dtr = self.port.rts = False  # otherwise the ESP32 would stay in reset
        self.port.open()
        self.ids, self.show, self.rest = itertools.count(int(time.time()) % 100000 * 100), show, b""
        self.port.write(b"\n")
        for _ in range(8):  # the first line after opening can get lost, and a request must not
            self.tell({"t": "state"})
            if any(m.get("t") == "info" for m in self.lines(1)):
                return
        sys.exit("The ESP32 does not answer over the cable")

    def lines(self, seconds):
        end = time.time() + seconds
        while time.time() < end:
            if b"\n" not in self.rest:
                self.rest += self.port.read(self.port.in_waiting or 1)
                continue
            line, _, self.rest = self.rest.partition(b"\n")
            if line.strip():
                try:
                    m = json.loads(line)
                except ValueError:
                    m = None
                if isinstance(m, dict):
                    if self.show and m.get("t") != "mcp":
                        self.show(m)
                    yield m
                elif self.show and line.strip():
                    self.show(line.decode("utf-8", "replace").strip())

    def tell(self, m):
        self.port.write(json.dumps(m).encode() + b"\n")

    def ask(self, method, params=None, timeout=90):
        number = next(self.ids)
        self.tell({"t": "mcp", "body": {"jsonrpc": "2.0", "id": number, "method": method, "params": params or {}}})
        for m in self.lines(timeout):
            if m.get("t") == "mcp" and m["body"] and m["body"].get("id") in (number, None):
                return m["body"]
        raise TimeoutError(f"no answer to {method}")


def value(text):
    if text.lower() in ("true", "false") or text.lstrip("-").isdigit():
        return json.loads(text.lower())
    return text


def call(link, tool, **arguments):
    """(worked, text, data)"""
    answer = link.ask("tools/call", {"name": tool, "arguments": arguments})
    if "error" in answer:
        return False, answer["error"]["message"], {}
    r = answer["result"]
    return not r["isError"], r["content"][0]["text"], r.get("structuredContent", {})


if __name__ == "__main__":
    words = sys.argv[1:]
    cable = "--cable" in words
    words = [w for w in words if w != "--cable"]
    if not words:
        sys.exit(__doc__)
    arguments = {k: value(v) for k, _, v in (w.partition("=") for w in words[1:])}
    if "squares" in arguments:
        arguments["squares"] = [s for s in str(arguments["squares"]).split(",") if s]
    worked, text, _ = call(Cable() if cable else Wifi(), words[0], **arguments)
    print(text)
    sys.exit(not worked)
