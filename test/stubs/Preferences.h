// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstring>
#include <string>
inline std::string &saved() { static std::string s; return s; }
struct Preferences {
  void begin(const char *) {}
  void putBytes(const char *, const void *d, size_t n) { saved().assign((const char *)d, n); }
  size_t getBytesLength(const char *) { return saved().size(); }
  size_t getBytes(const char *, void *d, size_t n) { memcpy(d, saved().data(), n); return n; }
};
