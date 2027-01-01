# Chessnut Move as an MCP server

Play chess against an AI agent on a real board. An ESP32 sits beside a [Chessnut Move](https://www.chessnutech.com/), the chessboard whose pieces drive themselves, and turns it into an MCP server. The agent sees your move as soon as you let go of the piece, thinks of its own, and its piece drives there by itself.

- **No PC in between.** The ESP32 holds the Bluetooth connection, the rules of chess and the game, and keeps them through a power cut.
- **No chess engine.** The agent chooses its moves itself. The server only tells it which moves are legal.
- **Any agent.** Everything works through one address: `http://chessboard.local/mcp`

This is a hobby project. It is not made, checked or supported by Chessnut.

## What you need

- A Chessnut Move.
- An ESP32 board with a classic ESP32 chip and 4 MB of flash, for example an "ESP32 DevKit" with a WROOM-32 module. Newer chips such as the S3 or C3 are not tested.
- A 2.4 GHz Wi-Fi.
- Once, for loading the program: a computer with Python 3.10 or later and a USB cable that also carries data.

## Load the program

```
git clone https://github.com/OliverBaumgart/chessnut-move-mcp
cd chessnut-move-mcp
python -m venv .venv
.venv/bin/python -m pip install -r requirements.txt
./flash.sh /dev/ttyUSB0
```

On Windows, use Git Bash, write `.venv/Scripts/python.exe` instead of `.venv/bin/python`, and a port such as `COM3`. On Debian and Ubuntu, `python -m venv` first needs the package `python3-venv`. The first build downloads the compiler. That takes about ten minutes and 6 GB of disk space; later builds take half a minute.

If loading stops with "Wrong boot mode detected", start it again, and hold the BOOT button on the ESP32 while it says "Connecting".

## Set up the Wi-Fi

<img src="docs/setup-page.png" width="300" align="right" alt="The setup page with a list of networks and a password field">

1. Without a Wi-Fi that works, the ESP32 opens its own network **Chessboard Setup**. Join it with your phone, the password is `chessboard`.
2. The phone offers to sign in and opens the page. If it doesn't, open `http://4.3.2.1`.
3. Choose your Wi-Fi, type its password and press Connect.
4. The page says whether it worked, and the setup network closes a minute later.

The setup network also opens when your Wi-Fi has been gone for two minutes. To change to another Wi-Fi, hold the BOOT button for five seconds.

## Play

1. Switch on the chessboard and put the pieces on it. Close the Chessnut app, because only one program can be connected.
2. Tell your agent:

> Use the MCP server http://chessboard.local/mcp (HTTP, no key) and play chess with me.

In Claude Code, add the server first:

```
claude mcp add --transport http chessboard http://chessboard.local/mcp
```

The server explains the rest to the agent. If `chessboard.local` is slow or not found, use the address that the setup page shows at the end. Windows can need several seconds for every `.local` name.

## Tools

| Tool | What it does |
|---|---|
| `get_state` | The position, the moves so far, all legal moves, whether the chessboard is connected, the batteries |
| `new_game` | Starts a game; the pieces can drive to the starting position by themselves |
| `play_move` | Plays the agent's move, for example `Nf6` |
| `wait_for_move` | Returns when the human has moved, or after at most 50 seconds |
| `take_back` | Takes moves back and drives the pieces back |
| `pause_game`, `resume_game`, `end_game` | What they say |
| `set_position` | Drives the pieces to any position, for puzzles and for tidying up |
| `set_lights` | Lights up squares, for example for a hint |
| `stop_pieces` | Stops all pieces at once |
| `sleep_pieces` | Switches the pieces off before you put the chessboard away. **Only the powered charging pad wakes them again**, so the agent has to ask you first |

It speaks the stateless MCP revision 2026-07-28 and the older ones from 2025.

## Good to know

- A move counts once the position has been steady for 1.5 seconds. Until the agent has answered, you can still change it.
- White can sit at either end. When White sits at the printed rank 8, the agent gets both names of a square and tells you the printed one.
- When something doesn't fit, such as an illegal move or a piece that fell over, the agent is told what to ask you for. No piece drives while the position is missing.

## Safety

- **There is no key.** Every device in your network can read the game and move the pieces. Use it only in a home network you trust, and never forward its port to the internet. Requests that come from web pages are refused.
- The ESP32 passes only these commands to the chessboard: position, battery, piece status, lights, driving and sleep. Commands for pairing, firmware and the chessboard's own Wi-Fi are blocked.
- Your Wi-Fi password lies unencrypted in the ESP32's memory. No page and no tool shows it.
- The password of the setup network is public. It only keeps the radio traffic encrypted. While that network is open, anybody nearby can choose the Wi-Fi.

## How it is built

| File | What it is |
|---|---|
| `firmware/src/board.*` | The chessboard over Bluetooth |
| `firmware/src/rules.*` | The rules of chess, plain C++ |
| `firmware/src/game.*` | The game: recognizing the human's move, driving the pieces |
| `firmware/src/mcp.*` | The MCP server and its tools |
| `firmware/src/wifisetup.*` | The Wi-Fi and the setup page |
| `call.py` | One tool from a terminal: `call.py get_state`; with `--cable` over USB |
| `wait_move.py` | Ends when the human has moved, to wake an agent that runs it in the background |
| `start_when_ready.py` | Starts a game as soon as all pieces stand in place |
| `setup_wifi.py` | Sets up the Wi-Fi over the cable instead of with a phone |
| `test_rules.py` | Checks the rules against the `chess` package and plays simulated games. Run `test/build.sh` or `test\build.bat` first |
| `test_mcp.py` | Checks the server over Wi-Fi. Moves no piece, needs Python 3.11 |

**Tested:** whole games on the real chessboard, 120 simulated games with 23,666 moves, 16 million counted positions, Claude Code and the official Python package for MCP.

**Not tested yet:** moves by hand in a game over Wi-Fi (the whole games with a human ran over the USB cable), castling by the human, pause and resume, and switching the chessboard off during a game, each on the real chessboard. In the simulation they pass.

## Licence

Copyright (C) 2027 Oliver Baumgart. GPL 3 or later, see [LICENSE](LICENSE).

The Bluetooth commands come from [Chessnut's own description](https://github.com/chessnutech/chess_move_api) and from watching the chessboard. The program uses the [Arduino core for the ESP32](https://github.com/espressif/arduino-esp32), [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino) and [ArduinoJson](https://arduinojson.org/).
