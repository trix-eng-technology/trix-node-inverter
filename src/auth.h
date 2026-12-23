// Local web sign-in.
//
//   web password    opens the UI (read data, change gateway settings)
//   admin password  elevates one session for 15 minutes: inverter writes,
//                   restore, firmware upload, factory reset
//
// Passwords are stored as salted, iterated SHA-256 in cfg.web_hash /
// cfg.admin_hash. Sessions are random tokens held in RAM, so a reboot signs
// everyone out and drops every elevation.
#pragma once
#include <Arduino.h>

namespace auth {

static const uint32_t SESSION_TTL_S = 7 * 24 * 3600;
static const uint32_t ELEVATE_S = 15 * 60;

bool webPasswordSet();
bool adminPasswordSet();

String hashPassword(const char* password);
bool checkPassword(const char* password, const char* stored);

// Login throttle: after 5 failures, everything is refused for 60 s.
bool throttled();
void noteFailure();
void noteSuccess();

// Returns the new session token; with 8 sessions open the oldest is dropped.
String createSession();
void dropSession(const String& token);
void dropAll();

struct Session {
  bool valid;
  bool elevated;
  uint32_t elevatedLeftS;
};
Session check(const String& token);
bool elevate(const String& token);
void unelevate(const String& token);

}  // namespace auth
