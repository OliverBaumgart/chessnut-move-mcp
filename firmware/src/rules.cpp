// SPDX-License-Identifier: GPL-3.0-or-later
#include "rules.h"

#include <cstdlib>
#include <cstring>

namespace chess {

static bool isWhite(char c) { return c >= 'A' && c <= 'Z'; }
static char lower(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static char upper(char c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
static bool own(char c, bool white) { return c != '.' && isWhite(c) == white; }
static bool inside(int row, int col) { return row >= 0 && row < 8 && col >= 0 && col < 8; }

static const int KNIGHT[8][2] = {{-2, -1}, {-2, 1}, {-1, -2}, {-1, 2}, {1, -2}, {1, 2}, {2, -1}, {2, 1}};
static const int LINES[8][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {-1, 1}, {1, -1}, {1, 1}};  // rook, then bishop

// ---------- Attacks ----------

static bool attacked(const char *sq, int s, bool byWhite) {
  int row = s / 8, col = s % 8;
  int from = row + (byWhite ? 1 : -1);  // White pawns move towards row 0
  for (int dc = -1; dc <= 1; dc += 2)
    if (inside(from, col + dc) && sq[from * 8 + col + dc] == (byWhite ? 'P' : 'p')) return true;
  for (auto &d : KNIGHT)
    if (inside(row + d[0], col + d[1]) && sq[(row + d[0]) * 8 + col + d[1]] == (byWhite ? 'N' : 'n')) return true;
  for (int i = 0; i < 8; i++) {
    int r = row + LINES[i][0], c = col + LINES[i][1];
    for (int step = 1; inside(r, c); step++, r += LINES[i][0], c += LINES[i][1]) {
      char x = sq[r * 8 + c];
      if (x == '.') continue;
      if (own(x, byWhite)) {
        char k = lower(x);
        if (k == 'q' || k == (i < 4 ? 'r' : 'b') || (k == 'k' && step == 1)) return true;
      }
      break;
    }
  }
  return false;
}

static int kingOf(const char *sq, bool white) {
  const void *k = memchr(sq, white ? 'K' : 'k', 64);
  return k ? int((const char *)k - sq) : -1;
}

static bool kingAttacked(const char *sq, bool white) {
  int k = kingOf(sq, white);
  return k >= 0 && attacked(sq, k, !white);
}

bool inCheck(const Position &p) { return kingAttacked(p.sq, p.white); }

// ---------- Moves ----------

static void movePieces(const Position &p, const Move &m, char *sq) {
  memcpy(sq, p.sq, 64);
  char piece = sq[m.from];
  sq[m.from] = '.';
  if (lower(piece) == 'p' && m.from % 8 != m.to % 8 && sq[m.to] == '.') sq[m.from / 8 * 8 + m.to % 8] = '.';  // en passant
  sq[m.to] = m.promo ? (p.white ? upper(m.promo) : m.promo) : piece;
  if (lower(piece) == 'k' && abs(m.to - m.from) == 2) {  // castling
    int corner = m.to > m.from ? m.from + 3 : m.from - 4;
    sq[(m.from + m.to) / 2] = sq[corner];
    sq[corner] = '.';
  }
}

static std::vector<Move> candidates(const Position &p) {
  std::vector<Move> out;
  out.reserve(48);
  auto add = [&](int from, int to) { out.push_back({(uint8_t)from, (uint8_t)to, 0}); };
  auto addPawn = [&](int from, int to) {
    if (to / 8 == 0 || to / 8 == 7)
      for (char c : {'q', 'r', 'b', 'n'}) out.push_back({(uint8_t)from, (uint8_t)to, c});
    else
      add(from, to);
  };
  for (int s = 0; s < 64; s++) {
    if (!own(p.sq[s], p.white)) continue;
    int row = s / 8, col = s % 8;
    char k = lower(p.sq[s]);
    if (k == 'p') {
      int dir = p.white ? -1 : 1;
      if (!inside(row + dir, col)) continue;
      int one = s + 8 * dir;
      if (p.sq[one] == '.') {
        addPawn(s, one);
        if (row == (p.white ? 6 : 1) && p.sq[one + 8 * dir] == '.') add(s, one + 8 * dir);
      }
      for (int dc = -1; dc <= 1; dc += 2) {
        if (!inside(row + dir, col + dc)) continue;
        int to = one + dc;
        if (own(p.sq[to], !p.white)) addPawn(s, to);
        else if (to == p.ep) add(s, to);
      }
    } else if (k == 'n') {
      for (auto &d : KNIGHT)
        if (inside(row + d[0], col + d[1]) && !own(p.sq[(row + d[0]) * 8 + col + d[1]], p.white))
          add(s, (row + d[0]) * 8 + col + d[1]);
    } else {
      for (int i = k == 'b' ? 4 : 0; i < (k == 'r' ? 4 : 8); i++)
        for (int r = row + LINES[i][0], c = col + LINES[i][1]; inside(r, c); r += LINES[i][0], c += LINES[i][1]) {
          char x = p.sq[r * 8 + c];
          if (!own(x, p.white)) add(s, r * 8 + c);
          if (x != '.' || k == 'k') break;
        }
    }
  }
  // Castling: king and rook at home, nothing in between, and the king passes no attacked square.
  int home = p.white ? 60 : 4;
  char rook = p.white ? 'R' : 'r';
  uint8_t rights = p.white ? p.castle : p.castle >> 2;
  if ((rights & 3) && p.sq[home] == (p.white ? 'K' : 'k') && !attacked(p.sq, home, !p.white)) {
    const char *k = p.sq + home;
    if ((rights & 1) && k[3] == rook && k[1] == '.' && k[2] == '.' && !attacked(p.sq, home + 1, !p.white)) add(home, home + 2);
    if ((rights & 2) && k[-4] == rook && k[-1] == '.' && k[-2] == '.' && k[-3] == '.' &&
        !attacked(p.sq, home - 1, !p.white))
      add(home, home - 2);
  }
  return out;
}

std::vector<Move> legal(const Position &p) {
  std::vector<Move> all = candidates(p), out;
  out.reserve(all.size());
  char sq[64];
  for (const Move &m : all) {
    movePieces(p, m, sq);
    if (!kingAttacked(sq, p.white)) out.push_back(m);
  }
  return out;
}

static uint8_t cornerRight(int s) { return s == 63 ? 1 : s == 56 ? 2 : s == 7 ? 4 : s == 0 ? 8 : 0; }

// Keep the en passant square only if a pawn can really take there.
static void checkEnPassant(Position &p) {
  if (p.ep < 0) return;
  int ep = p.ep, row = ep / 8 + (p.white ? 1 : -1);
  for (int dc = -1; dc <= 1; dc += 2) {
    int col = ep % 8 + dc;
    if (!inside(row, col) || p.sq[row * 8 + col] != (p.white ? 'P' : 'p')) continue;
    char sq[64];
    movePieces(p, {(uint8_t)(row * 8 + col), (uint8_t)ep, 0}, sq);
    if (!kingAttacked(sq, p.white)) return;
  }
  p.ep = -1;
}

Position play(const Position &p, const Move &m) {
  Position n = p;
  char piece = lower(p.sq[m.from]);
  bool quiet = piece != 'p' && p.sq[m.to] == '.';
  movePieces(p, m, n.sq);
  if (piece == 'k') n.castle &= p.white ? ~3 : ~12;
  n.castle &= ~(cornerRight(m.from) | cornerRight(m.to));
  n.ep = piece == 'p' && abs(m.to - m.from) == 16 ? (m.from + m.to) / 2 : -1;
  n.half = quiet ? p.half + 1 : 0;
  n.full = p.full + (p.white ? 0 : 1);
  n.white = !p.white;
  checkEnPassant(n);
  return n;
}

bool isCapture(const Position &p, const Move &m) {
  return p.sq[m.to] != '.' || (lower(p.sq[m.from]) == 'p' && m.from % 8 != m.to % 8);
}

bool isCastling(const Position &p, const Move &m) { return lower(p.sq[m.from]) == 'k' && abs(m.to - m.from) == 2; }

bool deadPosition(const Position &p) {
  int knights = 0, bishops[2] = {0, 0};
  for (int s = 0; s < 64; s++) switch (lower(p.sq[s])) {
      case 'p': case 'r': case 'q': return false;
      case 'n': knights++; break;
      case 'b': bishops[(s / 8 + s) % 2]++; break;
    }
  if (knights) return knights == 1 && !bishops[0] && !bishops[1];
  return !bishops[0] || !bishops[1];  // no bishops, or all on one colour
}

uint64_t key(const Position &p) {
  uint64_t h = 1469598103934665603ULL;
  auto mix = [&](uint8_t b) { h = (h ^ b) * 1099511628211ULL; };
  for (char c : p.sq) mix(c);
  mix(p.white);
  mix(p.castle);
  mix(p.ep);
  return h;
}

// ---------- Positions as text ----------

Position start() {
  Position p;
  fromFen("rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", p);
  return p;
}

static std::vector<std::string> words(const std::string &s) {
  std::vector<std::string> out(1);
  for (char c : s) {
    if (c != ' ') out.back() += c;
    else if (!out.back().empty()) out.emplace_back();
  }
  if (out.back().empty()) out.pop_back();
  return out;
}

bool fromFen(const std::string &text, Position &out) {
  auto w = words(text);
  if (w.empty()) return false;
  Position p{};
  int s = 0, rows = 1, col = 0;
  for (char c : w[0]) {
    if (c == '/') {
      if (col != 8 || ++rows > 8) return false;
      col = 0;
    } else if (c >= '1' && c <= '8') {
      for (int i = c - '0'; i; i--, col++)
        if (s < 64) p.sq[s++] = '.';
    } else if (strchr("pnbrqkPNBRQK", c)) {
      if (s < 64) p.sq[s++] = c;
      col++;
    } else {
      return false;
    }
    if (col > 8) return false;
  }
  if (s != 64 || rows != 8 || col != 8) return false;
  p.white = w.size() < 2 || w[1] != "b";
  if (w.size() > 2)
    for (char c : w[2]) p.castle |= c == 'K' ? 1 : c == 'Q' ? 2 : c == 'k' ? 4 : c == 'q' ? 8 : 0;
  // Only rights that fit the pieces
  if (p.sq[60] != 'K') p.castle &= ~3;
  if (p.sq[4] != 'k') p.castle &= ~12;
  if (p.sq[63] != 'R') p.castle &= ~1;
  if (p.sq[56] != 'R') p.castle &= ~2;
  if (p.sq[7] != 'r') p.castle &= ~4;
  if (p.sq[0] != 'r') p.castle &= ~8;
  p.ep = w.size() > 3 ? squareOf(w[3]) : -1;
  if (p.ep >= 0 && (p.sq[p.ep] != '.' || p.ep / 8 != (p.white ? 2 : 5))) p.ep = -1;
  p.half = w.size() > 4 ? atoi(w[4].c_str()) : 0;
  p.full = w.size() > 5 ? atoi(w[5].c_str()) : 1;
  if (!p.full) p.full = 1;
  checkEnPassant(p);
  out = p;
  return true;
}

std::string boardFen(const Position &p) {
  std::string out;
  for (int r = 0; r < 8; r++) {
    int empty = 0;
    for (int c = 0; c < 8; c++) {
      char x = p.sq[r * 8 + c];
      if (x == '.') {
        empty++;
        continue;
      }
      if (empty) out += char('0' + empty);
      empty = 0;
      out += x;
    }
    if (empty) out += char('0' + empty);
    if (r < 7) out += '/';
  }
  return out;
}

std::string fen(const Position &p) {
  std::string c;
  for (int i = 0; i < 4; i++)
    if (p.castle & (1 << i)) c += "KQkq"[i];
  return boardFen(p) + (p.white ? " w " : " b ") + (c.empty() ? "-" : c) + " " + (p.ep < 0 ? "-" : squareName(p.ep)) +
         " " + std::to_string(p.half) + " " + std::to_string(p.full);
}

// ---------- Notation ----------

std::string squareName(int s) { return {char('a' + s % 8), char('8' - s / 8)}; }

int squareOf(const std::string &n) {
  if (n.size() != 2 || n[0] < 'a' || n[0] > 'h' || n[1] < '1' || n[1] > '8') return -1;
  return ('8' - n[1]) * 8 + n[0] - 'a';
}

std::string uci(const Move &m) {
  std::string s = squareName(m.from) + squareName(m.to);
  if (m.promo) s += m.promo;
  return s;
}

std::string san(const Position &p, const Move &m) {
  std::string s;
  char piece = lower(p.sq[m.from]);
  bool takes = isCapture(p, m);
  if (isCastling(p, m)) {
    s = m.to > m.from ? "O-O" : "O-O-O";
  } else {
    if (piece == 'p') {
      if (takes) s += char('a' + m.from % 8);
    } else {
      s += upper(piece);
      bool other = false, sameCol = false, sameRow = false;
      for (const Move &o : legal(p))
        if (o.to == m.to && o.from != m.from && p.sq[o.from] == p.sq[m.from]) {
          other = true;
          sameCol |= o.from % 8 == m.from % 8;
          sameRow |= o.from / 8 == m.from / 8;
        }
      std::string from = squareName(m.from);
      if (other && (sameRow || !sameCol)) s += from[0];
      if (sameCol) s += from[1];
    }
    if (takes) s += 'x';
    s += squareName(m.to);
    if (m.promo) s += std::string("=") + upper(m.promo);
  }
  Position n = play(p, m);
  if (inCheck(n)) s += legal(n).empty() ? '#' : '+';
  return s;
}

std::string parse(const Position &p, const std::string &text, Move &out) {
  std::string t;
  for (char c : text)
    if (!strchr(" x+#=!?-:.\t\r\n", c)) t += c;  // strchr also drops a zero byte
  std::vector<Move> all = legal(p);
  std::string u;
  for (char c : t) u += upper(c);
  if (u == "OO" || u == "00" || u == "OOO" || u == "000") {
    for (const Move &m : all)
      if (isCastling(p, m) && (m.to > m.from) == (u.size() == 2)) {
        out = m;
        return "";
      }
    return "castling is not possible here";
  }
  // From and to squares, such as g8f6 or e7e8q
  if (t.size() == 4 || t.size() == 5) {
    int from = squareOf(t.substr(0, 2)), to = squareOf(t.substr(2, 2));
    if (from >= 0 && to >= 0) {
      char promo = t.size() == 5 ? lower(t[4]) : 0;
      bool needs = false;
      for (const Move &m : all) {
        if (m.from != from || m.to != to) continue;
        if (m.promo == promo) {
          out = m;
          return "";
        }
        needs |= m.promo && !promo;
      }
      return needs ? "say which piece the pawn becomes, for example " + t + "q" : t + " is not a legal move here";
    }
  }
  char piece = 'p', promo = 0;
  if (!t.empty() && strchr("KQRBN", t[0])) {
    piece = lower(t[0]);
    t.erase(0, 1);
  } else if (!t.empty() && strchr("QRBNqrn", t.back())) {  // not 'b': that would be a file, and no move ends with one
    promo = lower(t.back());
    t.pop_back();
  }
  int to = t.size() >= 2 ? squareOf(t.substr(t.size() - 2)) : -1;
  std::string hint = to >= 0 ? t.substr(0, t.size() - 2) : "";
  if (to < 0 || hint.size() > 2) return "'" + text + "' is not a move I can read; write Nf6, exd5, O-O or g8f6";
  int hits = 0;
  bool needs = false;
  for (const Move &m : all) {
    if (m.to != to || lower(p.sq[m.from]) != piece || isCastling(p, m)) continue;
    std::string from = squareName(m.from);
    bool fits = true;
    for (char c : hint) fits &= c == from[0] || c == from[1];
    if (!fits || (piece == 'p' && hint.empty() && isCapture(p, m))) continue;
    if (m.promo != promo) {
      needs |= m.promo && !promo;
      continue;
    }
    out = m;
    hits++;
  }
  if (hits == 1) return "";
  if (hits > 1) return "more than one piece can go there; write the square it starts from, for example g8f6";
  if (needs) return "say which piece the pawn becomes, for example " + squareName(to) + "=Q";
  return "'" + text + "' is not a legal move here";
}

}  // namespace chess
