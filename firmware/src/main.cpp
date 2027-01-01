// SPDX-License-Identifier: GPL-3.0-or-later
// A chessboard as an MCP server.
//
//   Chessnut Move  <- Bluetooth ->  this ESP32  <- Wi-Fi ->  any agent: http://chessboard.local/mcp
//
//   board.*  the chessboard itself       rules.*  the rules of chess
//   game.*   the game being played       mcp.*    what agents can see and do
//   wifisetup.*  the Wi-Fi, and the page to choose one       main   the cable (cable.h lists its messages)

#include <Arduino.h>
#include <ArduinoJson.h>

#include "board.h"
#include "cable.h"
#include "game.h"
#include "mcp.h"
#include "wifisetup.h"

static const size_t MAX_LINE = 8192;

static void sayInfo() {
  JsonDocument d;
  BoardState b = boardState();
  WifiInfo w = wifiInfo();
  d["t"] = "info";
  d["wifi_set"] = w.known;
  d["wifi"] = w.online;
  d["setup"] = w.setup;
  if (!w.problem.empty()) d["wifi_problem"] = w.problem;
  if (w.online) {
    d["ip"] = w.ip;
    d["rssi"] = w.signal;
  }
  d["board"] = b.connected;
  d["heard"] = b.heard;
  d["heap"] = ESP.getFreeHeap();
  d["heap_min"] = ESP.getMinFreeHeap();
  d["heap_block"] = ESP.getMaxAllocHeap();
  d["stack_loop"] = uxTaskGetStackHighWaterMark(nullptr);
  d["stack_mcp"] = mcpStackLeft();
  d["up"] = millis() / 1000;
  std::string s;
  serializeJson(d, s);
  cableSend(s);
}

// ---------- The cable ----------

static QueueHandle_t outbox;  // std::string*, sent by loop()

void cableSend(const std::string &json) {
  auto *s = new std::string(json);
  for (char &c : *s)
    if (c == '\n') c = ' ';  // one line per message; inside JSON texts a line break is written as \\n anyway
  if (xQueueSend(outbox, &s, pdMS_TO_TICKS(200)) != pdTRUE) delete s;
}

void cableLog(const std::string &text) {
  JsonDocument d;
  d["t"] = "log";
  d["text"] = text;
  std::string s;
  serializeJson(d, s);
  cableSend(s);
}

void cableStatus(const std::string &text, bool connected) {
  JsonDocument d;
  d["t"] = "status";
  d["text"] = text;
  d["connected"] = connected;
  std::string s;
  serializeJson(d, s);
  cableSend(s);
}

static void ack(int id, const std::string &error) {
  JsonDocument d;
  d["t"] = "ack";
  d["id"] = id;
  if (!error.empty()) d["error"] = error;
  std::string s;
  serializeJson(d, s);
  cableSend(s);
}

static int fromHex(const char *h, uint8_t *out, size_t max) {
  size_t n = strlen(h);
  if (n % 2 || n / 2 > max) return -1;
  for (size_t i = 0; i < n; i++) {
    char c = h[i];
    int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    if (v < 0) return -1;
    out[i / 2] = i % 2 ? out[i / 2] | v : v << 4;
  }
  return n / 2;
}

static void onCable(const std::string &line) {
  JsonDocument d;
  if (deserializeJson(d, line)) return;
  std::string t = d["t"] | "";
  int id = d["id"] | 0;
  if (t == "state") {
    sayInfo();
    BoardState b = boardState();
    cableStatus(b.status, b.connected);
  } else if (t == "mcp") {
    std::string body;
    serializeJson(d["body"], body);
    mcpFromCable(body);
  } else if (t == "hex") {
    uint8_t data[35];
    int n = fromHex(d["hex"] | "", data, sizeof data);
    if (n < 0 || !boardAllowed(data, n)) return ack(id, "command not allowed");
    boardSendLater(data, n);
    ack(id, "");
  } else if (t == "rules") {
    chess::Position p;
    std::string out = "{\"t\":\"rules\",\"id\":" + std::to_string(id) + ",\"moves\":\"";
    if (chess::fromFen(d["fen"] | "", p))
      for (auto &m : chess::legal(p)) out += chess::uci(m) + "=" + chess::san(p, m) + " ";
    cableSend(out + "\"}");
  } else if (t == "wifi") {
    if (!*(d["ssid"] | "")) return ack(id, "no Wi-Fi name");
    wifiJoin(d["ssid"] | "", d["pass"] | "");
    ack(id, "");
  } else if (t == "wifi_clear") {
    wifiForget();
    ack(id, "");
  }
}

void cableBegin() {
  Serial.setRxBufferSize(2048);
  Serial.begin(115200);
  outbox = xQueueCreate(32, sizeof(std::string *));
}

void cableLoop() {
  static std::string line;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n') {
      onCable(line);
      line.clear();
    } else if (c != '\r') {
      if (line.size() < MAX_LINE) line += c;
      else line.clear();
    }
  }
  std::string *s;
  while (xQueueReceive(outbox, &s, 0) == pdTRUE) {
    Serial.println(s->c_str());
    delete s;
  }
}

// ---------- Start ----------

void setup() {
  cableBegin();
  gameBegin();
  boardBegin();
  mcpBegin();
  wifiBegin();
  sayInfo();
}

void loop() {
  cableLoop();
  boardWatch();
  gameLoop();
  if (wifiLoop()) sayInfo();
  delay(5);
}
