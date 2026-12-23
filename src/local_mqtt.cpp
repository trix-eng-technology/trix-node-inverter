#include "local_mqtt.h"

#include <ArduinoJson.h>
#include <PubSubClient.h>
#include <WiFi.h>

#include "app_config.h"
#include "payload.h"
#include "poller.h"

namespace local_mqtt {

namespace {

WiFiClient net;
PubSubClient client(net);
uint32_t lastTry = 0, backoffMs = 5000, lastPublish = 0;
bool discoveryDone = false;
uint32_t seenRevision = 0;

// Same node id as firmware 2.x, so Home Assistant keeps the existing entities.
String haNode() {
  String out = "deye_";
  bool any = false;
  for (const char* s = cfg.device_name; *s && out.length() < 37; s++) {
    char c = *s;
    if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out += c;
    else if (c == '_' || c == '-' || c == ' ') out += '_';
    else continue;
    any = true;
  }
  if (!any) out += "deye";
  return out;
}

String topic(const char* leaf) { return String(cfg.lm_topic) + "/" + leaf; }

struct HaSensor {
  const char* id;
  const char* name;
  const char* unit;
  const char* cls;
  const char* stateClass;
  const char* tpl;
  uint8_t needs;  // 0 always, 1 third PV string
};

const HaSensor SENSORS[] = {
    {"pv1_power", "PV1 Power", "W", "power", "measurement", "{{ value_json.pv.s1.p }}", 0},
    {"pv2_power", "PV2 Power", "W", "power", "measurement", "{{ value_json.pv.s2.p }}", 0},
    {"pv3_power", "PV3 Power", "W", "power", "measurement", "{{ value_json.pv.s3.p }}", 1},
    {"batt_power", "Battery Power", "W", "power", "measurement", "{{ value_json.battery.p }}", 0},
    {"grid_power", "Grid Power", "W", "power", "measurement", "{{ value_json.grid.p_total }}", 0},
    {"load_power", "Load Power", "W", "power", "measurement", "{{ value_json.load.p_total }}", 0},
    {"gen_power", "Gen Power", "W", "power", "measurement", "{{ value_json.gen.power }}", 0},
    {"pv1_v", "PV1 Voltage", "V", "voltage", "measurement", "{{ value_json.pv.s1.v }}", 0},
    {"pv1_i", "PV1 Current", "A", "current", "measurement", "{{ value_json.pv.s1.i }}", 0},
    {"pv2_v", "PV2 Voltage", "V", "voltage", "measurement", "{{ value_json.pv.s2.v }}", 0},
    {"pv2_i", "PV2 Current", "A", "current", "measurement", "{{ value_json.pv.s2.i }}", 0},
    {"pv3_v", "PV3 Voltage", "V", "voltage", "measurement", "{{ value_json.pv.s3.v }}", 1},
    {"pv3_i", "PV3 Current", "A", "current", "measurement", "{{ value_json.pv.s3.i }}", 1},
    {"batt_v", "Battery Voltage", "V", "voltage", "measurement", "{{ value_json.battery.v }}", 0},
    {"batt_i", "Battery Current", "A", "current", "measurement", "{{ value_json.battery.i }}", 0},
    {"grid_v_l1", "Grid Voltage L1", "V", "voltage", "measurement", "{{ value_json.grid.v[0] }}", 0},
    {"grid_i_l1", "Grid Current L1", "A", "current", "measurement", "{{ value_json.grid.i[0] }}", 0},
    {"load_v_l1", "Load Voltage L1", "V", "voltage", "measurement", "{{ value_json.load.v[0] }}", 0},
    {"batt_soc", "Battery SOC", "%", "battery", "measurement", "{{ value_json.battery.soc }}", 0},
    {"batt_temp", "Battery Temp", "\xC2\xB0" "C", "temperature", "measurement", "{{ value_json.battery.temp }}", 0},
    {"dc_temp", "Inverter DC Temp", "\xC2\xB0" "C", "temperature", "measurement", "{{ value_json.system.dc_temp }}", 0},
    {"ac_temp", "Inverter AC Temp", "\xC2\xB0" "C", "temperature", "measurement", "{{ value_json.system.ac_temp }}", 0},
    {"grid_freq", "Grid Frequency", "Hz", "frequency", "measurement", "{{ value_json.grid.freq }}", 0},
    {"pv_today", "PV Today", "kWh", "energy", "total_increasing", "{{ value_json.pv.today_kwh }}", 0},
    {"pv_total", "PV Total", "kWh", "energy", "total_increasing", "{{ value_json.pv.total_kwh }}", 0},
    {"grid_buy_today", "Grid Buy Today", "kWh", "energy", "total_increasing", "{{ value_json.grid.buy_today }}", 0},
    {"grid_sell_today", "Grid Sell Today", "kWh", "energy", "total_increasing", "{{ value_json.grid.sell_today }}", 0},
    {"grid_buy_total", "Grid Buy Total", "kWh", "energy", "total_increasing", "{{ value_json.grid.buy_total }}", 0},
    {"grid_sell_total", "Grid Sell Total", "kWh", "energy", "total_increasing", "{{ value_json.grid.sell_total }}", 0},
    {"load_today", "Load Today", "kWh", "energy", "total_increasing", "{{ value_json.load.today_kwh }}", 0},
    {"load_total", "Load Total", "kWh", "energy", "total_increasing", "{{ value_json.load.total_kwh }}", 0},
    {"run_state", "Inverter State", nullptr, nullptr, nullptr, "{{ value_json.state }}", 0},
};

void publishDiscovery() {
  String node = haNode();
  String state = topic("status");
  String avail = topic("availability");
  const deye::ModelProfile& p = poller::profile();
  char buf[768];
  for (const HaSensor& s : SENSORS) {
    String t = "homeassistant/sensor/" + node + "/" + s.id + "/config";
    if (s.needs == 1 && p.pv_strings < 3) {
      client.publish(t.c_str(), "", true);  // an empty retained config removes the entity
      continue;
    }
    JsonDocument d;
    d["name"] = s.name;
    d["uniq_id"] = node + "_" + s.id;
    d["stat_t"] = state;
    d["avty_t"] = avail;
    d["val_tpl"] = s.tpl;
    if (s.unit) d["unit_of_meas"] = s.unit;
    if (s.cls) d["dev_cla"] = s.cls;
    if (s.stateClass) d["stat_cla"] = s.stateClass;
    JsonObject dev = d["dev"].to<JsonObject>();
    dev["ids"].to<JsonArray>().add(node);
    dev["name"] = cfg.device_name;
    dev["mf"] = p.vendor == deye::VENDOR_HUAWEI ? "Huawei" : "Deye";
    dev["mdl"] = p.id;
    dev["sw"] = FW_VERSION;
    size_t n = serializeJson(d, buf, sizeof(buf));
    client.publish(t.c_str(), (const uint8_t*)buf, n, true);
    client.loop();
  }
  Serial.printf("[lmqtt] discovery published for %s\n", node.c_str());
}

bool connect() {
  client.setServer(cfg.lm_host, cfg.lm_port);
  client.setBufferSize(2048);
  client.setKeepAlive(30);
  String id = haNode() + "-" + String((uint32_t)ESP.getEfuseMac() & 0xFFFFFF, HEX);
  String avail = topic("availability");
  bool ok = client.connect(id.c_str(), cfg.lm_user[0] ? cfg.lm_user : nullptr, cfg.lm_pass[0] ? cfg.lm_pass : nullptr,
                           avail.c_str(), 1, true, "offline");
  if (!ok) {
    Serial.printf("[lmqtt] connect %s:%u failed, state %d\n", cfg.lm_host, cfg.lm_port, client.state());
    return false;
  }
  client.publish(avail.c_str(), "online", true);
  Serial.printf("[lmqtt] connected %s:%u\n", cfg.lm_host, cfg.lm_port);
  return true;
}

}  // namespace

bool connected() { return client.connected(); }

void republishDiscovery() { discoveryDone = false; }

void loop() {
  if (seenRevision != config::revision()) {
    // Settings changed: start over with the new broker, topic or name.
    seenRevision = config::revision();
    if (client.connected()) {
      client.publish(topic("availability").c_str(), "offline", true);
      client.disconnect();
    }
    discoveryDone = false;
    lastTry = 0;
    backoffMs = 5000;
  }
  if (!cfg.lm_enabled || !cfg.lm_host[0] || WiFi.status() != WL_CONNECTED) return;

  if (!client.connected()) {
    discoveryDone = false;
    if (lastTry && millis() - lastTry < backoffMs) return;
    lastTry = millis();
    if (connect()) backoffMs = 5000;
    else backoffMs = min<uint32_t>(backoffMs * 2, 120000);
    return;
  }
  client.loop();

  if (cfg.lm_ha && !discoveryDone) {
    publishDiscovery();
    discoveryDone = true;
  }

  if (millis() - lastPublish < cfg.lm_interval_s * 1000UL) return;
  lastPublish = millis();
  if (!poller::online()) return;  // no stale numbers; HA shows the last value
  deye::InverterData d;
  if (!poller::snapshot(d)) return;
  JsonDocument doc;
  String ip = WiFi.localIP().toString();
  deye::DeviceInfo info{cfg.device_name, FW_VERSION, ip.c_str(), millis()};
  deye::buildStatus(doc.to<JsonObject>(), d, poller::profile(), info);
  static char buf[2048];
  size_t n = serializeJson(doc, buf, sizeof(buf));
  if (n == 0 || n >= sizeof(buf) - 1 || !client.publish(topic("status").c_str(), (const uint8_t*)buf, n, false))
    Serial.println("[lmqtt] publish failed");
}

}  // namespace local_mqtt
