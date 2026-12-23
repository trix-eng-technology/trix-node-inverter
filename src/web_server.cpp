#include "web_server.h"

#include <AsyncJson.h>
#include <ESPAsyncWebServer.h>
#include <Update.h>
#include <WiFi.h>

#include "app.h"
#include "app_config.h"
#include "audit.h"
#include "auth.h"
#include "energy.h"
#include "inverter_settings.h"
#include "local_mqtt.h"
#include "payload.h"
#include "poller.h"
#include "web_assets.gen.h"

namespace web {

namespace {

AsyncWebServer server(80);
bool _started = false;

// ---------------------------------------------------------------- helpers

String sessionToken(AsyncWebServerRequest* req) {
  const AsyncWebHeader* h = req->getHeader("Cookie");
  if (!h) return "";
  const String& c = h->value();
  int i = c.indexOf("sid=");
  if (i < 0) return "";
  int end = c.indexOf(';', i);
  return c.substring(i + 4, end < 0 ? c.length() : end);
}

String clientIp(AsyncWebServerRequest* req) { return req->client() ? req->client()->remoteIP().toString() : "?"; }

void sendJson(AsyncWebServerRequest* req, JsonDocument& doc, int code = 200) {
  AsyncResponseStream* res = req->beginResponseStream("application/json");
  res->setCode(code);
  res->addHeader("Cache-Control", "no-store");
  serializeJson(doc, *res);
  req->send(res);
}

void sendError(AsyncWebServerRequest* req, int code, const char* error, const char* hint = nullptr) {
  JsonDocument d;
  d["error"] = error;
  if (hint) d["hint"] = hint;
  sendJson(req, d, code);
}

// Returns true when the request may go on; otherwise it has been answered.
bool requireSession(AsyncWebServerRequest* req, auth::Session* out = nullptr) {
  if (!auth::webPasswordSet()) {
    sendError(req, 401, "setup_required", "set a web password first");
    return false;
  }
  auth::Session s = auth::check(sessionToken(req));
  if (!s.valid) {
    sendError(req, 401, "unauthorized");
    return false;
  }
  if (out) *out = s;
  return true;
}

bool requireElevated(AsyncWebServerRequest* req) {
  auth::Session s;
  if (!requireSession(req, &s)) return false;
  if (!s.elevated) {
    sendError(req, 403, "admin_required", "enter the admin password to unlock for 15 minutes");
    return false;
  }
  return true;
}

void setSessionCookie(AsyncWebServerResponse* res, const String& token) {
  String c = "sid=" + token + "; Path=/; HttpOnly; SameSite=Strict; Max-Age=" + String(auth::SESSION_TTL_S);
  res->addHeader("Set-Cookie", c);
}

void onJson(const char* uri, ArJsonRequestHandlerFunction fn, size_t maxLen = 2048) {
  auto* h = new AsyncCallbackJsonWebHandler(uri, fn);
  h->setMethod(HTTP_POST);
  h->setMaxContentLength(maxLen);
  server.addHandler(h);
}

const char* passwordProblem(const char* pw) {
  if (!pw) return "missing password";
  size_t n = strlen(pw);
  if (n < 6) return "at least 6 characters";
  if (n > 64) return "at most 64 characters";
  return nullptr;
}

// ---------------------------------------------------------------- auth

void apiAuthState(AsyncWebServerRequest* req) {
  JsonDocument d;
  auth::Session s = auth::check(sessionToken(req));
  d["setup_required"] = !auth::webPasswordSet();
  d["authed"] = s.valid;
  d["elevated"] = s.elevated;
  d["elevated_left_s"] = s.elevatedLeftS;
  d["admin_set"] = auth::adminPasswordSet();
  d["device"] = cfg.device_name;
  d["fw"] = FW_VERSION;
  sendJson(req, d);
}

void loginResponse(AsyncWebServerRequest* req) {
  String token = auth::createSession();
  AsyncWebServerResponse* res = req->beginResponse(200, "application/json", "{\"ok\":true}");
  setSessionCookie(res, token);
  req->send(res);
}

void apiSetup(AsyncWebServerRequest* req, JsonVariant& j) {
  if (auth::webPasswordSet()) return sendError(req, 409, "already_set");
  const char* pw = j["password"];
  if (const char* why = passwordProblem(pw)) return sendError(req, 400, "weak_password", why);
  strlcpy(cfg.web_hash, auth::hashPassword(pw).c_str(), sizeof(cfg.web_hash));
  config::save();
  audit::log("auth", "web password created from %s", clientIp(req).c_str());
  loginResponse(req);
}

void apiLogin(AsyncWebServerRequest* req, JsonVariant& j) {
  if (auth::throttled()) return sendError(req, 429, "too_many_attempts", "wait a minute");
  const char* pw = j["password"] | "";
  if (!auth::webPasswordSet() || !auth::checkPassword(pw, cfg.web_hash)) {
    auth::noteFailure();
    audit::log("auth", "login failed from %s", clientIp(req).c_str());
    return sendError(req, 401, "invalid_password");
  }
  auth::noteSuccess();
  audit::log("auth", "login from %s", clientIp(req).c_str());
  loginResponse(req);
}

void apiLogout(AsyncWebServerRequest* req) {
  auth::dropSession(sessionToken(req));
  AsyncWebServerResponse* res = req->beginResponse(200, "application/json", "{\"ok\":true}");
  res->addHeader("Set-Cookie", "sid=; Path=/; Max-Age=0");
  req->send(res);
}

void apiChangePassword(AsyncWebServerRequest* req, JsonVariant& j) {
  if (!requireSession(req)) return;
  const char* cur = j["current"] | "";
  const char* pw = j["password"];
  if (!auth::checkPassword(cur, cfg.web_hash)) {
    auth::noteFailure();
    return sendError(req, 401, "invalid_password", "current web password is wrong");
  }
  if (const char* why = passwordProblem(pw)) return sendError(req, 400, "weak_password", why);
  strlcpy(cfg.web_hash, auth::hashPassword(pw).c_str(), sizeof(cfg.web_hash));
  config::save();
  auth::dropAll();  // every other browser has to sign in again
  audit::log("auth", "web password changed from %s", clientIp(req).c_str());
  loginResponse(req);
}

void apiSetAdmin(AsyncWebServerRequest* req, JsonVariant& j) {
  if (!requireSession(req)) return;
  const char* pw = j["password"];
  // Changing an existing admin password needs the old one; the first one
  // only needs a signed-in session.
  if (auth::adminPasswordSet() && !auth::checkPassword(j["current"] | "", cfg.admin_hash)) {
    auth::noteFailure();
    return sendError(req, 401, "invalid_password", "current admin password is wrong");
  }
  if (const char* why = passwordProblem(pw)) return sendError(req, 400, "weak_password", why);
  if (auth::checkPassword(pw, cfg.web_hash))
    return sendError(req, 400, "same_as_web", "the admin password must differ from the web password");
  strlcpy(cfg.admin_hash, auth::hashPassword(pw).c_str(), sizeof(cfg.admin_hash));
  config::save();
  audit::log("auth", "admin password set from %s", clientIp(req).c_str());
  JsonDocument d;
  d["ok"] = true;
  sendJson(req, d);
}

void apiElevate(AsyncWebServerRequest* req, JsonVariant& j) {
  if (!requireSession(req)) return;
  if (!auth::adminPasswordSet()) return sendError(req, 409, "admin_not_set", "set an admin password on the System page");
  if (auth::throttled()) return sendError(req, 429, "too_many_attempts", "wait a minute");
  if (!auth::checkPassword(j["password"] | "", cfg.admin_hash)) {
    auth::noteFailure();
    audit::log("auth", "admin unlock refused from %s", clientIp(req).c_str());
    return sendError(req, 401, "invalid_password");
  }
  auth::noteSuccess();
  auth::elevate(sessionToken(req));
  audit::log("auth", "admin unlocked from %s", clientIp(req).c_str());
  JsonDocument d;
  d["ok"] = true;
  d["elevated_left_s"] = auth::ELEVATE_S;
  sendJson(req, d);
}

void apiUnelevate(AsyncWebServerRequest* req) {
  if (!requireSession(req)) return;
  auth::unelevate(sessionToken(req));
  JsonDocument d;
  d["ok"] = true;
  sendJson(req, d);
}

// ---------------------------------------------------------------- data

void apiData(AsyncWebServerRequest* req) {
  if (!requireSession(req)) return;
  deye::InverterData d;
  if (!poller::snapshot(d, 200)) return sendError(req, 503, "busy");
  JsonDocument doc;
  String ip = WiFi.localIP().toString();
  deye::DeviceInfo info{cfg.device_name, FW_VERSION, ip.c_str(), millis()};
  deye::buildStatus(doc.to<JsonObject>(), d, poller::profile(), info);
  doc["online"] = poller::online();
  doc["age_ms"] = d.last_ok_ms ? millis() - d.last_ok_ms : -1;
  doc["pv_strings"] = poller::profile().pv_strings;
  sendJson(req, doc);
}

void apiStatus(AsyncWebServerRequest* req) {
  if (!requireSession(req)) return;
  JsonDocument doc;
  app::statusJson(doc.to<JsonObject>());
  deye::InverterData d;
  if (poller::snapshot(d, 200)) {
    JsonObject m = doc["modbus"].to<JsonObject>();
    m["online"] = poller::online();
    m["age_ms"] = d.last_ok_ms ? millis() - d.last_ok_ms : -1;
    m["polls"] = d.polls;
    m["poll_failures"] = d.poll_failures;
    m["frames_ok"] = d.frames_ok;
    m["frames_err"] = d.frames_err;
    m["last_error"] = mb::resultName(d.last_error);
  }
  JsonObject lm = doc["local_mqtt"].to<JsonObject>();
  lm["enabled"] = cfg.lm_enabled;
  lm["connected"] = local_mqtt::connected();
  sendJson(req, doc);
}

void apiHistory(AsyncWebServerRequest* req) {
  if (!requireSession(req)) return;
  JsonDocument doc;
  energy::historyJson(doc.to<JsonObject>());
  sendJson(req, doc);
}

void apiModels(AsyncWebServerRequest* req) {
  if (!requireSession(req)) return;
  JsonDocument doc;
  JsonArray a = doc.to<JsonArray>();
  for (int i = 0; i < deye::profileCount(); i++) {
    const deye::ModelProfile& p = deye::profileAt(i);
    JsonObject o = a.add<JsonObject>();
    o["id"] = p.id;
    o["label"] = p.label;
    o["phase"] = p.phase;
    o["pv_strings"] = p.pv_strings;
    o["verified"] = p.verified;
  }
  sendJson(req, doc);
}

// ---------------------------------------------------------------- config

void apiConfigGet(AsyncWebServerRequest* req) {
  if (!requireSession(req)) return;
  JsonDocument doc;
  config::toJson(doc.to<JsonObject>(), false);
  sendJson(req, doc);
}

void apiConfigPost(AsyncWebServerRequest* req, JsonVariant& j) {
  auth::Session s;
  if (!requireSession(req, &s)) return;
  JsonDocument doc;
  JsonArray errors = doc["errors"].to<JsonArray>();
  // Remote control lets TRIX write inverter settings: admin unlock only.
  if (!j["remote_control"].isNull()) {
    bool want = j["remote_control"].as<bool>();
    if (want != cfg.remote_control && !s.elevated) {
      errors.add("remote_control: unlock with the admin password first");
      j.remove("remote_control");
    } else if (want != cfg.remote_control) {
      audit::log("config", "remote control from TRIX turned %s from %s", want ? "on" : "off", clientIp(req).c_str());
    }
  }
  int changed = config::fromJson(j.as<JsonObjectConst>(), errors, false);
  if (changed) audit::log("config", "%d setting(s) changed from %s", changed, clientIp(req).c_str());
  doc["changed"] = changed;
  config::toJson(doc["config"].to<JsonObject>(), false);
  sendJson(req, doc);
}

// ---------------------------------------------------------------- modbus + inverter

void apiModbusRead(AsyncWebServerRequest* req) {
  if (!requireSession(req)) return;
  if (!req->hasParam("addr")) return sendError(req, 400, "missing addr");
  long addr = req->getParam("addr")->value().toInt();
  long count = req->hasParam("count") ? req->getParam("count")->value().toInt() : 1;
  if (addr < 0 || addr > 65535 || count < 1 || count > 64 || addr + count > 65536)
    return sendError(req, 400, "range", "addr 0-65535, count 1-64");
  uint16_t v[64];
  bool ok[64] = {};
  mb::Result r = poller::readRange(addr, count, v, ok);
  JsonDocument doc;
  doc["addr"] = addr;
  doc["count"] = count;
  doc["result"] = mb::resultName(r);
  JsonArray a = doc["values"].to<JsonArray>();
  for (long i = 0; i < count; i++) {
    if (ok[i]) a.add(v[i]);
    else a.add(nullptr);
  }
  sendJson(req, doc);
}

void apiInverterGet(AsyncWebServerRequest* req) {
  auth::Session s;
  if (!requireSession(req, &s)) return;
  JsonDocument doc;
  inverter_settings::readJson(doc.to<JsonObject>());
  doc["elevated"] = s.elevated;
  sendJson(req, doc);
}

void apiInverterSettings(AsyncWebServerRequest* req, JsonVariant& j) {
  if (!requireElevated(req)) return;
  JsonDocument doc;
  String who = "web " + clientIp(req);
  inverter_settings::writeSettings(j.as<JsonObjectConst>(), doc.to<JsonObject>(), who.c_str());
  sendJson(req, doc);
}

void apiInverterTou(AsyncWebServerRequest* req, JsonVariant& j) {
  if (!requireElevated(req)) return;
  JsonDocument doc;
  String who = "web " + clientIp(req);
  inverter_settings::writeTou(j.as<JsonObjectConst>(), doc.to<JsonObject>(), who.c_str());
  sendJson(req, doc);
}

// ---------------------------------------------------------------- system

void apiReboot(AsyncWebServerRequest* req) {
  if (!requireSession(req)) return;
  audit::log("system", "reboot from %s", clientIp(req).c_str());
  app::scheduleReboot(800);
  JsonDocument d;
  d["ok"] = true;
  sendJson(req, d);
}

void apiFactoryReset(AsyncWebServerRequest* req) {
  if (!requireElevated(req)) return;
  audit::log("system", "factory reset from %s", clientIp(req).c_str());
  app::scheduleFactoryReset();
  JsonDocument d;
  d["ok"] = true;
  sendJson(req, d);
}

void apiBackup(AsyncWebServerRequest* req) {
  if (!requireSession(req)) return;
  JsonDocument doc;
  doc["_format"] = "deye-gateway-backup";
  doc["_version"] = 3;
  doc["_fw"] = FW_VERSION;
  config::toJson(doc["config"].to<JsonObject>(), true);
  String out;
  serializeJsonPretty(doc, out);
  AsyncWebServerResponse* res = req->beginResponse(200, "application/json", out);
  res->addHeader("Content-Disposition", "attachment; filename=\"deye-gateway-backup.json\"");
  res->addHeader("Cache-Control", "no-store");
  req->send(res);
  audit::log("config", "backup downloaded from %s", clientIp(req).c_str());
}

void apiRestore(AsyncWebServerRequest* req, JsonVariant& j) {
  if (!requireElevated(req)) return;
  if (strcmp(j["_format"] | "", "deye-gateway-backup") != 0 || !j["config"].is<JsonObject>())
    return sendError(req, 400, "not_a_backup", "expected a file from System > Backup");
  JsonDocument doc;
  JsonArray errors = doc["errors"].to<JsonArray>();
  int changed = config::fromJson(j["config"].as<JsonObjectConst>(), errors, true);
  audit::log("config", "restore from %s: %d field(s)", clientIp(req).c_str(), changed);
  doc["changed"] = changed;
  sendJson(req, doc);
}

void apiAudit(AsyncWebServerRequest* req) {
  if (!requireSession(req)) return;
  AsyncResponseStream* res = req->beginResponseStream("application/x-ndjson");
  res->addHeader("Cache-Control", "no-store");
  audit::read([](const uint8_t* data, size_t len, void* ctx) { static_cast<AsyncResponseStream*>(ctx)->write(data, len); },
              res);
  req->send(res);
}

void apiAuditClear(AsyncWebServerRequest* req) {
  if (!requireElevated(req)) return;
  audit::clear();
  audit::log("system", "audit log cleared from %s", clientIp(req).c_str());
  JsonDocument d;
  d["ok"] = true;
  sendJson(req, d);
}

// Firmware from the browser. TRIX OTA is the normal path (signed, checked
// against the TRIX key); this one is for a gateway that cannot reach TRIX and
// is therefore limited to an elevated session.
struct UploadState {
  bool allowed = false;
  bool failed = false;
  String error;
};
UploadState upload;

void firmwareChunk(AsyncWebServerRequest* req, const String& filename, size_t index, uint8_t* data, size_t len,
                   bool final) {
  if (index == 0) {
    upload = UploadState();
    auth::Session s = auth::check(sessionToken(req));
    upload.allowed = auth::webPasswordSet() && s.valid && s.elevated;
    if (!upload.allowed) return;
    audit::log("ota", "browser upload %s started from %s", filename.c_str(), clientIp(req).c_str());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
      upload.failed = true;
      upload.error = Update.errorString();
    }
  }
  if (!upload.allowed || upload.failed) return;
  if (Update.write(data, len) != len) {
    upload.failed = true;
    upload.error = Update.errorString();
    Update.abort();
    return;
  }
  if (final && !Update.end(true)) {
    upload.failed = true;
    upload.error = Update.errorString();
  }
}

void firmwareDone(AsyncWebServerRequest* req) {
  if (!upload.allowed) return sendError(req, 403, "admin_required");
  if (upload.failed) {
    audit::log("ota", "browser upload failed: %s", upload.error.c_str());
    return sendError(req, 400, "update_failed", upload.error.c_str());
  }
  audit::log("ota", "browser upload ok, rebooting");
  app::scheduleReboot(1500);
  JsonDocument d;
  d["ok"] = true;
  sendJson(req, d);
}

// ---------------------------------------------------------------- static UI

void serveAsset(AsyncWebServerRequest* req, const WebAsset& a) {
  if (req->hasHeader("If-None-Match") && req->getHeader("If-None-Match")->value() == a.etag) {
    req->send(304);
    return;
  }
  AsyncWebServerResponse* res = req->beginResponse(200, a.mime, a.data, a.len);
  res->addHeader("Content-Encoding", "gzip");
  res->addHeader("ETag", a.etag);
  res->addHeader("Cache-Control", "no-cache");
  req->send(res);
}

}  // namespace

bool started() { return _started; }

void begin() {
  if (_started) return;

  server.on("/api/auth", HTTP_GET, apiAuthState);
  onJson("/api/auth/setup", apiSetup);
  onJson("/api/auth/login", apiLogin);
  server.on("/api/auth/logout", HTTP_POST, apiLogout);
  onJson("/api/auth/password", apiChangePassword);
  onJson("/api/auth/admin", apiSetAdmin);
  onJson("/api/auth/elevate", apiElevate);
  server.on("/api/auth/unelevate", HTTP_POST, apiUnelevate);

  server.on("/api/data", HTTP_GET, apiData);
  server.on("/api/status", HTTP_GET, apiStatus);
  server.on("/api/history", HTTP_GET, apiHistory);
  server.on("/api/models", HTTP_GET, apiModels);
  server.on("/api/config", HTTP_GET, apiConfigGet);
  onJson("/api/config", apiConfigPost);

  server.on("/api/modbus/read", HTTP_GET, apiModbusRead);
  server.on("/api/inverter", HTTP_GET, apiInverterGet);
  onJson("/api/inverter/settings", apiInverterSettings);
  onJson("/api/inverter/tou", apiInverterTou);

  server.on("/api/system/reboot", HTTP_POST, apiReboot);
  server.on("/api/system/factory_reset", HTTP_POST, apiFactoryReset);
  server.on("/api/system/backup", HTTP_GET, apiBackup);
  onJson("/api/system/restore", apiRestore, 8192);
  server.on("/api/system/firmware", HTTP_POST, firmwareDone, firmwareChunk);
  server.on("/api/audit", HTTP_GET, apiAudit);
  server.on("/api/audit/clear", HTTP_POST, apiAuditClear);

  for (size_t i = 0; i < WEB_ASSET_COUNT; i++) {
    const WebAsset* a = &WEB_ASSETS[i];
    server.on(a->path, HTTP_GET, [a](AsyncWebServerRequest* r) { serveAsset(r, *a); });
    if (strcmp(a->path, "/index.html") == 0)
      server.on("/", HTTP_GET, [a](AsyncWebServerRequest* r) { serveAsset(r, *a); });
  }
  server.onNotFound([](AsyncWebServerRequest* r) {
    if (r->url().startsWith("/api/")) sendError(r, 404, "not_found");
    else r->redirect("/");
  });

  DefaultHeaders::Instance().addHeader("X-Content-Type-Options", "nosniff");
  DefaultHeaders::Instance().addHeader("X-Frame-Options", "DENY");
  server.begin();
  _started = true;
  Serial.printf("[web] http://%s/\n", WiFi.localIP().toString().c_str());
}

}  // namespace web
