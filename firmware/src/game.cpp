// SPDX-License-Identifier: GPL-3.0-or-later
#include "game.h"

#include <Preferences.h>

#include "board.h"
#include "cable.h"

using namespace chess;

static const uint32_t STEADY = 1500, STEADY_ROOK = 6000, UNCLEAR = 25000, DRIVE_LIMIT = 60000, TOOL_LIMIT = 25000;
static const size_t MAX_MOVES = 600;

static SemaphoreHandle_t lock_;
static GameState g;
static Preferences store;
static bool problemTold = true;  // whether an agent waiting for a move has heard of it

// What the pieces are driving to
static char target[64];
static uint32_t driveStart = 0, nudged = 0;
static bool driveOk = true;

struct Lock {
  Lock() { xSemaphoreTake(lock_, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(lock_); }
};

// ---------- Small helpers ----------

static void turned(const char *in, bool flip, char *out) {
  for (int i = 0; i < 64; i++) out[i] = in[flip ? 63 - i : i];
}

static const char *pieceName(char c) {
  switch (c) {
    case 'P': return "white pawn"; case 'N': return "white knight"; case 'B': return "white bishop";
    case 'R': return "white rook"; case 'Q': return "white queen"; case 'K': return "white king";
    case 'p': return "black pawn"; case 'n': return "black knight"; case 'b': return "black bishop";
    case 'r': return "black rook"; case 'q': return "black queen"; case 'k': return "black king";
  }
  return "nothing";
}

std::string printedName(int s, bool flip) { return squareName(flip ? 63 - s : s); }

// "e4 should have a white pawn but has nothing; ...", with the printed names first, because the human reads those
static std::string differences(const char *want, const char *have, bool flip) {
  std::string out;
  int n = 0;
  for (int s = 0; s < 64; s++) {
    if (want[s] == have[s]) continue;
    if (++n > 6) continue;
    if (n > 1) out += "; ";
    out += printedName(s, flip) + (flip ? " (" + squareName(s) + " in the game)" : "") + " should have " + (want[s] == '.' ? "" : "a ") + pieceName(want[s]) + " but has " +
           (have[s] == '.' ? "" : "a ") + pieceName(have[s]);
  }
  if (n > 6) out += "; and " + std::to_string(n - 6) + " more squares";
  return out;
}

// Pieces the position needs that are not on the board. Counts what the pieces report themselves: a piece between two
// squares is missing in the position, but it can drive.
static std::string missing(const char *want, const BoardState &b) {
  std::string out;
  for (const char *k = "KQRBNPkqrbnp"; *k; k++) {
    int n = 0;
    for (int s = 0; s < 64; s++) n += want[s] == *k;
    for (int i = 0; i < b.pieceCount; i++) n -= b.pieces[i].kind == *k && (b.pieces[i].x || b.pieces[i].y);
    if (n > 0) out += (out.empty() ? "" : ", ") + std::to_string(n) + " " + pieceName(*k) + (n > 1 ? "s" : "");
  }
  return out;
}

static bool isEmpty(const char *sq) {
  for (int s = 0; s < 64; s++)
    if (sq[s] != '.') return false;
  return true;
}

// Asks the chessboard where the pieces are now. Nothing may drive without a fresh answer.
static std::string freshPosition(char *sq) {
  uint32_t asked = millis();
  BoardState b = boardState();
  if (!b.connected) return "the chessboard is not connected (" + b.status + ")";
  std::string error = boardAskLive();
  if (!error.empty()) return error;
  while (millis() - asked < 4000) {
    b = boardState();
    if (b.known && (int32_t)(b.seenAt - asked) > 0) {
      if (isEmpty(b.sq))
        return "the chessboard reports every square as empty. Either no piece stands on it, the pieces are asleep "
               "(the powered charging pad wakes them), or the chessboard needs a restart. Nothing was driven";
      memcpy(sq, b.sq, 64);
      return "";
    }
    delay(50);
  }
  return "the chessboard did not report its position. Nothing was driven";
}

// ---------- The game and its memory ----------

static void setProblem(const std::string &text) {  // locked
  if (g.problem == text) return;
  g.problem = text;
  problemTold = text.empty();
}

static void work() {  // locked: everything that follows from the moves
  Position p = start();
  g.sans.clear();
  for (const Move &m : g.moves) {
    g.sans.push_back(san(p, m));
    p = play(p, m);
  }
  g.now = p;
}

static void save() {  // locked
  std::string d;
  d += char(1);  // version of this format
  d += char(g.phase);
  d += char(g.id & 255);
  d += char(g.id >> 8);
  d += char((g.humanWhite ? 1 : 0) | (g.flip ? 2 : 0));
  d += g.result + '\n' + g.reason + '\n';
  for (const Move &m : g.moves) {
    d += char(m.from);
    d += char(m.to);
    d += m.promo;
  }
  store.putBytes("game", d.data(), d.size());
}

static void load() {
  size_t n = store.getBytesLength("game");
  if (n < 7) return;
  std::string d(n, 0);
  store.getBytes("game", &d[0], n);
  if (d[0] != 1) return;
  size_t a = d.find('\n', 5), b = a == std::string::npos ? a : d.find('\n', a + 1);
  if (b == std::string::npos || (n - b - 1) % 3) return;
  GameState old;
  old.phase = (Phase)d[1];
  old.id = (uint8_t)d[2] | (uint8_t)d[3] << 8;
  old.humanWhite = d[4] & 1;
  old.flip = d[4] & 2;
  old.result = d.substr(5, a - 5);
  old.reason = d.substr(a + 1, b - a - 1);
  Position p = start();
  for (size_t i = b + 1; i < n; i += 3) {  // only a game that follows the rules is taken
    Move m{(uint8_t)d[i], (uint8_t)d[i + 1], d[i + 2]}, same;
    if (m.from > 63 || m.to > 63 || !parse(p, uci(m), same).empty()) return;
    old.moves.push_back(m);
    p = play(p, m);
  }
  g = old;
  work();
}

static void over(const std::string &result, const std::string &reason) {  // locked
  g.phase = Phase::Over;
  g.result = result;
  g.reason = reason;
  setProblem("");
}

static void add(const Move &m) {  // locked
  g.sans.push_back(san(g.now, m));
  g.moves.push_back(m);
  g.now = play(g.now, m);
  setProblem("");
  if (legal(g.now).empty()) {
    if (inCheck(g.now)) over(g.now.white ? "0-1" : "1-0", "checkmate");
    else over("1/2-1/2", "stalemate");
  } else if (deadPosition(g.now)) {
    over("1/2-1/2", "not enough pieces left for a checkmate");
  } else if (g.now.half >= 100) {
    over("1/2-1/2", "50 moves without a capture or a pawn move");
  } else {
    int seen = 1;
    uint64_t k = key(g.now);
    Position p = start();
    for (const Move &x : g.moves) {
      if (key(p) == k) seen++;  // the last position itself is not compared
      p = play(p, x);
    }
    if (seen >= 3) over("1/2-1/2", "the same position three times");
  }
  if (g.phase == Phase::Playing && g.moves.size() >= MAX_MOVES) over("*", "the game got too long for my memory");
  save();
}

GameState gameState() {
  Lock l;
  return g;
}

void gameBegin() {
  lock_ = xSemaphoreCreateMutex();
  g.now = start();
  store.begin("chess-game");
  load();
}

// ---------- Driving ----------

static void aim(const char *want, bool flip) {  // locked: from here on the pieces count as moving
  turned(want, flip, target);
  g.driving = true;
  driveStart = nudged = millis();
  driveOk = false;
}

static std::string go() {
  char raw[64];
  {
    Lock l;
    memcpy(raw, target, 64);
  }
  std::string error = boardDrive(raw);
  if (!error.empty()) {
    Lock l;
    g.driving = false;
  }
  return error;
}

// Starts driving the pieces to a position, seen from White's side.
static std::string drive(const char *want, bool flip) {
  {
    Lock l;
    if (g.driving) return "the pieces are still moving";
    aim(want, flip);
  }
  return go();
}

// Waits for the pieces and says how it went.
static std::string arrived(const char *want, bool flip) {
  uint32_t begin = millis();
  for (;;) {
    {
      Lock l;
      if (!g.driving) break;
    }
    if (millis() - begin > TOOL_LIMIT) break;
    delay(100);
  }
  bool driving, ok;
  {
    Lock l;
    driving = g.driving;
    ok = driveOk;
  }
  if (ok && !driving) return "The pieces are in place.";
  BoardState b = boardState();
  if (!b.known) return "The chessboard does not report a position at the moment; ask the human to check the pieces.";
  char have[64];
  turned(b.sq, flip, have);
  std::string d = differences(want, have, flip);
  if (d.empty()) return "The pieces are in place.";
  return std::string(driving ? "The pieces are still on their way: " : "The pieces did not get there by themselves. Ask the human to put this right: ") + d + ".";
}

static void watchDrive(const BoardState &b) {  // locked
  uint32_t t = millis();
  if (b.known && (int32_t)(b.seenAt - driveStart) > 0 && !memcmp(b.sq, target, 64)) {
    g.driving = false;
    driveOk = true;
    cableLog("pieces in place after " + std::to_string(t - driveStart) + " ms");
  } else if (!b.connected || t - driveStart > DRIVE_LIMIT) {
    g.driving = false;
    cableLog("pieces not in place");
  } else {
    // The chessboard stops reporting while the pieces drive; ask again when it stays quiet.
    uint32_t last = b.known && (int32_t)(b.seenAt - nudged) > 0 ? b.seenAt : nudged;
    if (t - last > 8000) {
      static const uint8_t LIVE[] = {0x21, 0x01, 0x00};
      boardSendLater(LIVE, 3);
      nudged = t;
    }
  }
}

// ---------- Recognizing the human's move ----------

// The human's move that leads from 'p' to the pieces as they stand.
static bool findMove(const Position &p, const char *have, Move &found) {
  for (const Move &m : legal(p)) {
    if (memcmp(play(p, m).sq, have, 64)) continue;
    found = m;
    return true;
  }
  return false;
}

// A hand that rests for a moment looks like a finished move, and people change their mind. Until the agent has
// answered, the human may therefore put the piece back or finish the move elsewhere.
static bool changedMind(const char *have) {  // locked, on the agent's turn
  if (g.moves.empty()) return false;
  Position before = start();
  for (size_t i = 0; i + 1 < g.moves.size(); i++) before = play(before, g.moves[i]);
  Move m;
  bool back = !memcmp(before.sq, have, 64);
  if (!back && !findMove(before, have, m)) return false;
  cableLog("human took back " + g.sans.back());
  g.moves.pop_back();
  work();
  setProblem("");
  if (back) save();
  else add(m);
  return true;
}

void gameLoop() {
  static uint32_t last = 0;
  if (millis() - last < 100) return;
  last = millis();
  BoardState b = boardState();
  Lock l;
  if (g.driving) return watchDrive(b);
  if (g.phase != Phase::Playing || !b.known || millis() - b.seenAt > 3000) return;
  char have[64];
  turned(b.sq, g.flip, have);
  if (!memcmp(have, g.now.sq, 64)) return setProblem("");
  uint32_t still = millis() - b.changedAt;
  if (still < STEADY) return;
  if (g.humanTurn()) {
    Move m;
    if (findMove(g.now, have, m)) {
      // A rook next to the king may be the first half of castling.
      bool rook = (g.now.sq[m.from] | 32) == 'r' && (g.now.castle & (g.now.white ? 3 : 12));
      if (rook && still < STEADY_ROOK) return;
      add(m);
      cableLog("human played " + g.sans.back());
      return;
    }
  } else if (changedMind(have)) {
    return;
  }
  if (still < UNCLEAR) return;
  if (isEmpty(have)) return setProblem("The chessboard reports every square as empty; it may need a restart.");
  std::string d = differences(g.now.sq, have, g.flip);
  if (g.humanTurn()) {
    for (int c = 0; c < 8; c++)
      if (have[c] == 'P' || have[56 + c] == 'p')
        return setProblem("A pawn stands on the last rank. Replace it with the piece it becomes.");
    setProblem("The pieces fit no legal move. Compared with the position before the move: " + d + ".");
  } else {
    setProblem("It is the agent's turn, but the pieces don't match the game: " + d + ".");
  }
}

bool gameWait(uint32_t ms) {
  uint32_t begin = millis();
  for (;;) {
    {
      Lock l;
      if (g.phase != Phase::Playing || (!g.humanTurn() && !g.driving)) return true;
      if (!problemTold) {
        problemTold = true;
        return true;
      }
    }
    if (millis() - begin >= ms) return false;
    delay(100);
  }
}

// ---------- What agents can do ----------

static std::string wrongGame(uint16_t id) {  // locked
  if (g.phase == Phase::Idle) return "there is no game; start one with new_game";
  if (id != g.id) return "that is game " + std::to_string(id) + ", but the current one is game " + std::to_string(g.id);
  if (g.phase == Phase::Over) return "game " + std::to_string(g.id) + " is over: " + g.result + ", " + g.reason;
  return "";
}

// Makes the chessboard show a position. With 'arrange' the pieces drive there, if all of them are on the board.
static std::string bringTo(const char *want, bool flip, bool arrange, std::string &done) {
  char raw[64], have[64];
  std::string error = freshPosition(raw);
  if (!error.empty()) return error;
  turned(raw, flip, have);
  if (!memcmp(want, have, 64)) {
    done = "The pieces are in place.";
    return "";
  }
  BoardState b;
  error = boardReadPieces(b);
  if (!error.empty()) return error;
  std::string lacks = missing(want, b);
  if (!lacks.empty()) return "these pieces are not on the chessboard: " + lacks + ". Ask the human to put them on it, on any square";
  if (!arrange) return "the pieces don't stand right: " + differences(want, have, flip) + ". Ask the human to move them, or use arrange_pieces";
  error = drive(want, flip);
  if (error.empty()) done = arrived(want, flip);
  return error;
}

std::string gameNew(bool humanWhite, bool arrange) {
  {
    Lock l;
    if (g.driving) return "the pieces are still moving";
    if ((g.phase == Phase::Playing || g.phase == Phase::Paused) && !g.moves.empty())
      return "game " + std::to_string(g.id) + " is not finished. Carry on with it, or close it with end_game first";
  }
  char raw[64], have[64];
  std::string error = freshPosition(raw);
  if (!error.empty()) return error;
  Position first = start();
  // White can sit on either side: see which way round the starting position fits better.
  int same = 0, other = 0;
  for (int s = 0; s < 64; s++) {
    if (raw[s] == '.') continue;
    same += raw[s] == first.sq[s];
    other += raw[s] == first.sq[63 - s];
  }
  bool flip = other > same && other >= 16;
  turned(raw, flip, have);
  if (memcmp(first.sq, have, 64)) {
    std::string done;
    error = bringTo(first.sq, flip, arrange, done);
    if (!error.empty()) return error;
    if (done != "The pieces are in place.") return done + " Then start the game again";
  }
  Lock l;
  uint16_t id = g.id + 1;
  g = GameState();
  g.id = id ? id : 1;
  g.phase = Phase::Playing;
  g.humanWhite = humanWhite;
  g.flip = flip;
  work();
  problemTold = true;
  save();
  return "";
}

std::string gamePlay(uint16_t id, const std::string &text, std::string &done) {
  char raw[64], have[64];
  {
    Lock l;
    std::string error = wrongGame(id);
    if (!error.empty()) return error;
    if (g.phase == Phase::Paused) return "the game is paused; use resume_game first";
    if (g.driving) return "the pieces are still moving";
    if (g.humanTurn()) return "it is the human's turn; use wait_for_move";
    Move m;
    error = parse(g.now, text, m);
    if (!error.empty()) return error;
  }
  std::string error = freshPosition(raw);
  if (!error.empty()) return error;
  Position next;
  bool flip;
  {
    Lock l;  // the game may have changed in the meantime
    error = wrongGame(id);
    if (!error.empty()) return error;
    if (g.phase != Phase::Playing || g.driving || g.humanTurn()) return "the game has changed in the meantime; use get_state";
    Move m;
    error = parse(g.now, text, m);
    if (!error.empty()) return error;
    flip = g.flip;
    turned(raw, flip, have);
    if (memcmp(have, g.now.sq, 64))
      return "the pieces don't match the game: " + differences(g.now.sq, have, flip) + ". Ask the human to put this right, then play the move again";
    next = play(g.now, m);
    add(m);
    aim(next.sq, flip);
    done = "You played " + g.sans.back() + ". ";
  }
  error = go();
  // The move counts even when driving fails: the human can move the piece by hand.
  if (error.empty()) done += arrived(next.sq, flip);
  else done += "The piece did not drive (" + error + "). Ask the human to make your move on the chessboard.";
  return "";
}

std::string gameTakeBack(uint16_t id, int n, std::string &done) {
  Position now;
  bool flip;
  {
    Lock l;
    if (g.phase == Phase::Over && g.id == id && g.reason != "") {
      // A finished game may go on from an earlier move.
    } else {
      std::string error = wrongGame(id);
      if (!error.empty()) return error;
    }
    if (g.driving) return "the pieces are still moving";
    if (n < 1 || n > (int)g.moves.size()) return "there are " + std::to_string(g.moves.size()) + " half-moves to take back";
    g.moves.resize(g.moves.size() - n);
    g.phase = Phase::Paused;  // until the pieces stand right
    g.result = g.reason = "";
    setProblem("");
    work();
    save();
    now = g.now;
    flip = g.flip;
  }
  std::string error = bringTo(now.sq, flip, true, done);
  if (!error.empty() || done != "The pieces are in place.") {
    done = "The moves are taken back, and the game is paused. " + (error.empty() ? done : "But " + error + ".") +
           " Then use resume_game.";
    return "";
  }
  Lock l;
  g.phase = Phase::Playing;
  save();
  return "";
}

std::string gamePause(uint16_t id) {
  Lock l;
  std::string error = wrongGame(id);
  if (!error.empty()) return error;
  g.phase = Phase::Paused;
  setProblem("");
  save();
  return "";
}

std::string gameResume(uint16_t id, bool arrange, std::string &done) {
  Position now;
  bool flip;
  {
    Lock l;
    std::string error = wrongGame(id);
    if (!error.empty()) return error;
    if (g.phase == Phase::Playing) return "the game is already running";
    if (g.driving) return "the pieces are still moving";
    now = g.now;
    flip = g.flip;
  }
  std::string error = bringTo(now.sq, flip, arrange, done);
  if (!error.empty()) return error;
  if (done != "The pieces are in place.") return done + " Then use resume_game again";
  Lock l;
  g.phase = Phase::Playing;
  save();
  return "";
}

std::string gameEnd(uint16_t id, const std::string &how) {
  Lock l;
  std::string error = wrongGame(id);
  if (!error.empty()) return error;
  const char *human = g.humanWhite ? "0-1" : "1-0", *agent = g.humanWhite ? "1-0" : "0-1";  // the winner
  if (how == "human_resigns") over(human, "the human resigned");
  else if (how == "agent_resigns") over(agent, "the agent resigned");
  else if (how == "draw_agreed") over("1/2-1/2", "draw agreed");
  else if (how == "stopped") over("*", "stopped without a result");
  else return "'how' must be human_resigns, agent_resigns, draw_agreed or stopped";
  save();
  return "";
}

std::string gameSetPosition(const std::string &fen, bool flip, std::string &done) {
  Position p;
  if (!fromFen(fen, p)) return "'" + fen + "' is not a position in FEN";
  if (isEmpty(p.sq)) return "an empty position would drive nothing";
  {
    Lock l;
    if (g.phase == Phase::Playing) return "a game is running; pause_game or end_game first";
  }
  return bringTo(p.sq, flip, true, done);
}

std::string gameSleep() {
  {
    Lock l;
    if (g.phase == Phase::Playing) return "a game is running; pause_game or end_game first";
    if (g.driving) return "the pieces are still moving";
  }
  return boardSleep();
}

std::string gameStop() {
  std::string error = boardStop();
  Lock l;
  if (error.empty()) g.driving = false;
  return error;
}
