// SPDX-License-Identifier: GPL-3.0-or-later
// The rules of chess: legal moves, notation, check, mate and draws.
// Plain C++ without anything from the ESP32, so that it can also be built and checked on the PC (test_rules.py).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace chess {

// Squares count like a printed board: a8 = 0, h8 = 7, a1 = 56, h1 = 63.
struct Move {
  uint8_t from = 0, to = 0;
  char promo = 0;  // 'q', 'r', 'b', 'n' or 0
  bool operator==(const Move &o) const { return from == o.from && to == o.to && promo == o.promo; }
};

struct Position {
  char sq[64];  // FEN letters, '.' for empty
  bool white;   // White to move
  uint8_t castle;  // 1 K, 2 Q, 4 k, 8 q
  int8_t ep;       // square behind a pawn that can really be taken en passant, or -1
  uint16_t half, full;
};

Position start();
bool fromFen(const std::string &fen, Position &out);
std::string fen(const Position &p);
std::string boardFen(const Position &p);  // only the pieces

std::vector<Move> legal(const Position &p);
bool inCheck(const Position &p);  // the side to move
Position play(const Position &p, const Move &m);
bool isCapture(const Position &p, const Move &m);
bool isCastling(const Position &p, const Move &m);
bool deadPosition(const Position &p);  // not enough material for mate
uint64_t key(const Position &p);       // the same for positions that count as repeated

std::string squareName(int s);
int squareOf(const std::string &name);  // -1 if it isn't one
std::string uci(const Move &m);
std::string san(const Position &p, const Move &m);
// Reads Nf6, exd5, O-O, e8=Q, g8f6 ... Returns "" when it found exactly one legal move, otherwise what is wrong.
std::string parse(const Position &p, const std::string &text, Move &out);

}  // namespace chess
