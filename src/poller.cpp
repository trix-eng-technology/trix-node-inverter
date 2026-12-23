#include "poller.h"

#include <esp_task_wdt.h>

#include "app_config.h"
#include "modbus_bus.h"

namespace poller {

namespace {

SemaphoreHandle_t _lock = nullptr;
deye::InverterData _data;
const deye::ModelProfile* _profile = &deye::defaultProfile();
deye::RegCache _cache;
bool _split[deye::RegCache::MAX_BLOCKS] = {};  // block refused as a whole: read word by word
uint32_t _rev = 0;
uint32_t _pollPeriodMs = 2000;

bool isException(mb::Result r) { return r >= mb::EX_ILLEGAL_FUNCTION && r <= mb::EX_SLAVE_FAILURE; }

void applyConfig() {
  const deye::ModelProfile* p = deye::findProfile(cfg.model);
  if (!p) p = &deye::defaultProfile();
  BusSettings s{cfg.baud, cfg.parity[0], cfg.stopbits, cfg.pin_rx, cfg.pin_tx, cfg.pin_de, cfg.de_mode,
                cfg.mb_timeout_ms};
  bus.begin(s);
  if (p != _profile) {
    xSemaphoreTake(_lock, portMAX_DELAY);
    deye::InverterData fresh;
    fresh.gen_today_kwh = _data.gen_today_kwh;
    fresh.gen_total_kwh = _data.gen_total_kwh;
    _data = fresh;
    _profile = p;
    xSemaphoreGive(_lock);
  }
  memset(_split, 0, sizeof(_split));
  _pollPeriodMs = cfg.poll_ms;
  _rev = config::revision();
}

// Reads every block of the profile into the cache. Stops early on a timeout:
// an inverter that does not answer one block will not answer the next either.
bool pollOnce(const deye::ModelProfile& p) {
  _cache.reset(p.blocks, p.block_count);
  bool allOk = true;
  for (int i = 0; i < _cache.blockCount(); i++) {
    deye::RegBlock b = _cache.block(i);
    esp_task_wdt_reset();
    if (!_split[i]) {
      mb::Result r = bus.read(cfg.modbus_id, b.start, b.count, _cache.words(i));
      if (r == mb::OK) {
        _cache.markBlock(i);
        continue;
      }
      if (!isException(r)) return false;
      Serial.printf("[poll] block %u+%u refused (%s), reading word by word\n", b.start, b.count, mb::resultName(r));
      _split[i] = true;
    }
    bool any = false;
    for (int off = 0; off < b.count; off++) {
      esp_task_wdt_reset();
      mb::Result r = bus.read(cfg.modbus_id, b.start + off, 1, &_cache.words(i)[off]);
      if (r == mb::OK) {
        _cache.markWord(i, off);
        any = true;
      } else if (r == mb::TIMEOUT) {
        return false;
      }
    }
    allOk &= any;
  }
  return allOk;
}

void task(void*) {
  esp_task_wdt_add(nullptr);
  for (;;) {
    if (_rev != config::revision()) applyConfig();
    const deye::ModelProfile& p = *_profile;

    bool ok = pollOnce(p);

    deye::InverterData work;
    xSemaphoreTake(_lock, portMAX_DELAY);
    work = _data;
    xSemaphoreGive(_lock);

    deye::decode(p, _cache, work);
    BusStats bs = bus.stats();
    work.polls++;
    if (ok) work.last_ok_ms = millis();
    else work.poll_failures++;
    work.frames_ok = bs.ok;
    work.frames_err = bs.errors;
    work.last_error = bs.last_error;

    xSemaphoreTake(_lock, portMAX_DELAY);
    // GEN energy may have been updated by the loop task meanwhile.
    work.gen_today_kwh = _data.gen_today_kwh;
    work.gen_total_kwh = _data.gen_total_kwh;
    _data = work;
    xSemaphoreGive(_lock);

    // Sleep in slices so the task watchdog (5 s) stays fed on long periods.
    uint32_t waited = 0;
    while (waited < _pollPeriodMs && _rev == config::revision()) {
      uint32_t slice = min<uint32_t>(1000, _pollPeriodMs - waited);
      vTaskDelay(pdMS_TO_TICKS(slice));
      waited += slice;
      esp_task_wdt_reset();
    }
  }
}

}  // namespace

void begin() {
  _lock = xSemaphoreCreateMutex();
  applyConfig();
  xTaskCreatePinnedToCore(task, "poller", 6144, nullptr, 2, nullptr, 1);
}

bool snapshot(deye::InverterData& out, uint32_t waitMs) {
  if (xSemaphoreTake(_lock, pdMS_TO_TICKS(waitMs)) != pdTRUE) return false;
  out = _data;
  xSemaphoreGive(_lock);
  return true;
}

const deye::ModelProfile& profile() { return *_profile; }

uint32_t ageMs() {
  deye::InverterData d;
  if (!snapshot(d) || d.last_ok_ms == 0) return UINT32_MAX;
  return millis() - d.last_ok_ms;
}

bool online() {
  uint32_t limit = max<uint32_t>(15000, 3 * (_pollPeriodMs + 1000));
  return ageMs() < limit;
}

void setGenEnergy(float today, float total) {
  xSemaphoreTake(_lock, portMAX_DELAY);
  _data.gen_today_kwh = today;
  _data.gen_total_kwh = total;
  xSemaphoreGive(_lock);
}

mb::Result readRange(uint16_t addr, uint16_t count, uint16_t* out, bool* validOut) {
  mb::Result last = mb::OK;
  bool any = false;
  for (uint16_t done = 0; done < count;) {
    uint16_t n = min<uint16_t>(mb::MAX_READ, count - done);
    mb::Result r = bus.read(cfg.modbus_id, addr + done, n, out + done);
    if (r == mb::OK) {
      if (validOut)
        for (uint16_t k = 0; k < n; k++) validOut[done + k] = true;
      any = true;
    } else if (isException(r)) {
      for (uint16_t k = 0; k < n; k++) {
        mb::Result w = bus.read(cfg.modbus_id, addr + done + k, 1, out + done + k);
        if (validOut) validOut[done + k] = w == mb::OK;
        any |= w == mb::OK;
        if (w == mb::TIMEOUT) return w;
      }
      last = r;
    } else {
      return r;
    }
    done += n;
  }
  return any ? mb::OK : last;
}

WriteResult writeRegister(uint16_t addr, uint16_t value) {
  WriteResult res{false, 0, 0};
  mb::Result r = bus.write(cfg.modbus_id, addr, &value, 1);
  res.rc = r;
  if (r != mb::OK) return res;
  vTaskDelay(pdMS_TO_TICKS(25));  // give the inverter time to latch
  r = bus.read(cfg.modbus_id, addr, 1, &res.actual);
  if (r != mb::OK) {
    res.rc = r;
    return res;
  }
  res.ok = res.actual == value;
  return res;
}

}  // namespace poller
