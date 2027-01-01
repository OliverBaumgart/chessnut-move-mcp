# SPDX-License-Identifier: GPL-3.0-or-later
"""Ends when the human has moved or the chessboard needs attention, so that it can wake an agent: wait_move.py [--cable] [hours]

Run it in the background during a game, and start it again after every move of yours.
"""
import sys
import time

from call import Cable, Wifi, call

words = [w for w in sys.argv[1:] if w != "--cable"]
end = time.time() + 3600 * float(words[0] if words else 2)
link = Cable() if "--cable" in sys.argv else Wifi()
lost = 0
while time.time() < end:
    try:
        worked, text, data = call(link, "wait_for_move", seconds=45)
        lost = 0
    except (OSError, ValueError) as e:  # the Wi-Fi or the chessboard's ESP32 is away for a moment
        lost = lost or time.time()
        if time.time() - lost > 300:
            sys.exit(f"The chessboard cannot be reached: {e}")
        time.sleep(5)
        continue
    if not worked or data.get("moved"):
        print(text)
        sys.exit(not worked)
sys.exit("No move in all this time")
