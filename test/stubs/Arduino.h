// SPDX-License-Identifier: GPL-3.0-or-later
// Just enough of the ESP32 for game.cpp on the PC. Time is simulated: delay() lets the chessboard and the game go on.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
uint32_t millis();
void delay(uint32_t ms);
typedef bool *SemaphoreHandle_t;
#define portMAX_DELAY 0
inline SemaphoreHandle_t xSemaphoreCreateMutex() { return new bool(false); }
inline void xSemaphoreTake(SemaphoreHandle_t s, int) {
  if (*s) { puts("DEADLOCK"); exit(9); }
  *s = true;
}
inline void xSemaphoreGive(SemaphoreHandle_t s) { *s = false; }
