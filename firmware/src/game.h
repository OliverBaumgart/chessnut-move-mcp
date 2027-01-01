// SPDX-License-Identifier: GPL-3.0-or-later
// The game between a human at the chessboard and an agent: its state, its moves, and recognizing the human's move.
#pragma once

#include <Arduino.h>

#include <string>
#include <vector>

#include "rules.h"

enum class Phase : uint8_t { Idle, Playing, Paused, Over };

struct GameState {
  Phase phase = Phase::Idle;
  uint16_t id = 0;
  bool humanWhite = true;
  bool flip = false;  // White sits where the board has its rank 8
  std::string result;  // "1-0", "0-1", "1/2-1/2" or "*", when over
  std::string reason;
  std::vector<chess::Move> moves;
  // Worked out from the moves
  chess::Position now;
  std::vector<std::string> sans;
  // At the moment
  bool driving = false;
  std::string problem;  // what does not fit on the chessboard, in words for the human
  bool humanTurn() const { return now.white == humanWhite; }
};

void gameBegin();  // loads the saved game
void gameLoop();   // recognizes moves and watches the pieces drive; from loop(), never waits
GameState gameState();

// The name the chessboard has printed on a square. It differs from the game's when White sits at the printed rank 8.
std::string printedName(int square, bool flip);

// All return "" or what went wrong, in words for the agent.
std::string gameNew(bool humanWhite, bool arrange);
std::string gamePlay(uint16_t id, const std::string &move, std::string &done);  // waits until the pieces stand, at most 25 s
std::string gameTakeBack(uint16_t id, int halfMoves, std::string &done);
std::string gamePause(uint16_t id);
std::string gameResume(uint16_t id, bool arrange, std::string &done);
std::string gameEnd(uint16_t id, const std::string &how);
std::string gameSetPosition(const std::string &fen, bool flip, std::string &done);
std::string gameStop();
std::string gameSleep();  // all pieces, while nobody plays

// Waits until it is the agent's turn, the game is not running, or something on the chessboard needs the human.
// Returns false when the time is up.
bool gameWait(uint32_t ms);
