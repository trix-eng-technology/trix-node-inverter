// Deye inverter gateway v3 (ESP32-S3 or ESP32 WROOM): RS485 Modbus RTU -> TRIX (trix-node/1)
// plus a local web UI and an optional Home Assistant broker.
//
//   poller.cpp        reads the inverter in its own task
//   TrixNode          WiFi, provisioning, MQTT to TRIX, signed OTA (shared lib)
//   web_server.cpp    local UI and API, inverter writes behind the admin password
//   local_mqtt.cpp    firmware 2.x payload + HA discovery to a second broker
//   energy.cpp        GEN-port energy and 30-day history in NVS
#include <Arduino.h>
#include <ESPmDNS.h>
#include <TrixNode.h>
#include <time.h>

#include "app.h"
#include "app_config.h"
#include "audit.h"
#include "energy.h"
#include "inverter_settings.h"
#include "local_mqtt.h"
#include "payload.h"
#include "poller.h"
#include "web_server.h"

// OTA public key, same file as every TRIX device. Without it the gateway runs
// but never updates over the air.
#if __has_include("trix_ota_pubkey.h")
#include "trix_ota_pubkey.h"
#define OTA_KEY TRIX_OTA_PUBKEY
#else
#warning "include/trix_ota_pubkey.h missing: OTA disabled in this build"
#define OTA_KEY nullptr
#endif

static TrixNode node(FW_TYPE, FW_VERSION, OTA_KEY);

static uint32_t rebootAt = 0;
static bool factoryResetPending = false;
static uint32_t tzRevision = 0;

// ---------------------------------------------------------------- app.h

namespace app {

void scheduleReboot(uint32_t delayMs) { rebootAt = (millis() + delayMs) | 1; }
void scheduleFactoryReset() { factoryResetPending = true; }

void statusJson(JsonObject o) {
  o["fw"] = FW_VERSION;
  o["type"] = FW_TYPE;
  o["lib"] = TRIX_NODE_VERSION;
  o["chip"] = ESP.getChipModel();
  o["uptime_s"] = millis() / 1000;
  o["heap"] = ESP.getFreeHeap();
  o["heap_min"] = ESP.getMinFreeHeap();
  time_t now = time(nullptr);
  o["time_synced"] = now > 1700000000;
  if (now > 1700000000) {
    char buf[24];
    tm lt;
    localtime_r(&now, &lt);
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &lt);
    o["local_time"] = buf;
  }
  JsonObject w = o["wifi"].to<JsonObject>();
  w["ssid"] = WiFi.SSID();
  w["ip"] = WiFi.localIP().toString();
  w["rssi_dbm"] = WiFi.RSSI();
  w["mac"] = WiFi.macAddress();
  JsonObject t = o["trix"].to<JsonObject>();
  t["connected"] = node.connected();
  t["site"] = node.siteSlug();
  t["device_id"] = node.deviceId();
  t["interval_s"] = node.intervalSeconds();
  t["ota"] = OTA_KEY != nullptr;
}

}  // namespace app

// ---------------------------------------------------------------- TRIX commands
// Read-only on purpose: TRIX can look at the inverter but not change it.
// Register writes stay on the local page behind the admin password.

static bool onTrixCommand(const char* action, JsonObjectConst cmd, JsonObject reply) {
  if (strcmp(action, "inverter_status") == 0) {
    deye::InverterData d;
    if (!poller::snapshot(d, 200)) {
      reply["ok"] = false;
      reply["error"] = "busy";
      return true;
    }
    reply["online"] = poller::online();
    reply["model"] = poller::profile().id;
    reply["polls"] = d.polls;
    reply["poll_failures"] = d.poll_failures;
    reply["frames_ok"] = d.frames_ok;
    reply["frames_err"] = d.frames_err;
    reply["last_error"] = mb::resultName(d.last_error);
    return true;
  }
  if (strcmp(action, "inv_get") == 0) {
    reply["remote_control"] = cfg.remote_control;
    inverter_settings::remoteGet(reply);
    return true;
  }
  if (strcmp(action, "inv_set") == 0) {
    reply["remote_control"] = cfg.remote_control;
    if (!cfg.remote_control) {
      reply["ok"] = false;
      reply["error"] = "remote_disabled";
      return true;
    }
    inverter_settings::remoteSet(cmd, reply);
    return true;
  }
  if (strcmp(action, "read_registers") == 0) {
    long addr = cmd["addr"] | -1L;
    long count = cmd["count"] | 1L;
    if (addr < 0 || addr > 65535 || count < 1 || count > 64) {
      reply["ok"] = false;
      reply["error"] = "addr 0-65535, count 1-64";
      return true;
    }
    uint16_t v[64];
    bool ok[64] = {};
    mb::Result r = poller::readRange(addr, count, v, ok);
    reply["ok"] = r == mb::OK;
    reply["result"] = mb::resultName(r);
    reply["addr"] = addr;
    JsonArray a = reply["values"].to<JsonArray>();
    for (long i = 0; i < count; i++) {
      if (ok[i]) a.add(v[i]);
      else a.add(nullptr);
    }
    return true;
  }
  return false;
}

// ---------------------------------------------------------------- schedule

// Monthly Solar Sell: turn selling on/off on a day of the month. Fires once
// per day after NTP sync. It is its own opt-in, so it does not need an
// elevated session.
static void scheduleTick() {
  static uint32_t lastCheck = 0;
  static int firedDay = -1;
  if (!cfg.sell_on_day && !cfg.sell_off_day) return;
  if (millis() - lastCheck < 60000) return;
  lastCheck = millis();
  time_t now = time(nullptr);
  if (now < 1700000000 || !poller::online()) return;
  tm lt;
  localtime_r(&now, &lt);
  if (lt.tm_mday == firedDay) return;
  int value = -1;
  if (cfg.sell_on_day == lt.tm_mday) value = 1;
  else if (cfg.sell_off_day == lt.tm_mday) value = 0;
  if (value < 0) return;
  poller::WriteResult w = poller::writeRegister(inverter_settings::REG_SOLAR_SELL, value);
  audit::log("sched", "solar sell %s on day %d: %s", value ? "on" : "off", lt.tm_mday,
             w.ok ? "ok" : mb::resultName(w.rc));
  if (w.ok) firedDay = lt.tm_mday;  // retried next minute when it failed
}

// ---------------------------------------------------------------- telemetry

static void publishTelemetry() {
  if (!node.connected() || !node.due()) return;
  JsonDocument d;
  deye::InverterData data;
  if (poller::online() && poller::snapshot(data)) {
    deye::buildTelemetry(d.to<JsonObject>(), data, poller::profile());
  } else {
    // Standard rule: no fake zeros when the source is not answering.
    d["sensor_error"] = true;
  }
  d["rssi_dbm"] = WiFi.RSSI();
  if (!node.publishTelemetry(d)) Serial.println("[trix] telemetry publish failed");
}

static void applyTimezone() {
  if (tzRevision == config::revision()) return;
  tzRevision = config::revision();
  setenv("TZ", cfg.tz, 1);
  tzset();
}

// ---------------------------------------------------------------- setup / loop

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.printf("\n[deye] gateway %s on %s\n", FW_VERSION, ESP.getChipModel());

  config::load();
  audit::begin();
  poller::begin();
  energy::begin();

  if (cfg.led_pin >= 0) node.setStatusLed(cfg.led_pin);
  node.setDefaultInterval(30);
  node.onCommand(onTrixCommand);
  node.setMetaExtra([](JsonObject meta) {
    const deye::ModelProfile& p = poller::profile();
    meta["model"] = p.id;
    meta["model_verified"] = p.verified;
    meta["phase"] = p.phase;
    meta["pv_strings"] = p.pv_strings;
    meta["web"] = "http://" + WiFi.localIP().toString() + "/";
  });
  node.begin();  // opens the setup portal when there is nothing in NVS

  // TrixNode starts SNTP in UTC; day boundaries here follow the local zone.
  configTzTime(cfg.tz, "pool.ntp.org", "time.google.com");
  tzRevision = config::revision();
  audit::log("boot", "fw %s, model %s, device %s", FW_VERSION, cfg.model, node.deviceId());
}

void loop() {
  node.loop();

  if (WiFi.status() == WL_CONNECTED && !web::started()) {
    web::begin();
    if (MDNS.begin(node.deviceId())) MDNS.addService("http", "tcp", 80);
  }

  publishTelemetry();
  local_mqtt::loop();
  energy::tick();
  scheduleTick();
  applyTimezone();

  if (factoryResetPending) {
    config::resetToDefaults();
    energy::clear();
    audit::clear();
    node.factoryReset();  // clears the TRIX settings and reboots into the portal
  }
  if (rebootAt && (int32_t)(millis() - rebootAt) >= 0) {
    Serial.println("[deye] rebooting");
    delay(100);
    ESP.restart();
  }
  delay(2);
}
