# SPDX-License-Identifier: GPL-3.0-or-later
"""Give the ESP32 the home Wi-Fi over the cable, instead of with a phone on its setup page.

Reads it from the environment variable CHESS_WIFI, written as name/password (split at the first slash).
The password goes only to the ESP32. The setup page is described in README.md.
"""
import os
import sys

from call import Cable

name, slash, password = os.environ.get("CHESS_WIFI", "").partition("/")
if not name or not slash:
    sys.exit("CHESS_WIFI is missing or not written as name/password")
link = Cable()
link.tell({"t": "wifi", "id": 1, "ssid": name, "pass": password})
taken = False
for m in link.lines(45):
    if m.get("t") == "ack" and m.get("id") == 1:
        if m.get("error"):
            sys.exit(f"FAILED: {m['error']}")
        taken = True
    if taken and m.get("t") == "info" and m.get("wifi_problem"):
        sys.exit(f"FAILED: {m['wifi_problem']}")
    if taken and m.get("t") == "info" and m.get("wifi"):
        print(f"Wi-Fi works: http://chessboard.local/mcp, also http://{m['ip']}/mcp, signal {m['rssi']} dBm")
        break
else:
    sys.exit("FAILED: " + ("the ESP32 took the details but did not join: check name, password and 2.4 GHz"
                           if taken else "no answer from the ESP32"))
