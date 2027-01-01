# SPDX-License-Identifier: GPL-3.0-or-later
"""Starts a game as soon as the pieces stand in the starting position: start_when_ready.py [--cable] black|white [minutes]

The colour is the human's. Run it in the background while the human puts the last pieces on the board.
"""
import sys
import time

from call import Cable, Wifi, call

START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR"
words = [w for w in sys.argv[1:] if w != "--cable"]
link = Cable() if "--cable" in sys.argv else Wifi()
end = time.time() + 60 * float(words[1] if len(words) > 1 else 30)
steady = 0
while time.time() < end:
    _, text, data = call(link, "get_state")
    # seen from either side, because White can sit at the printed rank 8
    steady = steady + 1 if data.get("pieces_on_board") in (START, START[::-1]) else 0
    if steady >= 3:  # the hand is gone
        worked, text, _ = call(link, "new_game", human_color=words[0])
        print(text)
        sys.exit(not worked)
    time.sleep(0.5)
print(text)
sys.exit("The pieces never stood in the starting position")
