#include "energy.h"

#include <Arduino.h>
#include <Preferences.h>
#include <time.h>

#include "poller.h"

namespace energy {

namespace {

// ---------------------------------------------------------------- history
// One fixed-size blob, ring buffers. Per-period energy = lifetime counter now
// minus the counter at the period start, which survives the inverter's own
// midnight reset and gateway reboots.

const char* HIST_NS = "esphist";
const char* HIST_KEY = "blob";
const uint32_t HIST_MAGIC = 0x48495333UL;  // "HIS3"
const int HIST_DAYS = 30;
const int HIST_HOURS = 24;

struct DayRec {
  uint32_t ymd;  // YYYYMMDD
  float solar, load, imp, exp, batt;  // batt = charge - discharge
};
struct HourRec {
  uint32_t epoch;  // hour start, unix
  float solar, load, imp, exp, batt;
};
struct Totals {
  float solar, load, imp, exp, bchg, bdis;
};
struct HistoryStore {
  uint32_t magic;
  int16_t dayCount, dayHead, hourCount, hourHead;
  uint32_t lastYmd;
  int16_t lastHour;
  Totals baseDay, baseHour;
  DayRec day[HIST_DAYS];
  HourRec hour[HIST_HOURS];
};

HistoryStore hist;
SemaphoreHandle_t histLock = nullptr;

void saveHistory() {
  Preferences p;
  if (p.begin(HIST_NS, false)) {
    p.putBytes(HIST_KEY, &hist, sizeof(hist));
    p.end();
  }
}

void loadHistory() {
  bool ok = false;
  Preferences p;
  if (p.begin(HIST_NS, true)) {
    ok = p.getBytesLength(HIST_KEY) == sizeof(hist) && p.getBytes(HIST_KEY, &hist, sizeof(hist)) == sizeof(hist) &&
         hist.magic == HIST_MAGIC;
    p.end();
  }
  if (!ok) {
    memset(&hist, 0, sizeof(hist));
    hist.magic = HIST_MAGIC;
    hist.lastHour = -1;
  }
}

uint32_t ymdOf(const tm& t) { return (uint32_t)(t.tm_year + 1900) * 10000u + (t.tm_mon + 1) * 100u + t.tm_mday; }

float delta(float now, float base) {
  float d = now - base;
  return (d < 0 || d > 100000.0f) ? 0.0f : d;  // counter reset or garbage
}

void historyTick(const Totals& t, const tm& lt) {
  uint32_t ymd = ymdOf(lt);
  int hr = lt.tm_hour;
  xSemaphoreTake(histLock, portMAX_DELAY);
  if (hist.lastYmd == 0) {  // first valid sample: seed, no record
    hist.baseDay = hist.baseHour = t;
    hist.lastYmd = ymd;
    hist.lastHour = hr;
    xSemaphoreGive(histLock);
    saveHistory();
    return;
  }
  bool dirty = false;
  if (hr != hist.lastHour || ymd != hist.lastYmd) {
    HourRec& r = hist.hour[hist.hourHead];
    const Totals& b = hist.baseHour;
    time_t now = time(nullptr);
    r.epoch = (uint32_t)(now - now % 3600 - 3600);  // the hour that just ended
    r.solar = delta(t.solar, b.solar);
    r.load = delta(t.load, b.load);
    r.imp = delta(t.imp, b.imp);
    r.exp = delta(t.exp, b.exp);
    r.batt = delta(t.bchg, b.bchg) - delta(t.bdis, b.bdis);
    hist.hourHead = (hist.hourHead + 1) % HIST_HOURS;
    if (hist.hourCount < HIST_HOURS) hist.hourCount++;
    hist.baseHour = t;
    hist.lastHour = hr;
    dirty = true;
  }
  if (ymd != hist.lastYmd) {
    DayRec& r = hist.day[hist.dayHead];
    const Totals& b = hist.baseDay;
    r.ymd = hist.lastYmd;
    r.solar = delta(t.solar, b.solar);
    r.load = delta(t.load, b.load);
    r.imp = delta(t.imp, b.imp);
    r.exp = delta(t.exp, b.exp);
    r.batt = delta(t.bchg, b.bchg) - delta(t.bdis, b.bdis);
    hist.dayHead = (hist.dayHead + 1) % HIST_DAYS;
    if (hist.dayCount < HIST_DAYS) hist.dayCount++;
    hist.baseDay = t;
    hist.lastYmd = ymd;
  }
  xSemaphoreGive(histLock);
  if (dirty) saveHistory();
}

// ---------------------------------------------------------------- GEN port

const char* GEN_NS = "genergy";
const char* GEN_KEY = "blob";
const uint32_t GEN_MAGIC = 0x47454E31UL;  // "GEN1"
struct GenStore {
  uint32_t magic, ymd;
  float today, total;
};
GenStore gen = {GEN_MAGIC, 0, 0, 0};

void saveGen() {
  Preferences p;
  if (p.begin(GEN_NS, false)) {
    p.putBytes(GEN_KEY, &gen, sizeof(gen));
    p.end();
  }
}

void loadGen() {
  Preferences p;
  if (p.begin(GEN_NS, true)) {
    if (p.getBytesLength(GEN_KEY) == sizeof(gen)) p.getBytes(GEN_KEY, &gen, sizeof(gen));
    p.end();
  }
  if (gen.magic != GEN_MAGIC) gen = {GEN_MAGIC, 0, 0, 0};
}

bool localTime(tm& out) {
  time_t now = time(nullptr);
  if (now < 1700000000) return false;  // NTP not synced
  localtime_r(&now, &out);
  return true;
}

}  // namespace

void begin() {
  histLock = xSemaphoreCreateMutex();
  loadHistory();
  loadGen();
  poller::setGenEnergy(gen.today, gen.total);
  Serial.printf("[energy] history %d days %d hours, GEN today %.2f kWh\n", hist.dayCount, hist.hourCount,
                gen.today);
}

void tick() {
  static uint32_t lastGen = 0, lastSave = 0, lastHist = 0;
  uint32_t now = millis();

  // GEN integration every 5 s; a gap over 3 min (boot, inverter offline) is
  // not integrated rather than guessed.
  if (now - lastGen >= 5000) {
    float dtH = lastGen ? (now - lastGen) / 3600000.0f : 0;
    lastGen = now;
    deye::InverterData d;
    if (dtH > 0 && dtH < 0.05f && poller::online() && poller::snapshot(d) && d.gen_power_w > 0) {
      float kwh = d.gen_power_w / 1000.0f * dtH;
      gen.today += kwh;
      gen.total += kwh;
    }
    tm lt;
    if (localTime(lt)) {
      uint32_t ymd = ymdOf(lt);
      if (gen.ymd == 0) gen.ymd = ymd;
      else if (ymd != gen.ymd) {
        gen.today = 0;
        gen.ymd = ymd;
        saveGen();
      }
    }
    poller::setGenEnergy(gen.today, gen.total);
    if (now - lastSave > 60000) {
      lastSave = now;
      saveGen();
    }
  }

  if (now - lastHist >= 60000) {
    lastHist = now;
    tm lt;
    deye::InverterData d;
    if (!localTime(lt) || !poller::online() || !poller::snapshot(d)) return;
    // Not until the inverter has reported real lifetime counters.
    if (d.pv_total_kwh <= 0 && d.load_total_kwh <= 0 && d.grid_buy_total <= 0 && d.grid_sell_total <= 0) return;
    Totals t{d.pv_total_kwh, d.load_total_kwh, d.grid_buy_total, d.grid_sell_total, d.batt_chg_total,
             d.batt_dis_total};
    historyTick(t, lt);
  }
}

void historyJson(JsonObject o) {
  xSemaphoreTake(histLock, portMAX_DELAY);
  JsonArray daily = o["daily"].to<JsonArray>();
  for (int i = 0; i < hist.dayCount; i++) {
    const DayRec& r = hist.day[(hist.dayHead - hist.dayCount + i + 2 * HIST_DAYS) % HIST_DAYS];
    JsonObject e = daily.add<JsonObject>();
    e["ymd"] = r.ymd;
    e["solar"] = r.solar;
    e["load"] = r.load;
    e["imp"] = r.imp;
    e["exp"] = r.exp;
    e["batt"] = r.batt;
  }
  JsonArray hourly = o["hourly"].to<JsonArray>();
  for (int i = 0; i < hist.hourCount; i++) {
    const HourRec& r = hist.hour[(hist.hourHead - hist.hourCount + i + 2 * HIST_HOURS) % HIST_HOURS];
    JsonObject e = hourly.add<JsonObject>();
    e["epoch"] = r.epoch;
    e["solar"] = r.solar;
    e["load"] = r.load;
    e["imp"] = r.imp;
    e["exp"] = r.exp;
    e["batt"] = r.batt;
  }
  xSemaphoreGive(histLock);
}

void clear() {
  xSemaphoreTake(histLock, portMAX_DELAY);
  memset(&hist, 0, sizeof(hist));
  hist.magic = HIST_MAGIC;
  hist.lastHour = -1;
  xSemaphoreGive(histLock);
  saveHistory();
  gen = {GEN_MAGIC, 0, 0, 0};
  saveGen();
  poller::setGenEnergy(0, 0);
}

}  // namespace energy
