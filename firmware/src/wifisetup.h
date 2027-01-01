// SPDX-License-Identifier: GPL-3.0-or-later
// The Wi-Fi. Joins the network it knows. Without one that works it opens its own, "Chessboard Setup", with a page
// where a human picks the home network and types the password.
//
// The setup network opens when no Wi-Fi is stored, when the stored one has been gone for two minutes, or when
// somebody holds the BOOT button for five seconds. It closes again once the chessboard is in the home network.
#pragma once

#include <Arduino.h>  // first: the web server's headers redefine names it uses
#include <esp_http_server.h>

#include <string>

struct WifiInfo {
  bool known = false, online = false, setup = false;  // setup: its own network is open
  std::string name, ip, problem;                      // problem: why joining failed, in words
  int signal = 0;
};

void wifiBegin();
bool wifiLoop();  // from loop(); true when something has changed
WifiInfo wifiInfo();
void wifiJoin(const std::string &name, const std::string &password);  // stored only if it works
void wifiForget();

// For the web server
bool wifiIsSetup(httpd_req_t *h);  // whether the request comes from the setup network
esp_err_t wifiPage(httpd_req_t *h);
void wifiAddPages(httpd_handle_t web);
