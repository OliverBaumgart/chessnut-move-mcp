// SPDX-License-Identifier: GPL-3.0-or-later
#include "mcp.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <esp_http_server.h>

#include <atomic>

#include "board.h"
#include "cable.h"
#include "game.h"
#include "wifisetup.h"

static const char *VERSION = "1.2.0";
static const char *NEW_VERSION = "2026-07-28";
static const char *OLD_VERSIONS[] = {"2025-11-25", "2025-06-18", "2025-03-26"};
static const size_t MAX_BODY = 8192;
static const int WORKERS = 3, MAX_WAITING = 2;  // so that one call always gets through while others wait for a move

static const char INSTRUCTIONS[] =
    "This is a real chessboard (Chessnut Move) whose pieces drive themselves. You play chess on it against the human "
    "who sits there. Choose every move yourself.\n"
    "1. Ask the human for a colour and call new_game. It gives you a game_id.\n"
    "2. When it is the human's turn, call wait_for_move. It returns when the human has moved, or after at most 50 "
    "seconds with 'no move yet'; then call it again. Keep calling, or tell the human you will look again when asked.\n"
    "3. When it is your turn, pick one of the legal moves listed and call play_move. Your piece drives by itself. Tell "
    "the human your move in words.\n"
    "4. If a result mentions a problem with the pieces, tell the human exactly what to put right.\n"
    "5. Until you have answered, the human may still change the move. If play_move says so or the last move is not the "
    "one you know, look at the new position and choose again.\n"
    "6. The human reads the square names printed on the chessboard. When White sits at the printed rank 8, they differ "
    "from the game's: e4 is printed as d5. The results then show both. Play with the game's names, but always tell the "
    "human the printed ones, also in hints, and turn round the squares the human names.\n"
    "Real pieces move on a real table: use set_position and arrange_pieces only when the human expects it, and "
    "stop_pieces at once if something goes wrong. Threefold repetition and 50 moves without progress end the game as a draw.";

static const char TOOLS[] = R"JSON([
{"name":"get_state","title":"See the board and the game","description":"Where the pieces stand, whose turn it is, the moves so far, all legal moves, and whether the chessboard is connected. Use it first, and whenever you are unsure.","inputSchema":{"type":"object","properties":{"piece_batteries":{"type":"boolean","description":"Also list the battery of every piece."}},"additionalProperties":false},"annotations":{"readOnlyHint":true}},
{"name":"new_game","title":"Start a game","description":"Starts a game against the human. The pieces must stand in the starting position. Returns the game_id.","inputSchema":{"type":"object","properties":{"human_color":{"type":"string","enum":["white","black"],"description":"The colour the human plays. White begins."},"arrange_pieces":{"type":"boolean","description":"Let the pieces drive to the starting position by themselves. All 32 must be on the board."}},"required":["human_color"],"additionalProperties":false},"annotations":{"readOnlyHint":false,"destructiveHint":false}},
{"name":"play_move","title":"Play your move","description":"Plays your move; the piece drives there by itself. Only on your turn, only legal moves.","inputSchema":{"type":"object","properties":{"game_id":{"type":"integer"},"move":{"type":"string","description":"For example Nf6, exd5, O-O, e8=Q or g8f6."}},"required":["game_id","move"],"additionalProperties":false},"annotations":{"readOnlyHint":false,"destructiveHint":false}},
{"name":"wait_for_move","title":"Wait for the human's move","description":"Returns as soon as the human has moved, the game has ended, or the pieces need attention; otherwise 'no move yet' when the time is up. Call it again then.","inputSchema":{"type":"object","properties":{"seconds":{"type":"integer","minimum":0,"maximum":50,"description":"How long to wait, 45 if left out."}},"additionalProperties":false},"annotations":{"readOnlyHint":true}},
{"name":"take_back","title":"Take moves back","description":"Takes back half-moves and drives the pieces back. Two half-moves undo your last move and the human's. The human has to put captured pieces back on the board.","inputSchema":{"type":"object","properties":{"game_id":{"type":"integer"},"half_moves":{"type":"integer","minimum":1,"description":"2 if left out."}},"required":["game_id"],"additionalProperties":false},"annotations":{"readOnlyHint":false,"destructiveHint":true}},
{"name":"pause_game","title":"Pause the game","description":"The pieces may be moved or put away. The game is kept, also without power.","inputSchema":{"type":"object","properties":{"game_id":{"type":"integer"}},"required":["game_id"],"additionalProperties":false},"annotations":{"readOnlyHint":false,"destructiveHint":false}},
{"name":"resume_game","title":"Carry on with a paused game","description":"Carries on when the pieces stand as they did.","inputSchema":{"type":"object","properties":{"game_id":{"type":"integer"},"arrange_pieces":{"type":"boolean","description":"Let the pieces drive there by themselves. All of them must be on the board."}},"required":["game_id"],"additionalProperties":false},"annotations":{"readOnlyHint":false,"destructiveHint":false}},
{"name":"end_game","title":"End the game","description":"Ends the game before checkmate. Only when the human wants it, or when you resign.","inputSchema":{"type":"object","properties":{"game_id":{"type":"integer"},"how":{"type":"string","enum":["human_resigns","agent_resigns","draw_agreed","stopped"]}},"required":["game_id","how"],"additionalProperties":false},"annotations":{"readOnlyHint":false,"destructiveHint":true}},
{"name":"set_position","title":"Drive the pieces to a position","description":"For puzzles and for tidying up, while no game is running. Every piece the position needs must be on the board; the others drive off it.","inputSchema":{"type":"object","properties":{"fen":{"type":"string","description":"The position in FEN; the part with the pieces is enough."},"white_at_rank_8":{"type":"boolean","description":"True when White sits where the chessboard has its rank 8."}},"required":["fen"],"additionalProperties":false},"annotations":{"readOnlyHint":false,"destructiveHint":true}},
{"name":"set_lights","title":"Light up squares","description":"Lights up squares in one colour, for example to show a hint. Replaces all lights set before; an empty list switches them off.","inputSchema":{"type":"object","properties":{"squares":{"type":"array","items":{"type":"string"},"description":"The game's names, not the printed ones, for example [\"e2\",\"e4\"]."},"color":{"type":"string","enum":["red","green","blue","yellow","orange"]}},"required":["squares"],"additionalProperties":false},"annotations":{"readOnlyHint":false,"destructiveHint":false}},
{"name":"stop_pieces","title":"Stop the pieces","description":"Stops all driving pieces at once.","inputSchema":{"type":"object","properties":{},"additionalProperties":false},"annotations":{"readOnlyHint":false,"destructiveHint":false}},
{"name":"sleep_pieces","title":"Put the pieces to sleep","description":"Switches all pieces off to save their batteries, before the chessboard is put away. Afterwards they neither drive nor show up, and only the powered charging pad wakes them: the human has to put every piece on it. Ask the human first, and say so. Not during a game.","inputSchema":{"type":"object","properties":{"human_agreed":{"type":"boolean","description":"True only when the human knows about the charging pad and has agreed."}},"required":["human_agreed"],"additionalProperties":false},"annotations":{"readOnlyHint":false,"destructiveHint":true}}
])JSON";

// ---------- The state as text and as data ----------

static std::string moveList(const GameState &g) {
  std::string s;
  for (size_t i = 0; i < g.sans.size(); i++) {
    if (i) s += ' ';
    if (i % 2 == 0) s += std::to_string(i / 2 + 1) + ". ";
    s += g.sans[i];
  }
  return s;
}

// Seen from White's side, as in every chess diagram. 'flip' adds the names printed on the chessboard.
static std::string picture(const char *sq, bool flip) {
  std::string s;
  for (int i = 0; i < 64; i++) {
    if (i % 8 == 0) s += std::string(1, '8' - i / 8);
    s += ' ';
    s += sq[i];
    if (i % 8 == 7) s += (flip ? "   " + std::string(1, '1' + i / 8) : "") + "\n";
  }
  return s + "  a b c d e f g h\n" + (flip ? "  h g f e d c b a   <- below and on the right: the names printed on the chessboard\n" : "");
}

static const char *phaseName(Phase p) {
  switch (p) {
    case Phase::Playing: return "playing";
    case Phase::Paused: return "paused";
    case Phase::Over: return "over";
    default: return "no game";
  }
}

// Adds the state to the text an agent reads, and to the data a program reads.
static void describe(std::string &t, JsonObject d) {
  GameState g = gameState();
  BoardState b = boardState();
  d["phase"] = phaseName(g.phase);
  if (g.phase != Phase::Idle) {
    bool yours = g.phase == Phase::Playing && !g.humanTurn();
    d["game_id"] = g.id;
    d["human_color"] = g.humanWhite ? "white" : "black";
    d["fen"] = chess::fen(g.now);
    d["moves"] = moveList(g);
    d["half_moves"] = g.moves.size();
    if (!g.sans.empty()) d["last_move"] = g.sans.back();
    t += "Game " + std::to_string(g.id) + ": " + phaseName(g.phase) + ". The human plays " +
         (g.humanWhite ? "White" : "Black") + ", you play " + (g.humanWhite ? "Black" : "White") + ".\n";
    if (g.phase == Phase::Over) {
      d["result"] = g.result;
      d["reason"] = g.reason;
      t += "Result: " + g.result + ", " + g.reason + ".\n";
    } else if (g.phase == Phase::Playing) {
      d["turn"] = yours ? "agent" : "human";
      t += yours ? "It is YOUR turn" : "It is the human's turn";
      t += chess::inCheck(g.now) ? ", in check.\n" : ".\n";
    }
    if (!g.sans.empty()) {
      bool white = g.sans.size() % 2;
      t += std::string("Last move: ") + g.sans.back() + " by " + (white == g.humanWhite ? "the human" : "you");
      if (g.flip) {
        std::string from = printedName(g.moves.back().from, true), to = printedName(g.moves.back().to, true);
        d["last_move_printed"] = from + to;
        t += ", printed on the chessboard as " + from + " to " + to;
      }
      t += ".\n";
      t += "Moves: " + moveList(g) + "\n";
    }
    d["white_at_rank_8"] = g.flip;
    if (g.flip) t += "White sits at the printed rank 8. Tell the human the PRINTED squares, not the game's.\n";
    t += "FEN: " + chess::fen(g.now) + "\n" + picture(g.now.sq, g.flip);
    if (yours) {
      JsonArray list = d["legal_moves"].to<JsonArray>();
      t += "Your legal moves:";
      for (auto &m : chess::legal(g.now)) {
        std::string s = chess::san(g.now, m);
        list.add(s);
        t += ' ' + s;
      }
      t += '\n';
    }
  } else {
    t += "No game is running.\n";
  }
  d["connected"] = b.connected;
  d["moving"] = g.driving;
  t += "Chessboard: " + b.status;
  if (b.battery >= 0) {
    d["battery"] = b.battery;
    t += ", battery " + std::to_string(b.battery) + " %" + (b.charging ? " (charging)" : "");
  }
  t += g.driving ? ". The pieces are moving.\n" : ".\n";
  if (!g.problem.empty()) {
    d["problem"] = g.problem;
    t += "PROBLEM: " + g.problem + " Tell the human.\n";
  }
  if (b.known) {
    char sq[64];
    for (int i = 0; i < 64; i++) sq[i] = b.sq[g.flip ? 63 - i : i];
    chess::Position p{};
    memcpy(p.sq, sq, 64);
    d["pieces_on_board"] = chess::boardFen(p);
    if (g.phase != Phase::Playing || memcmp(sq, g.now.sq, 64)) t += "The pieces really stand like this now:\n" + picture(sq, g.flip);
  }
}

static void describePieces(std::string &t, JsonObject d) {
  BoardState b;
  std::string error = boardReadPieces(b);
  if (!error.empty()) {
    t += "The batteries of the pieces are not available: " + error + ".\n";
    return;
  }
  JsonArray list = d["pieces"].to<JsonArray>();
  t += "Batteries of the pieces:";
  for (int i = 0; i < b.pieceCount; i++) {
    const Piece &p = b.pieces[i];
    JsonObject o = list.add<JsonObject>();
    o["piece"] = std::string(1, p.kind);
    o["asleep"] = p.battery > 100;
    o["battery"] = p.battery;
    o["on_board"] = p.x || p.y;
    o["x"] = p.x;  // the chessboard's own measure, finer than squares
    o["y"] = p.y;
    t += std::string(" ") + p.kind + (p.battery > 100 ? ":asleep" : ":" + std::to_string(p.battery) + "%") +
         (p.x || p.y ? "" : " (not on the board, or off)");
  }
  t += '\n';
}

// ---------- Calling a tool ----------

// Returns false for a failure; 't' is what the agent reads.
static bool callTool(const std::string &name, JsonObjectConst a, std::string &t, JsonObject d) {
  std::string error, done;
  uint16_t id = a["game_id"] | 0;
  if (name == "get_state") {
    describe(t, d);
    if (a["piece_batteries"] | false) describePieces(t, d);
    return true;
  }
  if (name == "wait_for_move") {
    static std::atomic<int> waiting{0};
    int seconds = a["seconds"] | 45;
    bool free = ++waiting <= MAX_WAITING;
    bool news = gameWait(free ? constrain(seconds, 0, 50) * 1000 : 0);
    waiting--;
    d["moved"] = news;
    if (!news) t = free ? "No move yet. Call wait_for_move again.\n" : "No move yet, and others are waiting too. Try again in a moment.\n";
    describe(t, d);
    return true;
  }
  if (name == "new_game") {
    std::string c = a["human_color"] | "";
    if (c != "white" && c != "black") error = "human_color must be white or black";
    else error = gameNew(c == "white", a["arrange_pieces"] | false);
    if (error.empty()) done = "The game has started.";
  } else if (name == "play_move") {
    error = gamePlay(id, a["move"] | "", done);
  } else if (name == "take_back") {
    error = gameTakeBack(id, a["half_moves"] | 2, done);
  } else if (name == "pause_game") {
    error = gamePause(id);
    done = "The game is paused.";
  } else if (name == "resume_game") {
    error = gameResume(id, a["arrange_pieces"] | false, done);
  } else if (name == "end_game") {
    error = gameEnd(id, a["how"] | "");
    done = "The game has ended.";
  } else if (name == "set_position") {
    error = gameSetPosition(a["fen"] | "", a["white_at_rank_8"] | false, done);
  } else if (name == "stop_pieces") {
    error = gameStop();
    done = "All pieces were told to stop.";
  } else if (name == "sleep_pieces") {
    if (a["human_agreed"] | false) error = gameSleep();
    else error = "ask the human first: afterwards only the powered charging pad wakes the pieces";
    done = "The pieces were told to sleep. They are off in about 10 seconds. Tell the human that they need the powered charging pad before the next game.";
  } else if (name == "set_lights") {
    static const char *NAMES[] = {"", "red", "green", "blue", "", "", "yellow", "orange"};
    std::string c = a["color"] | "green";
    uint8_t colours[64] = {}, colour = 0;
    for (int i = 1; i < 8; i++)
      if (c == NAMES[i]) colour = i;
    bool flip = gameState().flip;
    if (!colour) error = "color must be red, green, blue, yellow or orange";
    for (JsonVariantConst v : a["squares"].as<JsonArrayConst>()) {
      int s = chess::squareOf(v | "");
      if (s < 0) error = std::string("'") + (v | "") + "' is not a square";
      else colours[flip ? 63 - s : s] = colour;
    }
    if (error.empty()) error = boardLights(colours);
    if (!error.empty()) t = "That did not work: " + error + ".";
    else t = "Done.";
    return error.empty();
  }
  if (!error.empty()) t = "That did not work: " + error + ".\n\n";
  else t = done + "\n\n";
  describe(t, d);
  return error.empty();
}

static bool isTool(const std::string &name) {
  if (name.empty() || name.find_first_not_of("abcdefghijklmnopqrstuvwxyz_") != std::string::npos) return false;
  return strstr(TOOLS, ("{\"name\":\"" + name + "\",").c_str());
}

// ---------- JSON-RPC ----------

struct Request {
  std::string body;
  httpd_req_t *http = nullptr;  // null: from the cable
  // Headers, for the new revision
  std::string version, method, name;
};

struct Answer {
  int status = 200;  // 202: no body
  std::string body;
};

static std::string asText(JsonVariantConst v) {
  std::string s;
  s.reserve(measureJson(v) + 1);  // growing step by step would need twice the memory
  serializeJson(v, s);
  return s;
}

static Answer fail(int status, JsonVariantConst id, int code, const std::string &message, JsonVariantConst data = JsonVariantConst()) {
  JsonDocument d;
  d["jsonrpc"] = "2.0";
  if (id.isNull()) d["id"] = nullptr;
  else d["id"] = id;
  d["error"]["code"] = code;
  d["error"]["message"] = message;
  if (!data.isNull()) d["error"]["data"] = data;
  return {status, asText(d)};
}

static Answer answer(const Request &r) {
  JsonDocument q;
  if (deserializeJson(q, r.body)) return fail(400, JsonVariantConst(), -32700, "not valid JSON");
  JsonVariantConst id = q["id"];
  if (!q.is<JsonObject>() || strcmp(q["jsonrpc"] | "", "2.0")) return fail(400, JsonVariantConst(), -32600, "one JSON-RPC 2.0 request, please");
  std::string method = q["method"] | "";
  if (method.empty() && (!q["result"].isNull() || !q["error"].isNull())) return {202, ""};
  if (method.empty()) return fail(400, id, -32600, "no method");
  if (id.isNull()) return {202, ""};  // a notification

  JsonObjectConst params = q["params"];
  const char *VERSION_KEY = "io.modelcontextprotocol/protocolVersion";
  JsonObjectConst meta = params["_meta"];
  bool modern = !meta[VERSION_KEY].isNull() || method == "server/discover" || r.version == NEW_VERSION;
  if (modern) {
    std::string version = meta[VERSION_KEY] | "";
    if (version.empty()) return fail(400, id, -32602, std::string("_meta lacks ") + VERSION_KEY);
    if (r.http) {
      if (r.version != version) return fail(400, id, -32020, "header MCP-Protocol-Version does not match _meta");
      if (r.method != method) return fail(400, id, -32020, "header Mcp-Method does not match the method");
      if (method == "tools/call" && r.name != (params["name"] | "")) return fail(400, id, -32020, "header Mcp-Name does not match the tool");
    }
    if (version != NEW_VERSION) {
      JsonDocument data;
      data["supported"].add(NEW_VERSION);
      for (const char *v : OLD_VERSIONS) data["supported"].add(v);
      data["requested"] = version;
      return fail(400, id, -32022, "this protocol version is not supported", data);
    }
    if (!meta["io.modelcontextprotocol/clientCapabilities"].is<JsonObjectConst>())
      return fail(400, id, -32602, "_meta lacks io.modelcontextprotocol/clientCapabilities");
  }

  JsonDocument d;
  d["jsonrpc"] = "2.0";
  d["id"] = id;
  JsonObject result = d["result"].to<JsonObject>();
  if (modern) result["resultType"] = "complete";

  if (method == "server/discover") {
    result["supportedVersions"].add(NEW_VERSION);
    for (const char *v : OLD_VERSIONS) result["supportedVersions"].add(v);
    result["capabilities"]["tools"].to<JsonObject>();
    JsonObject info = result["_meta"]["io.modelcontextprotocol/serverInfo"].to<JsonObject>();
    info["name"] = "chessboard";
    info["version"] = VERSION;
    result["instructions"] = INSTRUCTIONS;
    result["ttlMs"] = 3600000;
    result["cacheScope"] = "public";
  } else if (method == "initialize" && !modern) {
    std::string wish = params["protocolVersion"] | "", version = OLD_VERSIONS[0];
    for (const char *v : OLD_VERSIONS)
      if (wish == v) version = v;
    result["protocolVersion"] = version;
    result["capabilities"]["tools"].to<JsonObject>();
    result["serverInfo"]["name"] = "chessboard";
    result["serverInfo"]["version"] = VERSION;
    result["instructions"] = INSTRUCTIONS;
  } else if (method == "ping" && !modern) {
  } else if (method == "tools/list") {
    result["tools"] = serialized(TOOLS);
    if (modern) {
      result["ttlMs"] = 3600000;
      result["cacheScope"] = "public";
    }
  } else if (method == "tools/call") {
    std::string name = params["name"] | "";
    if (!isTool(name)) return fail(modern ? 400 : 200, id, -32602, "there is no tool called '" + name + "'");
    std::string text;
    JsonObject data = result["structuredContent"].to<JsonObject>();
    bool ok = callTool(name, params["arguments"], text, data);
    JsonObject content = result["content"].add<JsonObject>();
    content["type"] = "text";
    content["text"] = text;
    result["isError"] = !ok;
  } else {
    return fail(modern ? 404 : 200, id, -32601, "there is no method called '" + method + "'");
  }
  return {200, asText(d)};
}

// ---------- Workers, so that waiting for a move does not block others ----------

static QueueHandle_t requests;  // Request*
static TaskHandle_t workers[WORKERS];

static void reply(httpd_req_t *h, const Answer &a) {
  const char *status = a.status == 200 ? "200 OK" : a.status == 202 ? "202 Accepted" : a.status == 404 ? "404 Not Found"
                       : a.status == 503 ? "503 Service Unavailable" : "400 Bad Request";
  httpd_resp_set_status(h, status);
  httpd_resp_set_type(h, "application/json");
  httpd_resp_set_hdr(h, "Cache-Control", "no-store");
  httpd_resp_send(h, a.body.data(), a.body.size());
}

static void worker(void *) {
  for (;;) {
    Request *r;
    if (xQueueReceive(requests, &r, portMAX_DELAY) != pdTRUE) continue;
    Answer a = answer(*r);
    if (r->http) {
      reply(r->http, a);
      httpd_req_async_handler_complete(r->http);
    } else {
      cableSend("{\"t\":\"mcp\",\"status\":" + std::to_string(a.status) + ",\"body\":" + (a.body.empty() ? "null" : a.body) + "}");
    }
    delete r;
  }
}

void mcpBegin() {
  requests = xQueueCreate(6, sizeof(Request *));
  for (int i = 0; i < WORKERS; i++) xTaskCreate(worker, "mcp", 8192, nullptr, 2, &workers[i]);
}

size_t mcpStackLeft() {
  size_t least = SIZE_MAX;
  for (TaskHandle_t t : workers) least = std::min(least, (size_t)uxTaskGetStackHighWaterMark(t));
  return least;
}

void mcpFromCable(const std::string &body) {
  auto *r = new Request();
  r->body = body;
  if (xQueueSend(requests, &r, 0) != pdTRUE) {
    delete r;
    cableLog("too many requests");
  }
}

// ---------- The web server ----------

static httpd_handle_t web = nullptr;

static std::string header(httpd_req_t *h, const char *name) {
  size_t n = httpd_req_get_hdr_value_len(h, name);
  if (!n || n > 200) return "";
  std::string s(n + 1, 0);
  httpd_req_get_hdr_value_str(h, name, &s[0], n + 1);
  s.resize(n);
  return s;
}

esp_err_t refuse(httpd_req_t *h, const char *status, const char *why) {
  httpd_resp_set_status(h, status);
  httpd_resp_set_type(h, "text/plain");
  httpd_resp_sendstr(h, why);
  // A long body still on its way: hang up. Otherwise the web server reads the rest, so that the answer arrives.
  return h->content_len > MAX_BODY ? ESP_FAIL : ESP_OK;
}

static esp_err_t onPost(httpd_req_t *h) {
  if (wifiIsSetup(h)) return refuse(h, "403 Forbidden", "Give the chessboard a Wi-Fi first, at http://4.3.2.1/");
  // Browsers always send Origin with a POST. There is no key, so no web page may reach the pieces.
  if (httpd_req_get_hdr_value_len(h, "Origin")) return refuse(h, "403 Forbidden", "Not for web pages.");
  if (header(h, "Content-Type").rfind("application/json", 0) != 0) return refuse(h, "415 Unsupported Media Type", "Send application/json.");
  if (h->content_len == 0 || h->content_len > MAX_BODY) return refuse(h, "413 Payload Too Large", "The request is empty or too long.");
  auto *r = new Request();
  r->body.resize(h->content_len);
  for (size_t at = 0; at < r->body.size();) {
    int n = httpd_req_recv(h, &r->body[at], r->body.size() - at);
    if (n <= 0) {
      delete r;
      return ESP_FAIL;
    }
    at += n;
  }
  r->version = header(h, "MCP-Protocol-Version");
  r->method = header(h, "Mcp-Method");
  r->name = header(h, "Mcp-Name");
  if (httpd_req_async_handler_begin(h, &r->http) != ESP_OK) {
    delete r;
    return refuse(h, "503 Service Unavailable", "Busy, try again.");
  }
  if (xQueueSend(requests, &r, 0) != pdTRUE) {
    reply(r->http, {503, "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32000,\"message\":\"busy, try again\"}}"});
    httpd_req_async_handler_complete(r->http);
    delete r;
  }
  return ESP_OK;
}

static esp_err_t onOther(httpd_req_t *h) {
  httpd_resp_set_hdr(h, "Allow", "POST");
  return refuse(h, "405 Method Not Allowed", "Use POST.");
}

static esp_err_t onRoot(httpd_req_t *h) {
  if (wifiIsSetup(h)) return wifiPage(h);
  httpd_resp_set_type(h, "text/plain");
  return httpd_resp_sendstr(h,
      "This is a chessboard whose pieces drive themselves, as an MCP server.\n"
      "Agents: add http://chessboard.local/mcp as an MCP server (transport: HTTP, no key), then read its instructions.\n");
}

void mcpStart() {
  if (web) return;
  httpd_config_t c = HTTPD_DEFAULT_CONFIG();
  c.stack_size = 6144;
  c.max_open_sockets = 7;
  c.lru_purge_enable = true;  // old idle connections make room for new ones
  if (httpd_start(&web, &c) != ESP_OK) {
    web = nullptr;
    return cableLog("the web server did not start");
  }
  httpd_uri_t post = {.uri = "/mcp", .method = HTTP_POST, .handler = onPost, .user_ctx = nullptr};
  httpd_uri_t get = {.uri = "/mcp", .method = HTTP_GET, .handler = onOther, .user_ctx = nullptr};
  httpd_uri_t del = {.uri = "/mcp", .method = HTTP_DELETE, .handler = onOther, .user_ctx = nullptr};
  httpd_uri_t root = {.uri = "/", .method = HTTP_GET, .handler = onRoot, .user_ctx = nullptr};
  for (auto *u : {&post, &get, &del, &root}) httpd_register_uri_handler(web, u);
  wifiAddPages(web);
}
