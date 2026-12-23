#include "payload.h"

#include <math.h>
#include <stdio.h>

namespace deye {

// Rounded to what the inverter actually resolves, as doubles so the JSON
// prints 230.4 and not 230.4000092.
static double r0(float v) { return round((double)v); }
static double r1(float v) { return round((double)v * 10.0) / 10.0; }
static double r2(float v) { return round((double)v * 100.0) / 100.0; }

Caps capsOf(const ModelProfile& p) {
  if (p.vendor == VENDOR_HUAWEI) return {true, true, false, true};
  const RegMap& m = *p.map;
  return {m.batt_v != REG_NONE, m.load_p_total != REG_NONE || m.load_p[0] != REG_NONE,
          m.gen_input_p != REG_NONE, m.grid_freq != REG_NONE};
}

void buildTelemetry(JsonObject o, const InverterData& d, const ModelProfile& p) {
  Caps c = capsOf(p);
  Derived x = derive(d, p);
  char key[24];
  int phases = p.phase == 3 ? 3 : 1;

  for (int k = 0; k < p.pv_strings && k < 3; k++) {
    snprintf(key, sizeof(key), "pv_s%d_v", k + 1);
    o[key] = r1(d.pv_v[k]);
    snprintf(key, sizeof(key), "pv_s%d_a", k + 1);
    o[key] = r1(d.pv_i[k]);
    snprintf(key, sizeof(key), "pv_s%d_w", k + 1);
    o[key] = r0(d.pv_p[k]);
  }
  o["pv_power_w"] = r0(x.pv_power_w);
  o["pv_today_kwh"] = r1(d.pv_today_kwh);
  o["pv_total_kwh"] = r1(d.pv_total_kwh);
  o["production_today_kwh"] = r2(x.prod_today);
  o["production_total_kwh"] = r1(x.prod_total);

  if (c.battery) {
    o["battery_v"] = r2(d.batt_v);
    o["battery_a"] = r2(d.batt_i);
    o["battery_w"] = r0(d.batt_p);
    o["battery_soc_pct"] = d.batt_soc;
    o["battery_temp_c"] = r1(d.batt_temp);
    o["battery_charge_today_kwh"] = r1(d.batt_chg_today);
    o["battery_discharge_today_kwh"] = r1(d.batt_dis_today);
    o["battery_charge_total_kwh"] = r1(d.batt_chg_total);
    o["battery_discharge_total_kwh"] = r1(d.batt_dis_total);
  }

  o["grid_power_w"] = r0(d.grid_p_total);
  if (c.freq) o["grid_freq_hz"] = r2(d.grid_freq);
  for (int k = 0; k < phases; k++) {
    snprintf(key, sizeof(key), "grid_l%d_v", k + 1);
    o[key] = r1(d.grid_v[k]);
    snprintf(key, sizeof(key), "grid_l%d_a", k + 1);
    o[key] = r2(d.grid_i[k]);
    if (phases == 3) {  // single phase: same as grid_power_w
      snprintf(key, sizeof(key), "grid_l%d_w", k + 1);
      o[key] = r0(d.grid_p[k]);
    }
  }
  o["grid_import_today_kwh"] = r1(d.grid_buy_today);
  o["grid_export_today_kwh"] = r1(d.grid_sell_today);
  o["grid_import_total_kwh"] = r1(d.grid_buy_total);
  o["grid_export_total_kwh"] = r1(d.grid_sell_total);

  if (c.load) {
    o["load_power_w"] = r0(d.load_p_total);
    for (int k = 0; k < phases; k++) {
      snprintf(key, sizeof(key), "load_l%d_v", k + 1);
      o[key] = r1(d.load_v[k]);
      snprintf(key, sizeof(key), "load_l%d_a", k + 1);
      o[key] = r2(d.load_i[k]);
      if (phases == 3) {
        snprintf(key, sizeof(key), "load_l%d_w", k + 1);
        o[key] = r0(d.load_p[k]);
      }
    }
    o["load_today_kwh"] = r1(d.load_today_kwh);
    o["load_total_kwh"] = r1(d.load_total_kwh);
    o["pv_to_load_today_kwh"] = r2(x.cons_today);
  }

  if (c.gen) {
    o["gen_power_w"] = r0(d.gen_power_w);
    o["gen_relay_on"] = d.gen_relay != 0;
    o["gen_today_kwh"] = r2(d.gen_today_kwh);
    o["gen_total_kwh"] = r1(d.gen_total_kwh);
  }

  if (p.vendor == VENDOR_DEYE) o["inverter_dc_temp_c"] = r1(d.dc_temp);
  o["inverter_ac_temp_c"] = r1(d.ac_temp);
  o["run_state"] = d.run_state;
}

void buildStatus(JsonObject o, const InverterData& d, const ModelProfile& p, const DeviceInfo& info) {
  Derived x = derive(d, p);
  int phases = p.phase == 3 ? 3 : 1;

  o["device"] = info.name;
  o["fw"] = info.fw;
  o["ip"] = info.ip;
  o["uptime_ms"] = info.uptime_ms;
  o["model"] = p.id;
  o["phase"] = p.phase;
  o["state"] = d.run_state;
  o["state_name"] = runStateName(p, d.run_state);

  JsonObject pv = o["pv"].to<JsonObject>();
  pv["p_total"] = r0(x.pv_power_w);
  pv["today_kwh"] = r1(d.pv_today_kwh);
  pv["total_kwh"] = r1(d.pv_total_kwh);
  pv["prod_today"] = r2(x.prod_today);
  pv["prod_total"] = r1(x.prod_total);
  pv["cons_today"] = r2(x.cons_today);
  pv["cons_total"] = r1(x.cons_total);
  for (int k = 0; k < p.pv_strings && k < 3; k++) {
    char name[4] = {'s', (char)('1' + k), 0, 0};
    JsonObject s = pv[name].to<JsonObject>();
    s["v"] = r1(d.pv_v[k]);
    s["i"] = r1(d.pv_i[k]);
    s["p"] = r0(d.pv_p[k]);
  }

  JsonObject bt = o["battery"].to<JsonObject>();
  bt["v"] = r2(d.batt_v);
  bt["i"] = r2(d.batt_i);
  bt["p"] = r0(d.batt_p);
  bt["soc"] = d.batt_soc;
  bt["temp"] = r1(d.batt_temp);
  bt["chg_today"] = r1(d.batt_chg_today);
  bt["chg_total"] = r1(d.batt_chg_total);
  bt["dis_today"] = r1(d.batt_dis_today);
  bt["dis_total"] = r1(d.batt_dis_total);

  JsonObject gd = o["grid"].to<JsonObject>();
  gd["p_total"] = r0(d.grid_p_total);
  gd["freq"] = r2(d.grid_freq);
  gd["buy_today"] = r1(d.grid_buy_today);
  gd["buy_total"] = r1(d.grid_buy_total);
  gd["sell_today"] = r1(d.grid_sell_today);
  gd["sell_total"] = r1(d.grid_sell_total);
  JsonArray gv = gd["v"].to<JsonArray>(), gi = gd["i"].to<JsonArray>(), gp = gd["p"].to<JsonArray>();
  for (int k = 0; k < phases; k++) {
    gv.add(r1(d.grid_v[k]));
    gi.add(r2(d.grid_i[k]));
    gp.add(r0(d.grid_p[k]));
  }

  JsonObject ld = o["load"].to<JsonObject>();
  ld["p_total"] = r0(d.load_p_total);
  ld["today_kwh"] = r1(d.load_today_kwh);
  ld["total_kwh"] = r1(d.load_total_kwh);
  JsonArray lv = ld["v"].to<JsonArray>(), li = ld["i"].to<JsonArray>(), lp = ld["p"].to<JsonArray>();
  for (int k = 0; k < phases; k++) {
    lv.add(r1(d.load_v[k]));
    li.add(r2(d.load_i[k]));
    lp.add(r0(d.load_p[k]));
  }

  JsonObject gn = o["gen"].to<JsonObject>();
  gn["power"] = r0(d.gen_power_w);
  gn["relay"] = d.gen_relay;
  gn["today_kwh"] = r2(d.gen_today_kwh);
  gn["total_kwh"] = r1(d.gen_total_kwh);

  JsonObject sys = o["system"].to<JsonObject>();
  sys["dc_temp"] = r1(d.dc_temp);
  sys["ac_temp"] = r1(d.ac_temp);
  sys["mb_ok"] = d.frames_ok;
  sys["mb_err"] = d.frames_err;
}

}  // namespace deye
