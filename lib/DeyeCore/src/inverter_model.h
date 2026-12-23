// Inverter models, their register maps and the decoder that turns raw holding
// registers into InverterData. Portable: unit-tested on the host.
//
// One poll = a few block reads (see ModelProfile::blocks) into a RegCache, then
// decode(). A register the cache does not hold (block failed, or REG_NONE on
// this model) leaves the previous value in InverterData untouched, so one bad
// read does not blank the dashboard.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace deye {

static const uint16_t REG_NONE = 0xFFFF;

struct RegBlock {
  uint16_t start;
  uint8_t count;
};

// Holds the words of up to MAX_BLOCKS blocks from one poll. A word is valid
// when its block was read in one go or the word was read on its own after the
// block failed (fallback for inverters that refuse a gap in the range).
class RegCache {
 public:
  static const int MAX_BLOCKS = 8;
  static const int MAX_WORDS = 64;

  void reset(const RegBlock* blocks, int n);
  int blockCount() const { return _n; }
  RegBlock block(int i) const { return {_start[i], _count[i]}; }
  uint16_t* words(int i) { return _data[i]; }
  void markBlock(int i);
  void markWord(int i, int offset);

  bool get(uint16_t addr, uint16_t& out) const;

 private:
  int _n = 0;
  uint16_t _start[MAX_BLOCKS] = {};
  uint8_t _count[MAX_BLOCKS] = {};
  uint64_t _valid[MAX_BLOCKS] = {};
  uint16_t _data[MAX_BLOCKS][MAX_WORDS] = {};
};

struct RegMap {
  uint16_t run_state;
  uint16_t pv_v[3], pv_i[3], pv_p[3];
  uint16_t batt_v, batt_soc, batt_p, batt_i, batt_temp;
  uint16_t grid_v[3], grid_i[3], grid_p[3], grid_p_total, grid_freq;
  uint16_t load_v[3], load_i[3], load_p[3], load_p_total;
  uint16_t gen_input_p, gen_relay_state;
  uint16_t dc_temp, ac_temp;
  uint16_t today_pv, total_pv, today_grid_buy, total_grid_buy, today_grid_sell, total_grid_sell, today_load,
      total_load;
  uint16_t today_batt_chg, total_batt_chg, today_batt_dis, total_batt_dis;
};

enum Vendor : uint8_t { VENDOR_DEYE = 0, VENDOR_HUAWEI = 1 };

struct ModelProfile {
  const char* id;     // stored in config
  const char* label;  // shown in the UI
  uint8_t phase;      // 1 or 3
  uint8_t pv_strings;
  float load_p_scale;  // load power raw -> W (x10 on SG05LP1)
  float grid_p_scale;
  bool batt_negate;     // discharge shows negative
  uint16_t grid_p_reg;  // single-phase grid power register; REG_NONE = map's grid_p_total
  const RegMap* map;
  Vendor vendor;
  bool verified;  // checked against a real inverter
  const RegBlock* blocks;
  uint8_t block_count;
};

const ModelProfile* findProfile(const char* id);  // nullptr when unknown
const ModelProfile& defaultProfile();
int profileCount();
const ModelProfile& profileAt(int i);
// Unknown or legacy free-text model names map onto a known profile id.
const char* normaliseModelId(const char* id);

struct InverterData {
  uint16_t run_state = 0;

  float pv_v[3] = {}, pv_i[3] = {}, pv_p[3] = {};
  float pv_today_kwh = 0, pv_total_kwh = 0;

  float batt_v = 0, batt_i = 0, batt_p = 0, batt_temp = 0;
  int batt_soc = 0;
  float batt_chg_today = 0, batt_chg_total = 0;
  float batt_dis_today = 0, batt_dis_total = 0;

  float grid_v[3] = {}, grid_i[3] = {}, grid_p[3] = {};
  float grid_p_total = 0, grid_freq = 0;
  float grid_buy_today = 0, grid_buy_total = 0;
  float grid_sell_today = 0, grid_sell_total = 0;

  float load_v[3] = {}, load_i[3] = {}, load_p[3] = {};
  float load_p_total = 0, load_today_kwh = 0, load_total_kwh = 0;

  float gen_power_w = 0;
  uint8_t gen_relay = 0;
  float gen_today_kwh = 0, gen_total_kwh = 0;  // integrated by the gateway, see energy.cpp

  float dc_temp = 0, ac_temp = 0;

  // Poll health, filled by the poller.
  uint32_t last_ok_ms = 0;  // millis() of the last poll where every block answered
  uint32_t polls = 0, poll_failures = 0;
  uint32_t frames_ok = 0, frames_err = 0;
  uint8_t last_error = 0;  // mb::Result of the latest failed frame
};

// Decode whatever the cache holds into d.
void decode(const ModelProfile& p, const RegCache& c, InverterData& d);

// Totals the dashboard and both MQTT outputs derive the same way.
// production = main PV counter + GEN-port micro-inverter (integrated)
// pv_to_load = production - battery charge - export, never below zero
struct Derived {
  float pv_power_w;
  float prod_today, prod_total;
  float cons_today, cons_total;
};
Derived derive(const InverterData& d, const ModelProfile& p);

const char* runStateName(const ModelProfile& p, uint16_t state);

}  // namespace deye
