// SPDX-License-Identifier: GPL-3.0-or-later
#include "board.h"

#include <NimBLEDevice.h>

#include "cable.h"

static const char *BOARD_NAME = "Chessnut Move";
static const uint8_t LIVE[] = {0x21, 0x01, 0x00}, BATTERY[] = {0x41, 0x01, 0x0c}, PIECES[] = {0x41, 0x01, 0x0b},
                     SLEEP[] = {0x41, 0x01, 0x18};

// ---------- What is known about the board ----------

static SemaphoreHandle_t lock_;
static BoardState state;

static void setStatus(const char *text, bool connected = false) {
  xSemaphoreTake(lock_, portMAX_DELAY);
  bool changed = state.status != text || state.connected != connected;
  state.status = text;
  state.connected = connected;
  if (!connected) state.known = false;  // an old position must never pass for the real one
  xSemaphoreGive(lock_);
  if (changed) cableStatus(text, connected);
}

BoardState boardState() {
  xSemaphoreTake(lock_, portMAX_DELAY);
  BoardState s = state;
  xSemaphoreGive(lock_);
  return s;
}

// Two squares per byte, from h8 to a1; the first square of each pair (h, f, d, b) is in the low half.
static const char CODES[] = ".qkbpnRPrBNQK...";

static void onPosition(NimBLERemoteCharacteristic *, uint8_t *p, size_t n, bool) {
  if (n < 34) return;
  char sq[64];
  for (int i = 0; i < 64; i++) {
    uint8_t b = p[2 + i / 2];
    sq[i / 8 * 8 + 7 - i % 8] = CODES[i % 2 ? b >> 4 : b & 15];
  }
  xSemaphoreTake(lock_, portMAX_DELAY);
  state.seenAt = millis();
  bool news = !state.known || memcmp(sq, state.sq, 64);
  if (news) {
    memcpy(state.sq, sq, 64);
    state.changedAt = state.seenAt;
    state.known = true;
  }
  xSemaphoreGive(lock_);
  if (news) cableLog("position " + std::string(sq, 64));
}

static void onReply(NimBLERemoteCharacteristic *, uint8_t *p, size_t n, bool) {
  if (n < 5 || p[0] != 0x41) return;
  xSemaphoreTake(lock_, portMAX_DELAY);
  if (p[2] == 0x0c) {
    state.charging = p[3] == 1;
    state.battery = p[4];
  } else if (p[2] == 0x0b) {
    int count = 0;
    for (size_t i = 3; i + 3 < n && count < 34; i += 4) {
      // These numbers are not the ones of a position
      char kind = p[i] >= 1 && p[i] <= 12 ? "PRNBQKprnbqk"[p[i] - 1] : '?';
      state.pieces[count++] = {kind, p[i + 1], p[i + 2], p[i + 3]};
    }
    state.pieceCount = count;
    state.piecesAt = millis();
  }
  xSemaphoreGive(lock_);
}

// ---------- Commands ----------

struct Command {
  uint8_t len;
  uint8_t data[35];
  uint32_t since;
  SemaphoreHandle_t done;  // null: nobody waits
  std::string *error;
};

static QueueHandle_t commands;
static volatile uint32_t writeStarted = 0;
static NimBLEClient *client = nullptr;
static NimBLERemoteCharacteristic *writer = nullptr;

// Position, status, lights, driving and sleep. Never firmware, Wi-Fi or pairing.
bool boardAllowed(const uint8_t *d, size_t n) {
  if (n == 3) return !memcmp(d, LIVE, 3) || !memcmp(d, BATTERY, 3) || !memcmp(d, PIECES, 3) || !memcmp(d, SLEEP, 3);
  if (n == 35) return d[0] == 0x42 && d[1] == 0x21;
  if (n == 34) return d[0] == 0x43 && d[1] == 0x20;
  return false;
}

static void finish(Command &c, const char *error) {
  if (!c.done) return;
  *c.error = error;
  xSemaphoreGive(c.done);
}

std::string boardSend(const uint8_t *d, size_t n) {
  if (!boardAllowed(d, n)) return "command not allowed";
  if (!boardState().connected) return "the chessboard is not connected";
  std::string error;
  Command c{};
  c.len = n;
  memcpy(c.data, d, n);
  c.since = millis();
  c.done = xSemaphoreCreateBinary();
  c.error = &error;
  if (xQueueSend(commands, &c, 0) == pdTRUE) xSemaphoreTake(c.done, portMAX_DELAY);  // the board task answers every command
  else error = "the chessboard is busy";
  vSemaphoreDelete(c.done);
  return error;
}

void boardSendLater(const uint8_t *d, size_t n) {
  if (!boardAllowed(d, n) || !boardState().connected) return;
  Command c{};
  c.len = n;
  memcpy(c.data, d, n);
  c.since = millis();
  xQueueSend(commands, &c, 0);
}

static bool write(const uint8_t *d, size_t n) {
  writeStarted = millis() | 1;
  bool ok = writer && writer->writeValue(d, n, true);
  writeStarted = 0;
  if (!ok) cableLog("write failed, error " + std::to_string(client->getLastError()));
  vTaskDelay(pdMS_TO_TICKS(100));  // as the maker's app does
  return ok;
}

void boardWatch() {
  // The chessboard has 5 s to answer; cutting the connection ends a write that hangs.
  uint32_t w = writeStarted;
  if (w && (int32_t)(millis() - w) > 5000 && client && client->isConnected()) {  // signed: w can be 1 ms ahead
    writeStarted = 0;
    client->disconnect();
  }
}

std::string boardAskLive() { return boardSend(LIVE, 3); }
std::string boardReadPieces(BoardState &b) {
  uint32_t asked = millis();
  std::string error = boardSend(PIECES, 3);
  if (!error.empty()) return error;
  while (millis() - asked < 2000) {
    b = boardState();
    if ((int32_t)(b.piecesAt - asked) > 0) return "";
    vTaskDelay(pdMS_TO_TICKS(50));
  }
  return "the pieces did not report";
}
std::string boardAskBattery() { return boardSend(BATTERY, 3); }

std::string boardDrive(const char *sq) {
  uint8_t d[35] = {0x42, 0x21};
  for (int i = 0; i < 64; i++) {
    char x = sq[i / 8 * 8 + 7 - i % 8];
    const char *at = x == '.' ? nullptr : strchr(CODES, x);
    uint8_t code = at ? at - CODES : 0;
    d[2 + i / 2] |= i % 2 ? code << 4 : code;
  }
  return boardSend(d, sizeof d);  // the last byte stays 0: carry on when somebody touches a piece
}

std::string boardStop() {
  uint8_t d[35] = {0x42, 0x21};
  return boardSend(d, sizeof d);
}

std::string boardSleep() { return boardSend(SLEEP, 3); }

std::string boardLights(const uint8_t *colours) {
  uint8_t d[34] = {0x43, 0x20};
  for (int i = 0; i < 64; i++) {
    uint8_t c = colours[i / 8 * 8 + 7 - i % 8] & 15;
    d[2 + i / 2] |= i % 2 ? c << 4 : c;
  }
  return boardSend(d, sizeof d);
}

// ---------- Finding and keeping the connection ----------

static volatile bool found = false;
static NimBLEAddress foundAddress;

class Finder : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice *d) override {
    xSemaphoreTake(lock_, portMAX_DELAY);
    state.heard++;
    xSemaphoreGive(lock_);
    if (found || d->getName() != BOARD_NAME) return;
    foundAddress = d->getAddress();
    found = true;
    NimBLEDevice::getScan()->stop();
  }
};

class ConnectionEvents : public NimBLEClientCallbacks {
  void onDisconnect(NimBLEClient *, int reason) override { cableLog("Bluetooth ended, reason " + std::to_string(reason)); }
};

static NimBLEUUID id(const char *part) {
  return NimBLEUUID(std::string("1b7e82") + part + "-2877-41c3-b46e-cf057c562023");
}

static bool open() {
  setStatus("Connecting to the chessboard");
  if (!client->connect(foundAddress)) return false;
  auto *positions = client->getService(id("61"));
  auto *talk = client->getService(id("71"));
  auto *position = positions ? positions->getCharacteristic(id("62")) : nullptr;
  auto *reply = talk ? talk->getCharacteristic(id("73")) : nullptr;
  writer = talk ? talk->getCharacteristic(id("72")) : nullptr;
  if (!position || !reply || !writer) return false;
  if (!position->subscribe(position->canNotify(), onPosition) || !reply->subscribe(reply->canNotify(), onReply)) return false;
  return write(LIVE, 3) && write(BATTERY, 3);
}

static void refuseCommands() {
  Command c;
  while (xQueueReceive(commands, &c, 0) == pdTRUE) finish(c, "the chessboard is not connected");
}

static void boardTask(void *) {
  static Finder finder;
  static ConnectionEvents events;
  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->setScanCallbacks(&finder);
  scan->setActiveScan(true);
  scan->setMaxResults(0);  // only the callback; otherwise a long search fills the memory
  scan->setInterval(100);  // ms; half the time stays free for Wi-Fi
  scan->setWindow(50);
  client = NimBLEDevice::createClient();
  client->setClientCallbacks(&events, false);
  client->setConnectTimeout(10000);
  client->setConnectionParams(24, 40, 0, 600);  // 30 to 50 ms; lost only after 6 s of silence
  for (;;) {
    setStatus("Looking for the chessboard");
    found = false;
    while (!found) {
      if (!scan->isScanning()) {
        xSemaphoreTake(lock_, portMAX_DELAY);
        state.heard = 0;
        xSemaphoreGive(lock_);
        scan->start(30000);  // a new search every 30 s, because each device is reported only once per search
      }
      refuseCommands();
      vTaskDelay(pdMS_TO_TICKS(100));
    }
    bool was = open();
    if (was) setStatus("Connected", true);
    uint32_t battery = millis();
    while (was && client->isConnected()) {
      if (millis() - battery > 120000) {
        write(BATTERY, 3);
        battery = millis();
      }
      Command c;
      if (xQueueReceive(commands, &c, pdMS_TO_TICKS(200)) != pdTRUE) continue;
      if (millis() - c.since > 5000) finish(c, "the chessboard was busy for too long");  // nothing old may drive now
      else finish(c, write(c.data, c.len) ? "" : "no answer from the chessboard");
    }
    setStatus(was ? "Connection to the chessboard lost" : "The chessboard did not answer");
    writer = nullptr;
    if (client->isConnected()) client->disconnect();
    refuseCommands();
    vTaskDelay(pdMS_TO_TICKS(1500));
  }
}

void boardBegin() {
  lock_ = xSemaphoreCreateMutex();
  commands = xQueueCreate(8, sizeof(Command));
  state.status = "Starting";
  NimBLEDevice::init("");
  NimBLEDevice::setMTU(512);
  NimBLEDevice::setPower(9);
  xTaskCreate(boardTask, "board", 6144, nullptr, 2, nullptr);
}
