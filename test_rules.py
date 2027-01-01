# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks the chess rules against the chess package, and the game logic with simulated games. Build first: test/build.sh or test/build.bat

test_rules.py [games]
"""
import concurrent.futures
import random
import subprocess
import sys
from pathlib import Path

import chess

END = ".exe" if sys.platform == "win32" else ""
EXE = Path(__file__).parent / ("test/rules" + END)
# Known numbers of positions after so many half-moves (chessprogramming.org/Perft_Results)
PERFT = [(chess.STARTING_FEN, 5, 4865609),
         ("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", 4, 4085603),
         ("8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", 5, 674624),
         ("r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1", 4, 422333),
         ("rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", 4, 2103487),
         ("r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10", 4, 3894594)]


def perft(item):
    fen, depth, want = item
    got = int(subprocess.run([EXE, "perft", str(depth), fen], capture_output=True, text=True, check=True).stdout)
    assert got == want, (fen, depth, got, want)
    return got


def games(seed, count):
    """Random games; every second one without most pieces, for endings, promotions and dead positions."""
    rng, boards = random.Random(seed), []
    for n in range(count):
        b = chess.Board()
        if n % 2:
            b.clear()
            squares = rng.sample(range(64), 2 + rng.randint(0, 5))
            b.set_piece_at(squares[0], chess.Piece.from_symbol("K"))
            b.set_piece_at(squares[1], chess.Piece.from_symbol("k"))
            for s in squares[2:]:
                b.set_piece_at(s, chess.Piece.from_symbol(rng.choice("PPPpppNnBbRrQq" if 7 < s < 56 else "NnBbRrQq")))
            b.turn = rng.random() < 0.5
            if not b.is_valid():
                continue
        while not b.is_game_over() and b.ply() < 160:
            boards.append(b.copy(stack=False))
            b.push(rng.choice(list(b.legal_moves)))
        boards.append(b.copy(stack=False))
    out = subprocess.run([EXE, "fen"], input="\n".join(b.fen() for b in boards), capture_output=True, text=True, check=True)
    lines = out.stdout.splitlines()
    assert len(lines) == len(boards)
    for b, line in zip(boards, lines):
        fen, check, dead, moves = line.split("|")
        assert fen == b.fen(), (fen, b.fen())
        assert int(check) == b.is_check(), b.fen()
        assert int(dead) == b.is_insufficient_material(), b.fen()
        want = sorted(f"{m.uci()}={b.san(m)}" for m in b.legal_moves)
        assert sorted(moves.split()) == want, (b.fen(), set(moves.split()) ^ set(want))
    return len(boards)


if __name__ == "__main__":
    total = int(sys.argv[1]) if len(sys.argv) > 1 else 800
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        print("perft ok,", sum(pool.map(perft, PERFT)), "positions")
    with concurrent.futures.ProcessPoolExecutor(6) as pool:
        print("games ok,", sum(pool.map(games, range(6), [total // 6] * 6)), "positions compared")
    print(subprocess.run([EXE.with_name("game" + END)], capture_output=True, text=True, check=True).stdout.strip())
