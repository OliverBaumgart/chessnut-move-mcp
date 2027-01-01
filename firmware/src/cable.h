// SPDX-License-Identifier: GPL-3.0-or-later
// The USB cable: one JSON line per message. For setting up the Wi-Fi, for watching, and for tests without Wi-Fi.
//   from the PC: {"t":"state"}  {"t":"wifi","ssid":..,"pass":..}  {"t":"wifi_clear"}
//                {"t":"mcp","body":{..}}   the same MCP request as over Wi-Fi, in its older form without headers
//                {"t":"hex","id":..,"hex":..}  {"t":"rules","fen":..}   for tests
//   to the PC:   {"t":"info",..}  {"t":"status",..}  {"t":"log","text":..}  {"t":"ack",..}  {"t":"mcp","body":{..}}
#pragma once

#include <string>

void cableBegin();
void cableLoop();
void cableSend(const std::string &json);  // from any task
void cableLog(const std::string &text);
void cableStatus(const std::string &text, bool connected);
