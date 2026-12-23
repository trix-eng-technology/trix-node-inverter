#include "inverter_settings.h"

#include "audit.h"
#include "poller.h"

namespace inverter_settings {

namespace {

struct Def {
  const char* key;
  uint16_t reg;
  uint16_t min, max;
  const char* label;
  const char* unit;
  const char* options;  // "value:label|..." for a choice, nullptr for a number
  bool experimental;
};

// Deye SG04LP1 holding registers, single write (FC 0x10, count 1).
const Def DEFS[] = {
    {"solar_sell_enable", 247, 0, 1, "Solar sell", nullptr, "0:Off|1:On", false},
    {"limit_control", 244, 0, 2, "Export limit mode", nullptr, "0:Selling first|1:Zero export to load|2:Zero export to CT", false},
    {"max_export_power_w", 245, 0, 8000, "Max export power", "W", nullptr, false},
    {"energy_mode", 243, 0, 1, "Energy priority", nullptr, "0:Battery first|1:Load first", false},
    {"min_soc_shutdown", 217, 0, 100, "Battery shutdown SOC", "%", nullptr, false},
    {"max_charge_current", 210, 0, 185, "Max charge current", "A", nullptr, false},
    {"max_discharge_current", 211, 0, 185, "Max discharge current", "A", nullptr, false},
    {"grid_charge_enable", 232, 0, 1, "Charge battery from grid", nullptr, "0:Off|1:On", false},
    // From the single-phase protocol document, in a block marked "MI"
    // (micro-inverter). They read 0/24/0/0 on SUN-5K-SG04LP1 and it is not yet
    // shown that the hybrid acts on them.
    {"pf_regulation", 39, 0, 2000, "Power factor (raw, PF = (raw - 1000) / 1000)", nullptr, nullptr, true},
    {"reactive_power_reg", 41, 0, 1200, "Reactive power (0.1 %)", nullptr, nullptr, true},
};
const size_t DEF_COUNT = sizeof(DEFS) / sizeof(DEFS[0]);

// Time-of-Use: 6 slots. Enable 0/0xFF, time HHMM, sell power W, battery
// minimum voltage in 0.01 V.
const uint16_t TOU_ENABLE = 248;
const uint16_t TOU_TIME = 250;
const uint16_t TOU_POWER = 256;
const uint16_t TOU_VOLT = 262;
const int TOU_SLOTS = 6;

// One read covers the settings and TOU program, one the PF/Q block and one
// the reactive monitor.
const uint16_t MAIN_START = 210, MAIN_COUNT = 58;  // 210-267
const uint16_t PFQ_START = 39, PFQ_COUNT = 4;      // 39-42
const uint16_t MON_START = 86, MON_COUNT = 8;      // 86-93

struct Words {
  uint16_t v[MAIN_COUNT];
  bool ok[MAIN_COUNT];
};

bool deyeOnly(JsonObject o) {
  if (poller::profile().vendor == deye::VENDOR_DEYE) return true;
  o["supported"] = false;
  o["reason"] = "settings are mapped for Deye hybrids only";
  return false;
}

bool getWord(uint16_t reg, const uint16_t* v, const bool* ok, uint16_t start, uint16_t count, uint16_t& out) {
  if (reg < start || reg >= start + count || !ok[reg - start]) return false;
  out = v[reg - start];
  return true;
}

void addResult(JsonObject r, const poller::WriteResult& w) {
  r["ok"] = w.ok;
  r["actual"] = w.actual;
  r["rc"] = w.rc;
  r["rc_name"] = mb::resultName(w.rc);
  if (!w.ok) r["error"] = w.rc == mb::OK ? "verify_mismatch" : "modbus";
}

}  // namespace

void readJson(JsonObject o) {
  if (!deyeOnly(o)) return;
  o["supported"] = true;

  static Words blk;
  uint16_t pfq[PFQ_COUNT], mon[MON_COUNT];
  bool pfqOk[PFQ_COUNT] = {}, monOk[MON_COUNT] = {};
  memset(blk.ok, 0, sizeof(blk.ok));
  mb::Result rMain = poller::readRange(MAIN_START, MAIN_COUNT, blk.v, blk.ok);
  poller::readRange(PFQ_START, PFQ_COUNT, pfq, pfqOk);
  poller::readRange(MON_START, MON_COUNT, mon, monOk);
  if (rMain != mb::OK) o["read_error"] = mb::resultName(rMain);

  JsonArray defs = o["defs"].to<JsonArray>();
  JsonObject values = o["values"].to<JsonObject>();
  for (size_t i = 0; i < DEF_COUNT; i++) {
    const Def& d = DEFS[i];
    JsonObject j = defs.add<JsonObject>();
    j["key"] = d.key;
    j["reg"] = d.reg;
    j["min"] = d.min;
    j["max"] = d.max;
    j["label"] = d.label;
    if (d.unit) j["unit"] = d.unit;
    if (d.options) j["options"] = d.options;
    if (d.experimental) j["experimental"] = true;
    uint16_t v;
    bool have = d.reg >= MAIN_START ? getWord(d.reg, blk.v, blk.ok, MAIN_START, MAIN_COUNT, v)
                                    : getWord(d.reg, pfq, pfqOk, PFQ_START, PFQ_COUNT, v);
    if (have) values[d.key] = v;
  }

  JsonObject tou = o["tou"].to<JsonObject>();
  uint16_t en;
  if (getWord(TOU_ENABLE, blk.v, blk.ok, MAIN_START, MAIN_COUNT, en)) tou["enabled"] = en != 0;
  JsonArray slots = tou["slots"].to<JsonArray>();
  for (int i = 0; i < TOU_SLOTS; i++) {
    JsonObject s = slots.add<JsonObject>();
    uint16_t t, p, v;
    if (getWord(TOU_TIME + i, blk.v, blk.ok, MAIN_START, MAIN_COUNT, t)) s["time"] = t;
    if (getWord(TOU_POWER + i, blk.v, blk.ok, MAIN_START, MAIN_COUNT, p)) s["power"] = p;
    if (getWord(TOU_VOLT + i, blk.v, blk.ok, MAIN_START, MAIN_COUNT, v)) s["voltage"] = v / 100.0;
  }

  // Raw words only: which of these carry Q and PF on the hybrid is what the
  // current test is trying to find out.
  JsonObject m = o["reactive_monitor"].to<JsonObject>();
  for (int i = 0; i < MON_COUNT; i++) {
    char k[8];
    snprintf(k, sizeof(k), "r%u", MON_START + i);
    if (monOk[i]) m[k] = mon[i];
  }
}

void writeSettings(JsonObjectConst in, JsonObject out, const char* who) {
  if (!deyeOnly(out)) return;
  JsonObject results = out["results"].to<JsonObject>();
  for (size_t i = 0; i < DEF_COUNT; i++) {
    const Def& d = DEFS[i];
    JsonVariantConst v = in[d.key];
    if (v.isNull()) continue;
    JsonObject r = results[d.key].to<JsonObject>();
    long want;
    if (v.is<bool>()) want = v.as<bool>() ? 1 : 0;
    else if (v.is<long>()) want = v.as<long>();
    else {
      r["ok"] = false;
      r["error"] = "wrong_type";
      continue;
    }
    r["requested"] = want;
    if (want < d.min || want > d.max) {
      r["ok"] = false;
      r["error"] = "out_of_range";
      r["min"] = d.min;
      r["max"] = d.max;
      continue;
    }
    poller::WriteResult w = poller::writeRegister(d.reg, (uint16_t)want);
    addResult(r, w);
    audit::log("write", "%s reg %u = %ld, read back %u, %s (%s)", d.key, d.reg, want, w.actual,
               w.ok ? "ok" : mb::resultName(w.rc), who);
  }
}

void writeTou(JsonObjectConst in, JsonObject out, const char* who) {
  if (!deyeOnly(out)) return;
  JsonArray results = out["results"].to<JsonArray>();
  auto write = [&](int slot, const char* field, uint16_t reg, long value, long lo, long hi) {
    JsonObject r = results.add<JsonObject>();
    if (slot >= 0) r["slot"] = slot;
    r["field"] = field;
    if (value < lo || value > hi) {
      r["ok"] = false;
      r["error"] = "out_of_range";
      return;
    }
    poller::WriteResult w = poller::writeRegister(reg, (uint16_t)value);
    addResult(r, w);
    audit::log("write", "tou %s slot %d reg %u = %ld, %s (%s)", field, slot + 1, reg, value,
               w.ok ? "ok" : mb::resultName(w.rc), who);
  };

  if (!in["enabled"].isNull()) write(-1, "enabled", TOU_ENABLE, in["enabled"].as<bool>() ? 0xFF : 0, 0, 0xFF);
  JsonArrayConst slots = in["slots"];
  for (size_t i = 0; i < slots.size() && i < (size_t)TOU_SLOTS; i++) {
    JsonObjectConst s = slots[i];
    if (!s["time"].isNull()) {
      long t = s["time"].as<long>();
      bool valid = t >= 0 && t <= 2359 && t % 100 <= 59;
      write(i, "time", TOU_TIME + i, valid ? t : -1, 0, 2359);
    }
    if (!s["power"].isNull()) write(i, "power", TOU_POWER + i, s["power"].as<long>(), 0, 8000);
    if (!s["voltage"].isNull()) {
      long raw = lround(s["voltage"].as<double>() * 100.0);
      write(i, "voltage", TOU_VOLT + i, raw, 3800, 6300);  // 38-63 V
    }
  }
}

// ---------------------------------------------------------------- remote (TRIX)

const char* const REMOTE_KEYS[] = {"solar_sell_enable", "limit_control", "energy_mode", "min_soc_shutdown",
                                   "max_charge_current", "max_discharge_current", "grid_charge_enable"};
const size_t REMOTE_KEY_COUNT = sizeof(REMOTE_KEYS) / sizeof(REMOTE_KEYS[0]);

bool remoteKey(const char* key) {
  for (size_t i = 0; i < REMOTE_KEY_COUNT; i++)
    if (strcmp(key, REMOTE_KEYS[i]) == 0) return true;
  return false;
}

namespace {

const Def* findDef(const char* key) {
  for (size_t i = 0; i < DEF_COUNT; i++)
    if (strcmp(DEFS[i].key, key) == 0) return &DEFS[i];
  return nullptr;
}

bool toLong(JsonVariantConst v, long& out) {
  if (v.is<bool>()) out = v.as<bool>() ? 1 : 0;
  else if (v.is<long>()) out = v.as<long>();
  else return false;
  return true;
}

bool validTime(long t) { return t >= 0 && t <= 2359 && t % 100 <= 59; }

}  // namespace

void remoteGet(JsonObject out) {
  if (!deyeOnly(out)) return;
  static Words blk;
  memset(blk.ok, 0, sizeof(blk.ok));
  mb::Result r = poller::readRange(MAIN_START, MAIN_COUNT, blk.v, blk.ok);
  if (r != mb::OK) {
    out["ok"] = false;
    out["error"] = mb::resultName(r);
    return;
  }
  JsonObject v = out["values"].to<JsonObject>();
  uint16_t w;
  for (size_t i = 0; i < REMOTE_KEY_COUNT; i++) {
    const Def* d = findDef(REMOTE_KEYS[i]);
    if (d && getWord(d->reg, blk.v, blk.ok, MAIN_START, MAIN_COUNT, w)) v[d->key] = w;
  }
  // Shown so the page can say how far selling goes; never written remotely.
  if (getWord(245, blk.v, blk.ok, MAIN_START, MAIN_COUNT, w)) out["max_export_power_w"] = w;
  JsonObject tou = out["tou"].to<JsonObject>();
  if (getWord(TOU_ENABLE, blk.v, blk.ok, MAIN_START, MAIN_COUNT, w)) tou["enabled"] = w != 0;
  JsonArray slots = tou["slots"].to<JsonArray>();
  for (int i = 0; i < TOU_SLOTS; i++) {
    JsonArray s = slots.add<JsonArray>();  // [time HHMM, power W, battery V]
    uint16_t t = 0, p = 0, b = 0;
    getWord(TOU_TIME + i, blk.v, blk.ok, MAIN_START, MAIN_COUNT, t);
    getWord(TOU_POWER + i, blk.v, blk.ok, MAIN_START, MAIN_COUNT, p);
    getWord(TOU_VOLT + i, blk.v, blk.ok, MAIN_START, MAIN_COUNT, b);
    s.add(t);
    s.add(p);
    s.add(b / 100.0);
  }
}

bool remoteSet(JsonObjectConst in, JsonObject out) {
  if (!deyeOnly(out)) return false;
  struct Op {
    uint16_t reg;
    long value;
    char name[24];
  };
  Op ops[REMOTE_KEY_COUNT + 1 + TOU_SLOTS * 3];
  size_t n = 0;
  auto reject = [&](const char* key, const char* why) {
    out["ok"] = false;
    out["error"] = why;
    out["key"] = key;
    return false;
  };

  // 1. check everything first, so a bad command changes nothing
  for (JsonPairConst kv : in) {
    const char* k = kv.key().c_str();
    if (!strcmp(k, "id") || !strcmp(k, "action") || !strcmp(k, "tou")) continue;
    if (!remoteKey(k)) return reject(k, "not_allowed");
    const Def* d = findDef(k);
    long v;
    if (!d || !toLong(kv.value(), v)) return reject(k, "wrong_type");
    if (v < d->min || v > d->max) return reject(k, "out_of_range");
    ops[n].reg = d->reg;
    ops[n].value = v;
    snprintf(ops[n].name, sizeof(ops[n].name), "%s", k);
    n++;
  }
  JsonVariantConst tou = in["tou"];
  if (!tou.isNull()) {
    if (!tou.is<JsonObjectConst>()) return reject("tou", "wrong_type");
    if (!tou["enabled"].isNull()) {
      ops[n].reg = TOU_ENABLE;
      ops[n].value = tou["enabled"].as<bool>() ? 0xFF : 0;
      snprintf(ops[n].name, sizeof(ops[n].name), "tou.enabled");
      n++;
    }
    JsonArrayConst slots = tou["slots"];
    if (!tou["slots"].isNull() && (!tou["slots"].is<JsonArrayConst>() || slots.size() > (size_t)TOU_SLOTS))
      return reject("tou.slots", "wrong_type");
    for (size_t i = 0; i < slots.size(); i++) {
      JsonArrayConst s = slots[i];
      if (slots[i].isNull()) continue;  // slot left as it is
      if (!slots[i].is<JsonArrayConst>() || s.size() != 3) return reject("tou.slots", "wrong_type");
      long t, p;
      if (!toLong(s[0], t) || !validTime(t)) return reject("tou.time", "out_of_range");
      if (!toLong(s[1], p) || p < 0 || p > 8000) return reject("tou.power", "out_of_range");
      if (!s[2].is<double>() && !s[2].is<long>()) return reject("tou.voltage", "wrong_type");
      long b = lround(s[2].as<double>() * 100.0);
      if (b < 3800 || b > 6300) return reject("tou.voltage", "out_of_range");
      uint16_t regs[3] = {(uint16_t)(TOU_TIME + i), (uint16_t)(TOU_POWER + i), (uint16_t)(TOU_VOLT + i)};
      long vals[3] = {t, p, b};
      const char* f[3] = {"time", "power", "voltage"};
      for (int j = 0; j < 3; j++) {
        ops[n].reg = regs[j];
        ops[n].value = vals[j];
        snprintf(ops[n].name, sizeof(ops[n].name), "tou.%u.%s", (unsigned)i + 1, f[j]);
        n++;
      }
    }
  }
  if (n == 0) return reject("", "nothing_to_set");

  // 2. write; stop at the first failure so the inverter is not left half
  // changed without the page knowing where it stopped
  JsonArray done = out["done"].to<JsonArray>();
  for (size_t i = 0; i < n; i++) {
    poller::WriteResult w = poller::writeRegister(ops[i].reg, (uint16_t)ops[i].value);
    audit::log("write", "%s reg %u = %ld, read back %u, %s (trix)", ops[i].name, ops[i].reg, ops[i].value, w.actual,
               w.ok ? "ok" : mb::resultName(w.rc));
    if (!w.ok) {
      out["ok"] = false;
      out["error"] = w.rc == mb::OK ? "verify_mismatch" : mb::resultName(w.rc);
      out["key"] = ops[i].name;
      return false;
    }
    done.add(ops[i].name);
  }
  out["ok"] = true;
  return true;
}

}  // namespace inverter_settings
