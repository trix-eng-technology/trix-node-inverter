#include "inverter_model.h"

#include <string.h>

namespace deye {

// ---------------------------------------------------------------- RegCache

void RegCache::reset(const RegBlock* blocks, int n) {
  _n = n > MAX_BLOCKS ? MAX_BLOCKS : n;
  for (int i = 0; i < _n; i++) {
    _start[i] = blocks[i].start;
    _count[i] = blocks[i].count > MAX_WORDS ? MAX_WORDS : blocks[i].count;
    _valid[i] = 0;
  }
}

void RegCache::markBlock(int i) {
  _valid[i] = _count[i] >= 64 ? ~0ULL : ((1ULL << _count[i]) - 1);
}

void RegCache::markWord(int i, int offset) { _valid[i] |= 1ULL << offset; }

bool RegCache::get(uint16_t addr, uint16_t& out) const {
  if (addr == REG_NONE) return false;
  for (int i = 0; i < _n; i++) {
    if (addr < _start[i] || addr >= _start[i] + _count[i]) continue;
    int off = addr - _start[i];
    if (!(_valid[i] & (1ULL << off))) return false;
    out = _data[i][off];
    return true;
  }
  return false;
}

// ---------------------------------------------------------------- maps

// Single-phase low-range map (SG04LP1 / SG05LP1). Source: Deye SG04LP1 Modbus
// protocol + sunsynk_modbus_deye_single_phase.docx, checked on SUN-5K-SG04LP1.
static const RegMap MAP_LOW = {
    /*run_state*/ 59,
    /*pv_v*/ {109, 111, 113},
    /*pv_i*/ {110, 112, 114},
    /*pv_p*/ {186, 187, 188},
    /*batt_v*/ 183,
    /*batt_soc*/ 184,
    /*batt_p*/ 190,
    /*batt_i*/ 191,
    /*batt_temp*/ 182,
    // Grid current 160/161 is the inverter-port current; power uses the internal
    // CT (167/168) because 169 "total grid power" reads 0 on SG05LP1.
    /*grid_v*/ {150, 151, 152},
    /*grid_i*/ {160, 161, 162},
    /*grid_p*/ {167, 168, 172},
    /*grid_p_total*/ 167,
    /*grid_freq*/ 79,
    // Load current 179-181 reads 0 on SG04LP1 firmware; current is derived as P/V.
    /*load_v*/ {157, 158, 159},
    /*load_i*/ {179, 180, 181},
    /*load_p*/ {176, 177, 178},
    /*load_p_total*/ 178,
    /*gen_input_p*/ 166,
    /*gen_relay_state*/ 195,
    /*dc_temp*/ 90,
    /*ac_temp*/ 91,
    /*today_pv*/ 108,
    /*total_pv*/ 96,
    /*today_grid_buy*/ 76,
    /*total_grid_buy*/ 78,  // 16-bit only: 79 is grid frequency
    /*today_grid_sell*/ 77,
    /*total_grid_sell*/ 81,
    /*today_load*/ 84,
    /*total_load*/ 85,
    /*today_batt_chg*/ 70,
    /*total_batt_chg*/ 72,
    /*today_batt_dis*/ 71,
    /*total_batt_dis*/ 74,
};
// Two reads cover every register above (59-114 and 150-195).
static const RegBlock BLOCKS_LOW[] = {{59, 56}, {150, 46}};

// Three-phase high-range map (SG04LP3 / SG05LP3), from kbialek deye_sg04lp3.
// Not checked on hardware; registers not yet confirmed are REG_NONE.
static const RegMap MAP_HIGH = {
    /*run_state*/ 500,
    /*pv_v*/ {676, 678, REG_NONE},
    /*pv_i*/ {677, 679, REG_NONE},
    /*pv_p*/ {672, 673, REG_NONE},
    /*batt_v*/ REG_NONE,
    /*batt_soc*/ REG_NONE,
    /*batt_p*/ REG_NONE,
    /*batt_i*/ REG_NONE,
    /*batt_temp*/ REG_NONE,
    /*grid_v*/ {598, 599, 600},
    /*grid_i*/ {630, 631, 632},
    /*grid_p*/ {633, 634, 635},
    /*grid_p_total*/ 625,
    /*grid_freq*/ REG_NONE,
    /*load_v*/ {REG_NONE, REG_NONE, REG_NONE},
    /*load_i*/ {REG_NONE, REG_NONE, REG_NONE},
    /*load_p*/ {REG_NONE, REG_NONE, REG_NONE},
    /*load_p_total*/ REG_NONE,
    /*gen_input_p*/ REG_NONE,
    /*gen_relay_state*/ REG_NONE,
    /*dc_temp*/ 540,
    /*ac_temp*/ 541,
    /*today_pv*/ 529,
    /*total_pv*/ 534,
    /*today_grid_buy*/ 520,
    /*total_grid_buy*/ 522,
    /*today_grid_sell*/ 521,
    /*total_grid_sell*/ 524,
    /*today_load*/ REG_NONE,
    /*total_load*/ REG_NONE,
    /*today_batt_chg*/ REG_NONE,
    /*total_batt_chg*/ REG_NONE,
    /*today_batt_dis*/ REG_NONE,
    /*total_batt_dis*/ REG_NONE,
};
static const RegBlock BLOCKS_HIGH[] = {{500, 42}, {598, 38}, {672, 8}};

// Huawei SUN2000-L1: addresses and gains live in decodeHuawei(); not checked
// on hardware. Source: Huawei SUN2000 Modbus Interface Definitions.
namespace hw {
static const uint16_t STATE1 = 32000;       // U16 bitfield, stored raw
static const uint16_t PV1_V = 32016;        // S16 /10
static const uint16_t PV1_I = 32017;        // S16 /100
static const uint16_t PV2_V = 32018;        // S16 /10
static const uint16_t PV2_I = 32019;        // S16 /100
static const uint16_t GRID_VA = 32069;      // U16 /10
static const uint16_t GRID_IA = 32072;      // S32 /1000
static const uint16_t ACTIVE_POWER = 32080; // S32 W
static const uint16_t GRID_FREQ = 32085;    // U16 /100
static const uint16_t INTERNAL_TEMP = 32087;// S16 /10, no -100 offset
static const uint16_t TOTAL_YIELD = 32106;  // U32 /100 kWh
static const uint16_t DAILY_YIELD = 32114;  // U32 /100 kWh
static const uint16_t BATT_TEMP = 37022;    // S16 /10
static const uint16_t METER_POWER = 37113;  // S32 W
static const uint16_t BATT_SOC = 37760;     // U16 /10 %
static const uint16_t BATT_V = 37763;       // U16 /10
static const uint16_t BATT_P = 37765;       // S32 W
}  // namespace hw
static const RegBlock BLOCKS_HUAWEI[] = {{32000, 20}, {32069, 19}, {32106, 10},
                                         {37022, 1},  {37113, 2},  {37760, 7}};

#define BLOCKS(b) b, (uint8_t)(sizeof(b) / sizeof(b[0]))

static const ModelProfile PROFILES[] = {
    // id, label, phase, strings, load scale, grid scale, batt negate, grid P reg, map, vendor, verified
    {"SG04LP1", "Deye SUN-xK-SG04LP1 (1 phase)", 1, 2, 1.0f, 1.0f, true, 169, &MAP_LOW, VENDOR_DEYE, true,
     BLOCKS(BLOCKS_LOW)},
    {"SG05LP1-EU", "Deye SUN-xK-SG05LP1-EU (1 phase)", 1, 3, 10.0f, 1.0f, true, 169, &MAP_LOW, VENDOR_DEYE, true,
     BLOCKS(BLOCKS_LOW)},
    {"SG04LP3", "Deye SUN-xK-SG04LP3 (3 phase)", 3, 2, 1.0f, 1.0f, true, REG_NONE, &MAP_HIGH, VENDOR_DEYE, false,
     BLOCKS(BLOCKS_HIGH)},
    {"SG05LP3", "Deye SUN-xK-SG05LP3 (3 phase)", 3, 3, 1.0f, 1.0f, true, REG_NONE, &MAP_HIGH, VENDOR_DEYE, false,
     BLOCKS(BLOCKS_HIGH)},
    {"HW-SUN2000-L1", "Huawei SUN2000-L1 (1 phase)", 1, 2, 1.0f, 1.0f, true, REG_NONE, &MAP_LOW, VENDOR_HUAWEI,
     false, BLOCKS(BLOCKS_HUAWEI)},
};
static const int PROFILE_COUNT = sizeof(PROFILES) / sizeof(PROFILES[0]);

const ModelProfile* findProfile(const char* id) {
  if (!id) return nullptr;
  for (int i = 0; i < PROFILE_COUNT; i++)
    if (strcmp(PROFILES[i].id, id) == 0) return &PROFILES[i];
  return nullptr;
}

const ModelProfile& defaultProfile() { return PROFILES[0]; }
int profileCount() { return PROFILE_COUNT; }
const ModelProfile& profileAt(int i) { return PROFILES[i]; }

const char* normaliseModelId(const char* id) {
  const ModelProfile* p = findProfile(id);
  if (p) return p->id;
  return (id && strstr(id, "LP3")) ? "SG04LP3" : "SG04LP1";
}

// ---------------------------------------------------------------- decode

namespace {

struct Reader {
  const RegCache& c;
  bool u16(uint16_t a, uint16_t& v) const { return c.get(a, v); }
  bool s16(uint16_t a, int16_t& v) const {
    uint16_t r;
    if (!c.get(a, r)) return false;
    v = (int16_t)r;
    return true;
  }
  // Deye: 32-bit values are low word first.
  bool u32le(uint16_t a, uint32_t& v) const {
    uint16_t lo, hi;
    if (a == REG_NONE || !c.get(a, lo) || !c.get(a + 1, hi)) return false;
    v = ((uint32_t)hi << 16) | lo;
    return true;
  }
  // Huawei: high word first.
  bool u32be(uint16_t a, uint32_t& v) const {
    uint16_t hi, lo;
    if (a == REG_NONE || !c.get(a, hi) || !c.get(a + 1, lo)) return false;
    v = ((uint32_t)hi << 16) | lo;
    return true;
  }
  bool s32be(uint16_t a, int32_t& v) const {
    uint32_t r;
    if (!u32be(a, r)) return false;
    v = (int32_t)r;
    return true;
  }
};

float tempDeye(int16_t raw) { return raw * 0.1f - 100.0f; }

void decodeDeye(const ModelProfile& p, const Reader& r, InverterData& d) {
  const RegMap& m = *p.map;
  uint16_t u;
  int16_t s;
  uint32_t l;

  if (r.u16(m.run_state, u)) d.run_state = u;

  for (int k = 0; k < 3; k++) {
    if (k >= p.pv_strings) {
      d.pv_v[k] = d.pv_i[k] = d.pv_p[k] = 0;
      continue;
    }
    if (r.u16(m.pv_v[k], u)) d.pv_v[k] = u * 0.1f;
    if (r.u16(m.pv_i[k], u)) d.pv_i[k] = u * 0.1f;
    if (r.u16(m.pv_p[k], u)) d.pv_p[k] = (float)u;
  }

  if (r.u16(m.batt_v, u)) d.batt_v = u * 0.01f;
  if (r.u16(m.batt_soc, u)) d.batt_soc = (int)u;
  if (r.s16(m.batt_p, s)) d.batt_p = p.batt_negate ? -(float)s : (float)s;
  if (r.s16(m.batt_i, s)) d.batt_i = (p.batt_negate ? -s : s) * 0.01f;
  if (r.s16(m.batt_temp, s)) d.batt_temp = tempDeye(s);

  uint16_t gpReg = p.grid_p_reg != REG_NONE ? p.grid_p_reg : m.grid_p_total;
  if (r.s16(gpReg, s)) d.grid_p_total = s * p.grid_p_scale;
  if (r.u16(m.grid_freq, u)) d.grid_freq = u * 0.01f;

  if (r.s16(m.dc_temp, s)) d.dc_temp = tempDeye(s);
  if (r.s16(m.ac_temp, s)) d.ac_temp = tempDeye(s);

  if (r.s16(m.gen_input_p, s)) d.gen_power_w = (float)s;
  if (r.u16(m.gen_relay_state, u)) d.gen_relay = (uint8_t)(u & 0x0F);

  if (r.u16(m.today_pv, u)) d.pv_today_kwh = u * 0.1f;
  if (r.u32le(m.total_pv, l)) d.pv_total_kwh = l * 0.1f;
  if (r.u16(m.today_grid_buy, u)) d.grid_buy_today = u * 0.1f;
  if (r.u16(m.total_grid_buy, u)) d.grid_buy_total = u * 0.1f;
  if (r.u16(m.today_grid_sell, u)) d.grid_sell_today = u * 0.1f;
  if (r.u32le(m.total_grid_sell, l)) d.grid_sell_total = l * 0.1f;
  if (r.u16(m.today_load, u)) d.load_today_kwh = u * 0.1f;
  if (r.u32le(m.total_load, l)) d.load_total_kwh = l * 0.1f;
  if (r.u16(m.today_batt_chg, u)) d.batt_chg_today = u * 0.1f;
  if (r.u32le(m.total_batt_chg, l)) d.batt_chg_total = l * 0.1f;
  if (r.u16(m.today_batt_dis, u)) d.batt_dis_today = u * 0.1f;
  if (r.u32le(m.total_batt_dis, l)) d.batt_dis_total = l * 0.1f;

  if (p.phase == 3) {
    float sum = 0;
    bool any = false;
    for (int k = 0; k < 3; k++) {
      if (r.u16(m.grid_v[k], u)) d.grid_v[k] = u * 0.1f;
      if (r.s16(m.grid_i[k], s)) d.grid_i[k] = s * 0.01f;
      if (r.s16(m.grid_p[k], s)) d.grid_p[k] = s * p.grid_p_scale;
      if (r.u16(m.load_v[k], u)) d.load_v[k] = u * 0.1f;
      if (r.s16(m.load_i[k], s)) d.load_i[k] = s * 0.01f;
      if (r.s16(m.load_p[k], s)) {
        d.load_p[k] = s * p.load_p_scale;
        sum += d.load_p[k];
        any = true;
      }
    }
    if (any) d.load_p_total = sum;
  } else {
    if (r.u16(m.grid_v[0], u)) d.grid_v[0] = u * 0.1f;
    d.grid_p[0] = d.grid_p_total;
    if (r.u16(m.load_v[0], u)) d.load_v[0] = u * 0.1f;
    if (r.s16(m.load_p_total, s)) d.load_p[0] = d.load_p_total = s * p.load_p_scale;
    // The current registers carry the wrong quantity on these models (grid 160
    // is load current on SG05LP1, load 179 reads 0), so P / V keeps every card
    // self-consistent.
    d.grid_i[0] = d.grid_v[0] > 1.0f ? d.grid_p[0] / d.grid_v[0] : 0.0f;
    d.load_i[0] = d.load_v[0] > 1.0f ? d.load_p[0] / d.load_v[0] : 0.0f;
  }
}

void decodeHuawei(const ModelProfile& p, const Reader& r, InverterData& d) {
  uint16_t u;
  int16_t s;
  uint32_t l;
  int32_t w;

  if (r.u16(hw::STATE1, u)) d.run_state = u;
  if (r.s16(hw::PV1_V, s)) d.pv_v[0] = s * 0.1f;
  if (r.s16(hw::PV1_I, s)) d.pv_i[0] = s * 0.01f;
  if (r.s16(hw::PV2_V, s)) d.pv_v[1] = s * 0.1f;
  if (r.s16(hw::PV2_I, s)) d.pv_i[1] = s * 0.01f;
  // Huawei reports total DC power only; per-string power is V x I.
  d.pv_p[0] = d.pv_v[0] * d.pv_i[0];
  d.pv_p[1] = d.pv_v[1] * d.pv_i[1];
  d.pv_v[2] = d.pv_i[2] = d.pv_p[2] = 0;

  if (r.s32be(hw::ACTIVE_POWER, w)) d.load_p[0] = d.load_p_total = (float)w;
  if (r.u16(hw::GRID_VA, u)) d.grid_v[0] = d.load_v[0] = u * 0.1f;
  if (r.s32be(hw::GRID_IA, w)) d.grid_i[0] = w * 0.001f;
  if (r.s32be(hw::METER_POWER, w)) d.grid_p[0] = d.grid_p_total = (float)w;
  if (r.u16(hw::GRID_FREQ, u)) d.grid_freq = u * 0.01f;
  d.load_i[0] = d.load_v[0] > 1.0f ? d.load_p[0] / d.load_v[0] : 0.0f;

  if (r.s16(hw::INTERNAL_TEMP, s)) d.ac_temp = s * 0.1f;
  if (r.u32be(hw::DAILY_YIELD, l)) d.pv_today_kwh = l * 0.01f;
  if (r.u32be(hw::TOTAL_YIELD, l)) d.pv_total_kwh = l * 0.01f;

  if (r.u16(hw::BATT_SOC, u)) d.batt_soc = (int)(u / 10);
  if (r.u16(hw::BATT_V, u)) d.batt_v = u * 0.1f;
  if (r.s32be(hw::BATT_P, w)) d.batt_p = p.batt_negate ? -(float)w : (float)w;
  if (r.s16(hw::BATT_TEMP, s)) d.batt_temp = s * 0.1f;
}

}  // namespace

void decode(const ModelProfile& p, const RegCache& c, InverterData& d) {
  Reader r{c};
  if (p.vendor == VENDOR_HUAWEI) decodeHuawei(p, r, d);
  else decodeDeye(p, r, d);
}

Derived derive(const InverterData& d, const ModelProfile& p) {
  Derived o;
  o.pv_power_w = 0;
  for (int k = 0; k < p.pv_strings && k < 3; k++) o.pv_power_w += d.pv_p[k];
  o.prod_today = d.pv_today_kwh + d.gen_today_kwh;
  o.prod_total = d.pv_total_kwh + d.gen_total_kwh;
  o.cons_today = o.prod_today - d.batt_chg_today - d.grid_sell_today;
  o.cons_total = o.prod_total - d.batt_chg_total - d.grid_sell_total;
  if (o.cons_today < 0) o.cons_today = 0;
  if (o.cons_total < 0) o.cons_total = 0;
  return o;
}

const char* runStateName(const ModelProfile& p, uint16_t state) {
  if (p.vendor != VENDOR_DEYE) return "raw";
  switch (state) {
    case 0: return "standby";
    case 1: return "self_check";
    case 2: return "normal";
    case 3: return "alarm";
    case 4: return "fault";
    default: return "unknown";
  }
}

}  // namespace deye
