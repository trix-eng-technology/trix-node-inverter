// Host tests for lib/DeyeCore: pio test -e native
#include <ArduinoJson.h>
#include <string.h>
#include <unity.h>

#include "inverter_model.h"
#include "modbus_frame.h"
#include "payload.h"

using namespace deye;

void setUp() {}
void tearDown() {}

// ---------------------------------------------------------------- modbus

static void test_crc_reference_vector() {
  // Modbus spec example: 01 03 00 00 00 0A -> CRC C5 CD (low byte first)
  const uint8_t req[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x0A};
  uint16_t c = mb::crc16(req, sizeof(req));
  TEST_ASSERT_EQUAL_HEX8(0xC5, c & 0xFF);
  TEST_ASSERT_EQUAL_HEX8(0xCD, c >> 8);
}

static void test_build_read_request() {
  uint8_t out[mb::MAX_ADU];
  size_t n = mb::buildReadHolding(out, 1, 59, 56);
  TEST_ASSERT_EQUAL(8, n);
  const uint8_t head[] = {0x01, 0x03, 0x00, 0x3B, 0x00, 0x38};
  TEST_ASSERT_EQUAL_HEX8_ARRAY(head, out, 6);
  uint16_t c = mb::crc16(out, 6);
  TEST_ASSERT_EQUAL_HEX8(c & 0xFF, out[6]);
  TEST_ASSERT_EQUAL_HEX8(c >> 8, out[7]);
}

static size_t makeReadReply(uint8_t* buf, uint8_t slave, const uint16_t* words, uint16_t count) {
  buf[0] = slave;
  buf[1] = 0x03;
  buf[2] = count * 2;
  for (uint16_t i = 0; i < count; i++) {
    buf[3 + i * 2] = words[i] >> 8;
    buf[4 + i * 2] = words[i] & 0xFF;
  }
  size_t n = 3 + count * 2;
  uint16_t c = mb::crc16(buf, n);
  buf[n] = c & 0xFF;
  buf[n + 1] = c >> 8;
  return n + 2;
}

static void test_parse_read_reply() {
  const uint16_t words[] = {1317, 1358, 0xFFEB};
  uint8_t rx[mb::MAX_ADU];
  size_t n = makeReadReply(rx, 1, words, 3);
  TEST_ASSERT_EQUAL(n, mb::expectedReplyLength(rx, 2, mb::FC_READ_HOLDING, 3));
  uint16_t out[3] = {};
  TEST_ASSERT_EQUAL(mb::OK, mb::parseReadHolding(rx, n, 1, 3, out));
  TEST_ASSERT_EQUAL_HEX16_ARRAY(words, out, 3);
}

static void test_parse_rejects_bad_crc_and_wrong_slave() {
  const uint16_t words[] = {7};
  uint8_t rx[mb::MAX_ADU];
  size_t n = makeReadReply(rx, 1, words, 1);
  uint16_t out[1];
  TEST_ASSERT_EQUAL(mb::BAD_FRAME, mb::parseReadHolding(rx, n, 2, 1, out));
  rx[3] ^= 0x01;
  TEST_ASSERT_EQUAL(mb::BAD_CRC, mb::parseReadHolding(rx, n, 1, 1, out));
}

static void test_parse_exception_reply() {
  // 01 83 02 + CRC: illegal data address
  uint8_t rx[5] = {0x01, 0x83, 0x02};
  uint16_t c = mb::crc16(rx, 3);
  rx[3] = c & 0xFF;
  rx[4] = c >> 8;
  TEST_ASSERT_EQUAL(5, mb::expectedReplyLength(rx, 2, mb::FC_READ_HOLDING, 56));
  uint16_t out[56];
  TEST_ASSERT_EQUAL(mb::EX_ILLEGAL_ADDRESS, mb::parseReadHolding(rx, 5, 1, 56, out));
  TEST_ASSERT_EQUAL_STRING("illegal_data_address", mb::resultName(mb::EX_ILLEGAL_ADDRESS));
}

static void test_write_multiple_roundtrip() {
  uint8_t out[mb::MAX_ADU];
  const uint16_t v[] = {1};
  size_t n = mb::buildWriteMultiple(out, 1, 247, v, 1);
  TEST_ASSERT_EQUAL(11, n);
  const uint8_t head[] = {0x01, 0x10, 0x00, 0xF7, 0x00, 0x01, 0x02, 0x00, 0x01};
  TEST_ASSERT_EQUAL_HEX8_ARRAY(head, out, 9);
  // The slave echoes address and count.
  uint8_t rx[8] = {0x01, 0x10, 0x00, 0xF7, 0x00, 0x01};
  uint16_t c = mb::crc16(rx, 6);
  rx[6] = c & 0xFF;
  rx[7] = c >> 8;
  TEST_ASSERT_EQUAL(mb::OK, mb::parseWriteMultiple(rx, 8, 1, 247, 1));
  TEST_ASSERT_EQUAL(mb::BAD_FRAME, mb::parseWriteMultiple(rx, 8, 1, 248, 1));
}

// ---------------------------------------------------------------- cache + decode

static void fill(RegCache& c, uint16_t addr, uint16_t value) {
  for (int i = 0; i < c.blockCount(); i++) {
    RegBlock b = c.block(i);
    if (addr >= b.start && addr < b.start + b.count) {
      c.words(i)[addr - b.start] = value;
      return;
    }
  }
  TEST_FAIL_MESSAGE("register outside every block");
}

static void test_cache_validity() {
  const RegBlock blocks[] = {{100, 4}};
  RegCache c;
  c.reset(blocks, 1);
  c.words(0)[2] = 42;
  uint16_t v;
  TEST_ASSERT_FALSE(c.get(102, v));  // not marked yet
  c.markWord(0, 2);
  TEST_ASSERT_TRUE(c.get(102, v));
  TEST_ASSERT_EQUAL(42, v);
  TEST_ASSERT_FALSE(c.get(101, v));
  TEST_ASSERT_FALSE(c.get(104, v));  // past the block
  c.markBlock(0);
  TEST_ASSERT_TRUE(c.get(101, v));
  TEST_ASSERT_FALSE(c.get(REG_NONE, v));
}

static void test_every_profile_register_is_in_a_block() {
  for (int i = 0; i < profileCount(); i++) {
    const ModelProfile& p = profileAt(i);
    if (p.vendor != VENDOR_DEYE) continue;
    RegCache c;
    c.reset(p.blocks, p.block_count);
    for (int b = 0; b < c.blockCount(); b++) c.markBlock(b);
    const uint16_t* regs = (const uint16_t*)p.map;
    size_t n = sizeof(RegMap) / sizeof(uint16_t);
    for (size_t k = 0; k < n; k++) {
      if (regs[k] == REG_NONE) continue;
      uint16_t v;
      char msg[64];
      snprintf(msg, sizeof(msg), "%s register %u not covered", p.id, regs[k]);
      TEST_ASSERT_TRUE_MESSAGE(c.get(regs[k], v), msg);
    }
  }
}

// Values read from the SUN-5K-SG04LP1 at home on 2026-10-16 (no battery fitted).
static void test_decode_sg04lp1_home_sample() {
  const ModelProfile* p = findProfile("SG04LP1");
  TEST_ASSERT_NOT_NULL(p);
  RegCache c;
  c.reset(p->blocks, p->block_count);
  fill(c, 59, 2);
  fill(c, 90, 1317);
  fill(c, 91, 1358);
  fill(c, 96, 0x5678);  // total PV, low word first
  fill(c, 97, 0x0001);
  fill(c, 108, 123);
  fill(c, 109, 3204);
  fill(c, 110, 17);
  fill(c, 186, 531);
  fill(c, 150, 2304);
  fill(c, 169, 21);
  fill(c, 157, 2301);
  fill(c, 178, 460);
  fill(c, 183, 920);
  fill(c, 190, (uint16_t)-250);  // inverter reports discharge as positive
  fill(c, 182, 1250);
  for (int b = 0; b < c.blockCount(); b++) c.markBlock(b);

  InverterData d;
  decode(*p, c, d);
  TEST_ASSERT_EQUAL(2, d.run_state);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 31.7f, d.dc_temp);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 35.8f, d.ac_temp);
  TEST_ASSERT_FLOAT_WITHIN(0.1f, (0x15678) * 0.1f, d.pv_total_kwh);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 12.3f, d.pv_today_kwh);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 320.4f, d.pv_v[0]);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 531.0f, d.pv_p[0]);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 21.0f, d.grid_p_total);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 21.0f / 230.4f, d.grid_i[0]);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 460.0f, d.load_p_total);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 9.2f, d.batt_v);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 250.0f, d.batt_p);  // negated
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 25.0f, d.batt_temp);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, d.pv_p[2]);  // SG04LP1 has two strings
}

static void test_decode_sg05lp1_load_scale_and_three_strings() {
  const ModelProfile* p = findProfile("SG05LP1-EU");
  RegCache c;
  c.reset(p->blocks, p->block_count);
  fill(c, 178, 46);  // 10 W units on SG05LP1
  fill(c, 188, 300);
  for (int b = 0; b < c.blockCount(); b++) c.markBlock(b);
  InverterData d;
  decode(*p, c, d);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 460.0f, d.load_p_total);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 300.0f, d.pv_p[2]);
}

static void test_failed_block_keeps_previous_values() {
  const ModelProfile* p = findProfile("SG04LP1");
  RegCache c;
  c.reset(p->blocks, p->block_count);
  fill(c, 186, 531);
  c.markBlock(1);  // only 150-195 answered
  InverterData d;
  d.pv_today_kwh = 4.2f;
  d.dc_temp = 30.0f;
  decode(*p, c, d);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 531.0f, d.pv_p[0]);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 4.2f, d.pv_today_kwh);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 30.0f, d.dc_temp);
}

static void test_derive_never_negative() {
  InverterData d;
  d.pv_today_kwh = 1.0f;
  d.batt_chg_today = 2.0f;
  Derived x = derive(d, defaultProfile());
  TEST_ASSERT_EQUAL_FLOAT(0.0f, x.cons_today);
  d.gen_today_kwh = 3.0f;
  x = derive(d, defaultProfile());
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 4.0f, x.prod_today);
  TEST_ASSERT_FLOAT_WITHIN(0.001f, 2.0f, x.cons_today);
}

static void test_normalise_model_id() {
  TEST_ASSERT_EQUAL_STRING("SG05LP1-EU", normaliseModelId("SG05LP1-EU"));
  TEST_ASSERT_EQUAL_STRING("SG04LP3", normaliseModelId("SUN-12K-SG04LP3-EU"));
  TEST_ASSERT_EQUAL_STRING("SG04LP1", normaliseModelId(""));
  TEST_ASSERT_EQUAL_STRING("SG04LP1", normaliseModelId(nullptr));
}

// ---------------------------------------------------------------- payload

// Same rule as TRIX METRIC_KEY_RE: ^[a-z][a-z0-9_]{0,47}$
static bool validMetricKey(const char* k) {
  size_t n = strlen(k);
  if (n < 1 || n > 48 || !(k[0] >= 'a' && k[0] <= 'z')) return false;
  for (size_t i = 1; i < n; i++) {
    char ch = k[i];
    if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')) return false;
  }
  return true;
}

static void fillWorstCase(InverterData& d) {
  for (int k = 0; k < 3; k++) {
    d.pv_v[k] = 555.5f;
    d.pv_i[k] = 25.5f;
    d.pv_p[k] = 12345.0f;
    d.grid_v[k] = d.load_v[k] = 255.5f;
    d.grid_i[k] = d.load_i[k] = -55.55f;
    d.grid_p[k] = d.load_p[k] = -12345.0f;
  }
  d.pv_today_kwh = d.pv_total_kwh = 99999.9f;
  d.batt_v = 55.55f;
  d.batt_i = -185.55f;
  d.batt_p = -12345.0f;
  d.batt_soc = 100;
  d.batt_temp = -10.5f;
  d.batt_chg_today = d.batt_chg_total = d.batt_dis_today = d.batt_dis_total = 99999.9f;
  d.grid_p_total = d.load_p_total = d.gen_power_w = -12345.0f;
  d.grid_freq = 50.01f;
  d.grid_buy_today = d.grid_buy_total = d.grid_sell_today = d.grid_sell_total = 99999.9f;
  d.load_today_kwh = d.load_total_kwh = 99999.9f;
  d.gen_today_kwh = d.gen_total_kwh = 9999.99f;
  d.dc_temp = d.ac_temp = 105.5f;
  d.run_state = 4;
}

static void test_telemetry_fits_trix_limits_for_every_model() {
  InverterData d;
  fillWorstCase(d);
  for (int i = 0; i < profileCount(); i++) {
    const ModelProfile& p = profileAt(i);
    JsonDocument doc;
    buildTelemetry(doc.to<JsonObject>(), d, p);
    doc["ts"] = 1760600000;
    doc["seq"] = 4294967295u;
    char buf[2048];
    size_t n = serializeJson(doc, buf, sizeof(buf));
    char msg[96];
    snprintf(msg, sizeof(msg), "%s telemetry %u bytes, %u keys", p.id, (unsigned)n, (unsigned)doc.size());
    TEST_MESSAGE(msg);
    TEST_ASSERT_TRUE_MESSAGE(n <= TELEMETRY_MAX_BYTES, msg);
    TEST_ASSERT_TRUE_MESSAGE(doc.size() <= TELEMETRY_MAX_KEYS + 2, msg);
    for (JsonPair kv : doc.as<JsonObject>()) {
      TEST_ASSERT_TRUE_MESSAGE(validMetricKey(kv.key().c_str()), kv.key().c_str());
      TEST_ASSERT_TRUE_MESSAGE(kv.value().is<double>() || kv.value().is<long>() || kv.value().is<bool>(),
                               kv.key().c_str());
    }
  }
}

static void test_telemetry_rounds_values() {
  InverterData d;
  d.grid_v[0] = 0.1f * 2304;  // 230.40001 as float
  JsonDocument doc;
  buildTelemetry(doc.to<JsonObject>(), d, defaultProfile());
  char buf[2048];
  serializeJson(doc, buf, sizeof(buf));
  TEST_ASSERT_NOT_NULL(strstr(buf, "\"grid_l1_v\":230.4,"));
  TEST_ASSERT_NULL(strstr(buf, "grid_l1_w"));  // single phase: same as grid_power_w
}

static void test_status_keeps_v2_shape() {
  InverterData d;
  d.pv_p[0] = 531;
  d.grid_freq = 50.0f;
  DeviceInfo info{"Deye", "3.0.0", "192.168.1.2", 1234};
  JsonDocument doc;
  buildStatus(doc.to<JsonObject>(), d, defaultProfile(), info);
  // Paths used by the Home Assistant templates and SolarWeb/CYD consumers.
  TEST_ASSERT_EQUAL(531, doc["pv"]["s1"]["p"].as<int>());
  TEST_ASSERT_TRUE(doc["pv"]["s3"].isNull());
  TEST_ASSERT_EQUAL(1, doc["grid"]["v"].size());
  TEST_ASSERT_TRUE(doc["battery"]["soc"].is<int>());
  TEST_ASSERT_TRUE(doc["system"]["mb_err"].is<unsigned>());
  TEST_ASSERT_EQUAL_FLOAT(50.0f, doc["grid"]["freq"].as<float>());
  TEST_ASSERT_TRUE(doc["load"]["p_total"].is<double>() || doc["load"]["p_total"].is<long>());
  TEST_ASSERT_TRUE(doc["gen"]["today_kwh"].is<double>() || doc["gen"]["today_kwh"].is<long>());
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_crc_reference_vector);
  RUN_TEST(test_build_read_request);
  RUN_TEST(test_parse_read_reply);
  RUN_TEST(test_parse_rejects_bad_crc_and_wrong_slave);
  RUN_TEST(test_parse_exception_reply);
  RUN_TEST(test_write_multiple_roundtrip);
  RUN_TEST(test_cache_validity);
  RUN_TEST(test_every_profile_register_is_in_a_block);
  RUN_TEST(test_decode_sg04lp1_home_sample);
  RUN_TEST(test_decode_sg05lp1_load_scale_and_three_strings);
  RUN_TEST(test_failed_block_keeps_previous_values);
  RUN_TEST(test_derive_never_negative);
  RUN_TEST(test_normalise_model_id);
  RUN_TEST(test_telemetry_fits_trix_limits_for_every_model);
  RUN_TEST(test_telemetry_rounds_values);
  RUN_TEST(test_status_keeps_v2_shape);
  return UNITY_END();
}
