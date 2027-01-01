// SPDX-License-Identifier: GPL-3.0-or-later
// The Chessnut Move over Bluetooth: finds it, stays connected, knows the position, drives the pieces.
#pragma once

#include <Arduino.h>

#include <string>

struct Piece {
  char kind;  // FEN letter
  uint8_t x, y, battery;  // x = y = 0: not on the board; battery 255: asleep
};

struct BoardState {
  bool connected = false;
  std::string status;
  char sq[64];             // as in rules.h, '.' for empty; only good when 'known'
  bool known = false;      // the board has reported a position since it was connected
  uint32_t seenAt = 0;     // millis() of the last report
  uint32_t changedAt = 0;  // millis() since when the position is as it is
  int battery = -1;
  bool charging = false;
  Piece pieces[34];
  int pieceCount = 0;
  uint32_t piecesAt = 0;
  uint32_t heard = 0;  // Bluetooth devices in the current search; 0 means the search itself has a problem
};

void boardBegin();
void boardWatch();  // from loop(): ends a command that hangs
BoardState boardState();

// Everything the board may be told. All return "" or what went wrong, and wait until the board has the command.
bool boardAllowed(const uint8_t *d, size_t n);
std::string boardSend(const uint8_t *d, size_t n);
void boardSendLater(const uint8_t *d, size_t n);  // without waiting
std::string boardAskLive();                       // report the position from now on
std::string boardReadPieces(BoardState &b);       // asks every piece where it is, also between two squares
std::string boardAskBattery();
std::string boardDrive(const char *sq);           // all 64 squares
std::string boardStop();
std::string boardSleep();                         // switches all pieces off
std::string boardLights(const uint8_t *colours);  // 64 colours, 0 is off
