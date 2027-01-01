// SPDX-License-Identifier: GPL-3.0-or-later
// Plays whole games on a pretend chessboard to check game.cpp: every move of the human must be recognized.
#include <algorithm>
#include <cstdio>
#include <random>
#include "../firmware/src/board.h"
#include "../firmware/src/cable.h"
#include "../firmware/src/game.h"
using namespace chess;

#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

// ---------- The pretend chessboard ----------
static uint32_t now_ = 0xFFFF0000u;  // millis() runs over soon, as it does after 50 days
static BoardState b;
static char table[64], goal[64];
static uint32_t arrive = 0;
static bool driving = false, stuck = false;
static int drives = 0;
static std::string between;  // pieces that stand between two squares

uint32_t millis() { return now_; }
static void step() {
  now_ += 50;
  if (driving && (int32_t)(now_ - arrive) >= 0) {
    driving = false;
    if (!stuck) memcpy(table, goal, 64);
  }
  if (b.connected && !driving) {
    if (!b.known || memcmp(b.sq, table, 64)) { memcpy(b.sq, table, 64); b.changedAt = now_; b.known = true; }
    b.seenAt = now_;
  }
  gameLoop();
}
void delay(uint32_t ms) { for (uint32_t t = 0; t < ms; t += 50) step(); }
BoardState boardState() { return b; }
std::string boardAskLive() { return b.connected ? "" : "the chessboard is not connected"; }
std::string boardReadPieces(BoardState &out) {
  if (!b.connected) return "the chessboard is not connected";
  b.pieceCount = 0;
  for (char c : std::string(table, 64) + between) if (c != '.') b.pieces[b.pieceCount++] = {c, 1, 1, 100};
  out = b;
  return "";
}
void boardSendLater(const uint8_t *, size_t) {}
std::string boardStop() { driving = false; return ""; }
std::string boardSleep() { return ""; }
std::string boardDrive(const char *sq) {
  if (!b.connected) return "the chessboard is not connected";
  memcpy(goal, sq, 64); driving = true; arrive = now_ + 4000; drives++;
  return "";
}
void cableLog(const std::string &) {}

// ---------- The pretend human ----------
static std::mt19937 rng(7);
static int pick(int n) { return rng() % n; }
static int at(int s) { return gameState().flip ? 63 - s : s; }
static void hands(const Position &p, const Move &m) {
  Position n = play(p, m);
  std::vector<int> changed;
  for (int s = 0; s < 64; s++) if (p.sq[s] != n.sq[s]) changed.push_back(s);
  if (isCastling(p, m)) {  // king and rook one after the other, in either order
    int rookFrom = m.to > m.from ? m.from + 3 : m.from - 4, rookTo = (m.from + m.to) / 2;
    int order[2][2] = {{m.from, m.to}, {rookFrom, rookTo}};
    int first = pick(2);
    for (int i = 0; i < 2; i++) {
      auto &o = order[i ^ first];
      char piece = table[at(o[0])];
      table[at(o[0])] = '.'; delay(500);
      table[at(o[1])] = piece; delay(i ? 0 : 1000 + pick(4000));
    }
    return;
  }
  std::shuffle(changed.begin(), changed.end(), rng);
  for (int s : changed) if (p.sq[s] != '.') { table[at(s)] = '.'; delay(pick(3000)); }  // lifts what leaves
  for (int s : changed) if (n.sq[s] != '.') { table[at(s)] = n.sq[s]; }
}
static void stand(const Position &p, bool flip) { for (int i = 0; i < 64; i++) table[flip ? 63 - i : i] = p.sq[i]; }

int main() {
  gameBegin();
  std::string done;
  // Nothing may drive without a chessboard, or when it sees no pieces
  CHECK(!gameNew(true, true).empty());
  b.connected = true; memset(table, '.', 64); delay(1000);
  CHECK(!gameNew(true, true).empty() && !gameSetPosition("8/8/8/8/4P3/8/8/8", false, done).empty() && drives == 0);

  int games = 0, moves = 0, castlings = 0, taken = 0;
  for (; games < 120; games++) {
    bool flip = pick(2), white = pick(2);
    stand(start(), flip); delay(500);
    CHECK(gameNew(white, false).empty());
    GameState g = gameState();
    uint16_t id = g.id;
    CHECK(g.flip == flip && g.phase == Phase::Playing);
    while (g.phase == Phase::Playing && g.moves.size() < 200) {
      auto all = legal(g.now);
      Move m = all[pick(all.size())];
      for (auto &x : all) if (isCastling(g.now, x)) m = x;
      size_t before = g.moves.size();
      if (g.humanTurn()) {
        std::string no; CHECK(!gamePlay(id, uci(m), no).empty());
        CHECK(!gameWait(300));
        hands(g.now, m);
        castlings += isCastling(g.now, m);
        CHECK(gameWait(10000));
      } else {
        CHECK(gameWait(0));
        CHECK(!gamePlay(id + 1, uci(m), done).empty());
        CHECK(!gamePlay(id, "e9", done).empty());
        CHECK(gamePlay(id, pick(2) ? uci(m) : san(g.now, m), done).empty());
        CHECK(done.find("in place") != std::string::npos);
      }
      GameState n = gameState();
      CHECK(n.moves.size() == before + 1 && n.moves.back() == m && n.problem.empty());
      if (pick(40) == 0) {  // a power cut
        gameBegin(); GameState r = gameState();
        CHECK(r.id == n.id && r.phase == n.phase && fen(r.now) == fen(n.now) && r.sans == n.sans && r.flip == flip && r.humanWhite == white && r.reason == n.reason);
      }
      if (pick(60) == 0 && n.phase == Phase::Playing && n.moves.size() > 4) {  // moves taken back
        CHECK(gameTakeBack(id, 2, done).empty());
        GameState t = gameState();
        CHECK(t.moves.size() == n.moves.size() - 2);
        if (t.phase == Phase::Paused) {  // a captured piece is missing: the human puts all pieces right
          stand(t.now, flip); delay(500);
          CHECK(gameResume(id, false, done).empty());
        }
        CHECK(gameState().phase == Phase::Playing);
        taken++;
        n = gameState();
      }
      moves++; g = n;
    }
    if (g.phase == Phase::Playing) CHECK(gameEnd(id, pick(2) ? "draw_agreed" : "human_resigns").empty());
    CHECK(gameState().phase == Phase::Over && !gameState().result.empty());
  }

  // A wrong move: told once, and gone when it is put right
  stand(start(), false); delay(500);
  CHECK(gameNew(true, false).empty());
  uint16_t id = gameState().id;
  table[52] = '.'; table[28] = 'P';  // e2 to e5
  CHECK(!gameWait(20000)); CHECK(gameWait(10000));
  CHECK(gameState().problem.find("e5 should have nothing but has a white pawn") != std::string::npos);
  CHECK(!gameWait(30000));
  table[28] = '.'; table[36] = 'P';  // e4
  CHECK(gameWait(3000)); CHECK(gameState().sans.back() == "e4" && gameState().problem.empty());
  // The piece gets stuck on its way, and the human helps
  stuck = true;
  CHECK(gamePlay(id, "e5", done).empty());
  CHECK(done.find("still on their way") != std::string::npos);
  delay(70000);
  table[12] = '.'; table[28] = 'p'; stuck = false; delay(2000);
  CHECK(gameState().humanTurn() && gameState().problem.empty());
  // The chessboard goes away, and the pieces are moved around meanwhile
  b.connected = b.known = false; delay(1000);
  CHECK(!gameWait(5000));
  b.connected = true; delay(1000);
  hands(gameState().now, {62, 45, 0}); CHECK(gameWait(5000)); CHECK(gameState().sans.back() == "Nf3");
  table[35] = 'N'; table[45] = '.'; delay(2000);  // d4, which no knight could have reached
  int had = drives;
  CHECK(!gamePlay(id, "Nc6", done).empty() && drives == had);  // the pieces don't match: nothing drives
  CHECK(gamePause(id).empty() && !gameResume(id, false, done).empty());
  CHECK(gameResume(id, true, done).empty() && drives == had + 1 && gameState().phase == Phase::Playing);
  CHECK(!gameNew(true, false).empty() && !gameSetPosition("8/8/8/8/4P3/8/8/8", false, done).empty());
  CHECK(!gameSleep().empty());
  // Pieces between two squares count, pieces beside the board don't
  CHECK(gameEnd(id, "stopped").empty());
  CHECK(gameSleep().empty());
  stand(start(), false); table[0] = table[9] = table[60] = '.'; delay(500); had = drives;
  between = "r"; CHECK(!gameNew(true, true).empty() && drives == had);
  CHECK(!gameSetPosition(fen(start()), false, done).empty() && drives == had);
  between = "rpK"; CHECK(!gameNew(true, false).empty() && drives == had);
  CHECK(gameNew(true, true).empty() && drives == had + 1 && gameState().phase == Phase::Playing && !gameState().flip);
  // White at the printed rank 8: what the human reads are the printed names
  CHECK(gameEnd(gameState().id, "stopped").empty());
  stand(start(), true); delay(500);
  CHECK(gameNew(true, false).empty() && gameState().flip);
  CHECK(printedName(squareOf("f7"), true) == "c2" && printedName(squareOf("f7"), false) == "f7");
  table[63 - 52] = '.'; table[63 - 28] = 'P';  // e2 to e5
  CHECK(gameWait(30000));
  CHECK(gameState().problem.find("d4 (e5 in the game) should have nothing but has a white pawn") != std::string::npos);
  // The human rests on the way, changes the move, or puts the piece back, before the agent has answered
  table[63 - 28] = '.'; table[63 - 44] = 'P'; CHECK(gameWait(5000)); CHECK(gameState().sans.back() == "e3");
  table[63 - 44] = '.'; table[63 - 36] = 'P'; delay(3000);
  CHECK(gameState().sans.back() == "e4" && gameState().moves.size() == 1 && !gameState().humanTurn() && gameState().problem.empty());
  table[63 - 36] = '.'; table[63 - 52] = 'P'; delay(3000);
  CHECK(gameState().moves.empty() && gameState().humanTurn()); CHECK(!gameWait(3000));
  table[63 - 52] = '.'; table[63 - 36] = 'P'; CHECK(gameWait(5000)); CHECK(gamePlay(gameState().id, "d5", done).empty());
  table[63 - 36] = '.'; table[63 - 28] = 'P'; CHECK(gameWait(5000)); CHECK(gameState().sans.back() == "e5");
  table[63 - 28] = '.'; table[63 - 36] = 'P'; delay(3000);  // back again: only the last move goes
  CHECK(gameState().moves.size() == 2 && gameState().humanTurn());
  table[63 - 36] = '.'; table[63 - 27] = 'P'; CHECK(gameWait(5000)); CHECK(gameState().sans.back() == "exd5");
  {
    GameState kept = gameState(); gameBegin(); CHECK(gameState().sans == kept.sans);
  }
  printf("games ok, %d games, %d moves, %d castlings by hand, %d times taken back\n", games, moves, castlings, taken);
}
