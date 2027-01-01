// SPDX-License-Identifier: GPL-3.0-or-later
#include "wifisetup.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <lwip/sockets.h>

#include <algorithm>
#include <vector>

#include "cable.h"
#include "mcp.h"

static const char *HOST_NAME = "chessboard";
static const char *SETUP_NAME = "Chessboard Setup", *SETUP_PASSWORD = "chessboard";
static const IPAddress SETUP_IP(4, 3, 2, 1);  // a public-looking address: some phones open the page only for those
static const uint8_t BUTTON = 0;              // BOOT
static const uint32_t TRY_LIMIT = 20000, RETRY = 20000, GONE = 120000, CLOSE_AFTER = 60000, HOLD = 5000, BUTTON_OPEN = 600000;
static const int TRIES = 3;
static const size_t MAX_FOUND = 20;

struct Found {
  std::string name;
  int signal;
  bool open;
};
enum class Join : uint8_t { Idle, Wanted, Trying, Joined, Failed };

// Used by the web server's task too: only with the lock
static SemaphoreHandle_t lock_;
static std::vector<Found> found;
static Join join = Join::Idle;
static std::string wantName, wantPassword, problem, address, known;
static bool wantScan = false, online = false, setupOpen = false;

// Only used by loop()
static Preferences store;
static DNSServer dns;
static std::string tryName, tryPassword;
static bool trying = false, scanning = false, changed = false;
static int tries = 0;
static uint8_t lastReason = 0;
static uint32_t tryStart = 0, tryAgain = 0, lastTry = 0, offlineSince = 0, closeAt = 0;

// Set by the Wi-Fi's own task
static volatile uint8_t reason = 0;
static volatile bool gotAddress = false;

struct Lock {
  Lock() { xSemaphoreTake(lock_, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(lock_); }
};

static bool reached(uint32_t t, uint32_t when) { return (int32_t)(t - when) >= 0; }

static std::string inWords(uint8_t r) {
  switch (r) {
    case 0: case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
      return "This network was not found. It must be a 2.4 GHz network and close enough.";
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT: case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE: case WIFI_REASON_AUTH_FAIL:
      return "The network refused the password. Check capital and small letters.";
  }
  return "The network was found, but joining it failed (reason " + std::to_string(r) +
         "). The signal may be too weak, or the password wrong.";
}

static void begin(const std::string &name, const std::string &password) {
  lastTry = millis();
  reason = 0;
  gotAddress = false;
  WiFi.begin(name.c_str(), password.empty() ? nullptr : password.c_str());
}

static void beginKnown() {
  if (!store.getString("ssid", "").isEmpty()) begin(store.getString("ssid").c_str(), store.getString("pass", "").c_str());
}

// ---------- The setup network ----------

static void openSetup(const char *why) {
  {
    Lock l;
    if (setupOpen) return;
    setupOpen = wantScan = true;
  }
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAPConfig(SETUP_IP, SETUP_IP, IPAddress(255, 255, 255, 0), (uint32_t)0, SETUP_IP);
  WiFi.softAP(SETUP_NAME, SETUP_PASSWORD, 1, 0, 4, false, WIFI_AUTH_WPA2_WPA3_PSK);
  dns.start(53, "*", SETUP_IP);  // every name leads here, so that phones notice the page and open it
  mcpStart();
  changed = true;
  cableLog(std::string("setup network open: ") + why);
}

static void closeSetup() {
  {
    Lock l;
    setupOpen = false;
    found.clear();
    found.shrink_to_fit();
    join = Join::Idle;
  }
  closeAt = 0;
  dns.stop();
  WiFi.softAPdisconnect(true);
  changed = true;
  cableLog("setup network closed");
}

static void watchButton(uint32_t t) {
  static uint32_t since = 0;
  static bool done = false;
  if (digitalRead(BUTTON)) {
    since = 0;
    done = false;
  } else if (!since) {
    since = t ? t : 1;
  } else if (!done && t - since > HOLD) {
    done = true;
    openSetup("button");
    closeAt = t + BUTTON_OPEN;
  }
}

static void keepScan(int n) {
  std::vector<Found> list;
  for (int i = 0; i < n; i++) {
    std::string name = WiFi.SSID(i).c_str();
    if (name.empty() || name == SETUP_NAME) continue;
    auto same = std::find_if(list.begin(), list.end(), [&](const Found &f) { return f.name == name; });
    if (same == list.end()) list.push_back({name, WiFi.RSSI(i), WiFi.encryptionType(i) == WIFI_AUTH_OPEN});
    else same->signal = std::max<int>(same->signal, WiFi.RSSI(i));
  }
  WiFi.scanDelete();
  std::sort(list.begin(), list.end(), [](const Found &a, const Found &b) { return a.signal > b.signal; });
  if (list.size() > MAX_FOUND) list.resize(MAX_FOUND);
  Lock l;
  found.swap(list);
}

// ---------- Joining ----------

static void watchJoin(uint32_t t) {
  if (gotAddress) {
    trying = false;
    store.putString("ssid", tryName.c_str());
    store.putString("pass", tryPassword.c_str());
    if (closeAt || wifiInfo().setup) closeAt = t + CLOSE_AFTER;  // the page still has to say that it worked
    Lock l;
    known = tryName;
    join = Join::Joined;
    address = WiFi.localIP().toString().c_str();
    problem.clear();
  } else {
    if (tryAgain) {
      if (!reached(t, tryAgain)) return;
      tryAgain = 0;
      return begin(tryName, tryPassword);
    }
    uint8_t r = reason;
    if (r) {
      lastReason = r;
      reason = 0;
      if (++tries < TRIES && t - tryStart < TRY_LIMIT) {
        tryAgain = (t + 500) | 1;
        return;
      }
    } else if (t - tryStart < TRY_LIMIT) {
      return;
    }
    trying = false;
    WiFi.disconnect();
    {
      Lock l;
      join = Join::Failed;
      problem = inWords(lastReason);
    }
    beginKnown();
  }
  std::fill(tryPassword.begin(), tryPassword.end(), 0);
  tryPassword.clear();
  changed = true;
}

void wifiJoin(const std::string &name, const std::string &password) {
  Lock l;
  wantName = name;
  wantPassword = password;
  join = Join::Wanted;
  problem.clear();
}

void wifiForget() {
  store.remove("ssid");
  store.remove("pass");
  WiFi.disconnect();
  offlineSince = millis();
  Lock l;
  known.clear();
  join = Join::Idle;
  problem.clear();
}

WifiInfo wifiInfo() {
  WifiInfo i;
  Lock l;
  i.known = !known.empty();
  i.name = known;
  i.online = online;
  i.setup = setupOpen;
  i.problem = problem;
  if (online) {
    i.ip = WiFi.localIP().toString().c_str();
    i.signal = WiFi.RSSI();
  }
  return i;
}

void wifiBegin() {
  lock_ = xSemaphoreCreateMutex();
  store.begin("chess-link");
  pinMode(BUTTON, INPUT_PULLUP);
  known = store.getString("ssid", "").c_str();
  WiFi.persistent(false);  // only this file stores the password
  WiFi.setAutoReconnect(false);
  WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t info) {
    uint8_t r = info.wifi_sta_disconnected.reason;
    if (r != WIFI_REASON_ASSOC_LEAVE) reason = r;  // that one is our own wish
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t) { gotAddress = true; }, ARDUINO_EVENT_WIFI_STA_GOT_IP);
  WiFi.setHostname(HOST_NAME);
  WiFi.mode(WIFI_STA);
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);  // several access points can share a name: take the strongest, not the first
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  offlineSince = millis();
  beginKnown();
}

bool wifiLoop() {
  static uint32_t last = 0;
  uint32_t t = millis();
  if (t - last < 100) return false;
  last = t;
  watchButton(t);

  bool now = WiFi.status() == WL_CONNECTED;
  if (now != online) {
    {
      Lock l;
      online = now;
    }
    changed = true;
    if (now) {
      MDNS.begin(HOST_NAME);
      MDNS.addService("http", "tcp", 80);
      MDNS.addService("mcp", "tcp", 80);
      MDNS.addServiceTxt("mcp", "tcp", "path", "/mcp");
      mcpStart();
    } else {
      MDNS.end();
      offlineSince = t;
    }
  }

  bool open = wifiInfo().setup;
  if (scanning) {
    int n = WiFi.scanComplete();
    if (n != WIFI_SCAN_RUNNING) {
      keepScan(n);
      scanning = false;
    }
  } else if (trying) {
    watchJoin(t);
  } else {
    bool scan;
    {
      Lock l;
      trying = join == Join::Wanted;
      if (trying) {
        join = Join::Trying;
        tryName.swap(wantName);
        tryPassword.swap(wantPassword);
        wantName.clear();
        wantPassword.clear();
      }
      scan = !trying && wantScan;
      if (scan) wantScan = false;
    }
    if (trying) {
      tries = 0;
      lastReason = 0;
      tryStart = t;
      tryAgain = (t + 300) | 1;
      WiFi.disconnect();
      reason = 0;
      gotAddress = false;
    } else if (scan) {
      if (!online) WiFi.disconnect();  // it can't look around while it is joining
      scanning = WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING;
    } else if (!online && t - lastTry > RETRY && !(open && WiFi.softAPgetStationNum())) {
      lastTry = t;  // not while somebody uses the setup page: looking for the known network would disturb it
      WiFi.disconnect();
      beginKnown();
    }
  }

  if (!open) {
    if (!online && wifiInfo().name.empty()) openSetup("no Wi-Fi stored");
    else if (!online && t - offlineSince > GONE) openSetup("the stored Wi-Fi is gone");
  } else if (online && !closeAt) {
    closeAt = (t + CLOSE_AFTER) | 1;
  } else if (!online && closeAt && !trying && reached(t, closeAt)) {
    closeAt = 0;  // stays open until there is a Wi-Fi
  } else if (online && !trying && reached(t, closeAt)) {
    closeSetup();
  }

  bool news = changed;
  changed = false;
  return news;
}

// ---------- The setup page ----------

static const char PAGE[] = R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Chessboard Setup</title><style>
:root{color-scheme:light dark;--bg:#f4f1ea;--card:#fff;--ink:#23201b;--soft:#6d665a;--line:#ddd6c8;--go:#2f6b4f;--bad:#a3341f}
@media(prefers-color-scheme:dark){:root{--bg:#1b1916;--card:#282520;--ink:#f2ede2;--soft:#aaa293;--line:#413c34;--go:#4d9c77;--bad:#ef8a72}}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--ink);font:17px/1.45 system-ui,sans-serif}
main{max-width:440px;margin:0 auto;padding:24px 16px 40px}h1{font-size:25px;margin:0 0 4px}p{margin:0 0 16px;color:var(--soft)}
.card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:16px;margin-bottom:16px}
.row{display:flex;align-items:center;gap:12px;min-height:48px;border-bottom:1px solid var(--line);cursor:pointer}.row:last-child{border:0}
.row input{width:20px;height:20px;accent-color:var(--go);margin:0}.row b{flex:1;font-weight:500;overflow-wrap:anywhere}.row small{color:var(--soft)}
label.f{display:block;font-weight:600;margin:0 0 6px}input[type=text],input[type=password]{width:100%;height:48px;font:inherit;padding:0 12px;border:1px solid var(--line);border-radius:10px;background:var(--bg);color:var(--ink)}
.show{display:flex;align-items:center;gap:8px;min-height:44px;color:var(--soft)}button{width:100%;height:52px;border:0;border-radius:12px;font:inherit;font-weight:600;background:var(--go);color:#fff}
button:disabled{opacity:.5}button.plain{background:none;color:var(--ink);border:1px solid var(--line);height:44px;margin-top:12px;font-weight:500}
#msg{font-weight:600;color:var(--ink);overflow-wrap:anywhere}#msg.bad{color:var(--bad)}#msg.good{color:var(--go)}[hidden]{display:none!important}code{overflow-wrap:anywhere}
</style></head><body><main><h1>&#9822; Chessboard Setup</h1><p>Choose the Wi-Fi the chessboard should use.</p>
<form id="form"><div class="card"><div id="list"><p>Looking for networks&hellip;</p></div><button type="button" class="plain" id="again">Search again</button></div>
<div class="card"><div id="other" hidden><label class="f" for="name">Name of the network</label><input id="name" type="text" maxlength="32" autocapitalize="none" autocorrect="off" spellcheck="false" autocomplete="off"><br><br></div>
<label class="f" for="pass">Password</label><input id="pass" type="password" maxlength="64" autocapitalize="none" autocorrect="off" spellcheck="false" autocomplete="off">
<label class="show"><input type="checkbox" id="show"> Show the password</label><button id="go">Connect</button></div></form>
<div class="card" id="box" role="status" hidden><p id="msg"></p><p id="more"></p><button type="button" class="plain" id="back" hidden>Try again</button></div></main><script>
const $=i=>document.getElementById(i);let state="",list="",lost=0,busy=false;
function pick(){const r=document.querySelector("[name=net]:checked");$("other").hidden=!r||r.value!=="other"}
function draw(nets){const s=JSON.stringify(nets);if(s===list)return;const old=document.querySelector("[name=net]:checked"),was=old&&old.dataset.name;list=s;$("list").textContent="";
const add=(value,name,note)=>{const l=document.createElement("label"),i=document.createElement("input"),b=document.createElement("b"),m=document.createElement("small");l.className="row";i.type="radio";i.name="net";i.value=value;i.dataset.name=name;i.checked=was===name;i.onchange=pick;b.textContent=name;m.textContent=note;l.append(i,b,m);$("list").append(l)};
nets.forEach(n=>add("net",n.name,(n.signal>-60?"strong":n.signal>-75?"good":"weak")+(n.open?", open":"")));add("other","Another network","");pick()}
function say(text,more,kind){$("box").hidden=false;$("msg").textContent=text;$("msg").className=kind||"";$("more").textContent=more||""}
function show(s){if(s.networks&&s.networks.length||s.scanned)draw(s.networks);if(s.state===state&&s.state!=="joining")return;state=s.state;
if(s.state==="joining"){busy=true;$("form").hidden=true;$("back").hidden=true;say("Connecting to "+s.name+"…","This takes up to half a minute. Stay in the Chessboard Setup network.")}
else if(s.state==="joined"){busy=false;$("form").hidden=true;$("back").hidden=true;say("Done! The chessboard is in "+s.name+".","Go back to your own Wi-Fi now. Agents play at http://chessboard.local/mcp or http://"+s.ip+"/mcp (no key).","good")}
else if(s.state==="failed"){busy=false;$("form").hidden=true;$("back").hidden=false;say("That did not work.",s.problem,"bad")}}
async function look(){try{const r=await fetch("/wifi",{cache:"no-store"});if(!r.ok)throw 0;lost=0;show(await r.json())}catch(e){if(++lost>4&&busy)$("more").textContent="The connection to the chessboard is interrupted. If your phone has left the network Chessboard Setup, join it again."}setTimeout(look,1500)}
async function send(o){const r=await fetch("/wifi",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(o)});if(!r.ok)throw new Error(await r.text())}
$("show").onchange=e=>$("pass").type=e.target.checked?"text":"password";
$("again").onclick=()=>{list="";$("list").innerHTML="<p>Looking for networks&hellip;</p>";send({scan:true}).catch(()=>{})};
$("back").onclick=()=>{state="";$("box").hidden=true;$("form").hidden=false;send({again:true}).catch(()=>{})};
$("form").onsubmit=async e=>{e.preventDefault();const r=document.querySelector("[name=net]:checked");const name=!r?"":r.value==="other"?$("name").value:r.dataset.name;
if(!name)return say("Choose a network first.","","bad");$("go").disabled=true;try{await send({name,password:$("pass").value});state="";show({state:"joining",name})}catch(x){say("That did not work.",x.message||"Try again.","bad")}$("go").disabled=false};
look()</script></body></html>)HTML";

bool wifiIsSetup(httpd_req_t *h) {
  // The other side's address decides, because only devices in the setup network get answers at such an address.
  sockaddr_in6 a = {};
  socklen_t n = sizeof a;
  if (getpeername(httpd_req_to_sockfd(h), (sockaddr *)&a, &n)) return false;
  const uint8_t *ip = a.sin6_family == AF_INET6 ? (const uint8_t *)&a.sin6_addr + 12
                                                : (const uint8_t *)&((const sockaddr_in *)&a)->sin_addr;
  if (ip[0] != SETUP_IP[0] || ip[1] != SETUP_IP[1] || ip[2] != SETUP_IP[2]) return false;
  Lock l;
  return setupOpen;
}

esp_err_t wifiPage(httpd_req_t *h) {
  httpd_resp_set_type(h, "text/html");
  httpd_resp_set_hdr(h, "Cache-Control", "no-store");
  httpd_resp_set_hdr(h, "X-Frame-Options", "DENY");
  return httpd_resp_send(h, PAGE, sizeof PAGE - 1);
}

static esp_err_t onState(httpd_req_t *h) {
  if (!wifiIsSetup(h)) return refuse(h, "403 Forbidden", "Only in the network Chessboard Setup.");
  JsonDocument d;
  {
    Lock l;
    static const char *NAMES[] = {"idle", "joining", "joining", "joined", "failed"};
    d["state"] = NAMES[(int)join];
    d["name"] = join == Join::Wanted ? wantName : join == Join::Joined ? known : tryName;
    d["ip"] = address;
    d["problem"] = problem;
    JsonArray list = d["networks"].to<JsonArray>();
    for (auto &f : found) {
      JsonObject o = list.add<JsonObject>();
      o["name"] = f.name;
      o["signal"] = f.signal;
      o["open"] = f.open;
    }
  }
  std::string s;
  serializeJson(d, s);
  httpd_resp_set_type(h, "application/json");
  httpd_resp_set_hdr(h, "Cache-Control", "no-store");
  return httpd_resp_send(h, s.data(), s.size());
}

static esp_err_t onChoice(httpd_req_t *h) {
  if (!wifiIsSetup(h)) return refuse(h, "403 Forbidden", "Only in the network Chessboard Setup.");
  // Other web pages can't send this type without asking first, and that question gets no answer here.
  char type[40] = "", body[512];
  httpd_req_get_hdr_value_str(h, "Content-Type", type, sizeof type);
  if (strncmp(type, "application/json", 16)) return refuse(h, "415 Unsupported Media Type", "Send application/json.");
  if (!h->content_len || h->content_len >= sizeof body) return refuse(h, "413 Payload Too Large", "Empty or too long.");
  for (size_t at = 0; at < h->content_len;) {
    int n = httpd_req_recv(h, body + at, h->content_len - at);
    if (n <= 0) return ESP_FAIL;
    at += n;
  }
  JsonDocument d;
  bool bad = deserializeJson(d, body, h->content_len) != DeserializationError::Ok;
  memset(body, 0, sizeof body);
  if (bad) return refuse(h, "400 Bad Request", "Not valid JSON.");
  if (d["scan"] | false) {
    Lock l;
    wantScan = true;
  } else if (d["again"] | false) {
    Lock l;
    if (join == Join::Failed) join = Join::Idle;
  } else {
    std::string name = d["name"] | "", password = d["password"] | "";
    if (name.empty() || name.size() > 32) return refuse(h, "400 Bad Request", "The name needs 1 to 32 characters.");
    if (!password.empty() && (password.size() < 8 || password.size() > 64))
      return refuse(h, "400 Bad Request", "A Wi-Fi password has at least 8 characters.");
    wifiJoin(name, password);
  }
  httpd_resp_set_type(h, "application/json");
  return httpd_resp_sendstr(h, "{}");
}

// Phones ask for a page of their own to see whether there is internet. Sent here, they open the setup page.
static esp_err_t onUnknown(httpd_req_t *h, httpd_err_code_t) {
  if (!wifiIsSetup(h)) return refuse(h, "404 Not Found", "There is nothing here.");
  httpd_resp_set_status(h, "302 Found");
  httpd_resp_set_hdr(h, "Location", "http://4.3.2.1/");
  httpd_resp_set_hdr(h, "Cache-Control", "no-store");
  return httpd_resp_sendstr(h, "Chessboard Setup");
}

void wifiAddPages(httpd_handle_t web) {
  httpd_uri_t get = {.uri = "/wifi", .method = HTTP_GET, .handler = onState, .user_ctx = nullptr};
  httpd_uri_t post = {.uri = "/wifi", .method = HTTP_POST, .handler = onChoice, .user_ctx = nullptr};
  httpd_register_uri_handler(web, &get);
  httpd_register_uri_handler(web, &post);
  httpd_register_err_handler(web, HTTPD_404_NOT_FOUND, onUnknown);
}
