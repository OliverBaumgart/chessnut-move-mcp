// SPDX-License-Identifier: GPL-3.0-or-later
// Runs rules.cpp on the PC for test_rules.py.
//   rules fen                lines of FEN in, one line out: fen | check | dead | uci=san ...
//   rules perft DEPTH FEN    number of positions after DEPTH half-moves
#include <cstdio>
#include <iostream>
#include "../firmware/src/rules.h"
using namespace chess;
static uint64_t perft(const Position &p, int d) {
  auto all = legal(p);
  if (d <= 1) return all.size();
  uint64_t n = 0;
  for (auto &m : all) n += perft(play(p, m), d - 1);
  return n;
}
int main(int n, char **a) {
  Position p;
  if (n == 4) {
    if (!fromFen(a[3], p)) return 1;
    printf("%llu\n", (unsigned long long)perft(p, atoi(a[2])));
    return 0;
  }
  std::string line;
  while (std::getline(std::cin, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (!fromFen(line, p)) { puts("bad"); continue; }
    printf("%s|%d|%d|", fen(p).c_str(), inCheck(p), deadPosition(p));
    for (auto &m : legal(p)) {
      std::string s = san(p, m);
      Move a1, b1;
      bool back = parse(p, s, a1).empty() && a1 == m && parse(p, uci(m), b1).empty() && b1 == m;
      printf("%s=%s%s ", uci(m).c_str(), s.c_str(), back ? "" : "UNREAD");
    }
    puts("");
  }
}
