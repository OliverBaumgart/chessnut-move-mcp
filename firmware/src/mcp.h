// SPDX-License-Identifier: GPL-3.0-or-later
// The MCP server: http://chessboard.local/mcp, and the same over the cable for tests.
// Speaks the stateless revision 2026-07-28 and, for older agent programs, 2025-11-25, 2025-06-18 and 2025-03-26.
#pragma once

#include <Arduino.h>
#include <esp_http_server.h>

#include <string>

void mcpBegin();
void mcpStart();  // the web server, once there is a network; it then stays
size_t mcpStackLeft();
esp_err_t refuse(httpd_req_t *h, const char *status, const char *why);  // for handlers: an answer in plain text
void mcpFromCable(const std::string &body);
