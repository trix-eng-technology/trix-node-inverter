#include "app_config.h"

#include <Preferences.h>
#include <sdkconfig.h>

#include "inverter_model.h"

AppConfig cfg;

namespace config {

namespace {

const char* NVS_NS = "deye";
uint32_t _revision = 1;

enum class T : uint8_t { Str, U8, U16, U32, I8, Bool };
enum Flags : uint8_t { NONE = 0, SECRET = 1 };

struct Field {
  const char* key;  // JSON name
  const char* nvs;  // NVS key, max 15 chars
  T type;
  size_t offset;
  uint16_t size;  // strings: buffer size
  int32_t min, max;
  uint8_t flags;
};

#define F_STR(k, n, fl) {#k, n, T::Str, offsetof(AppConfig, k), sizeof(AppConfig::k), 0, 0, fl}
#define F_NUM(k, n, t, lo, hi) {#k, n, t, offsetof(AppConfig, k), 0, lo, hi, NONE}

const Field FIELDS[] = {
    F_STR(device_name, "name", NONE),
    F_STR(model, "model", NONE),
    F_NUM(modbus_id, "mb_id", T::U8, 1, 247),
    F_NUM(baud, "baud", T::U32, 1200, 115200),
    F_STR(parity, "parity", NONE),
    F_NUM(stopbits, "stop", T::U8, 1, 2),
    F_NUM(pin_rx, "pin_rx", T::I8, 0, 48),
    F_NUM(pin_tx, "pin_tx", T::I8, 0, 48),
    F_NUM(pin_de, "pin_de", T::I8, -1, 48),
    F_NUM(de_mode, "de_mode", T::U8, 0, 2),
    F_NUM(poll_ms, "poll_ms", T::U16, 500, 60000),
    F_NUM(mb_timeout_ms, "mb_to", T::U16, 100, 2000),
    F_STR(tz, "tz", NONE),
    F_NUM(led_pin, "led", T::I8, -1, 48),
    F_NUM(sell_on_day, "sell_on", T::U8, 0, 31),
    F_NUM(sell_off_day, "sell_off", T::U8, 0, 31),
    F_NUM(remote_control, "remote", T::Bool, 0, 1),
    F_NUM(lm_enabled, "lm_en", T::Bool, 0, 1),
    F_STR(lm_host, "lm_host", NONE),
    F_NUM(lm_port, "lm_port", T::U16, 1, 65535),
    F_STR(lm_user, "lm_user", NONE),
    F_STR(lm_pass, "lm_pass", SECRET),
    F_STR(lm_topic, "lm_topic", NONE),
    F_NUM(lm_interval_s, "lm_int", T::U16, 1, 3600),
    F_NUM(lm_ha, "lm_ha", T::Bool, 0, 1),
    F_STR(web_hash, "web_hash", SECRET),
    F_STR(admin_hash, "admin_hash", SECRET),
};
const size_t FIELD_COUNT = sizeof(FIELDS) / sizeof(FIELDS[0]);

uint8_t* at(const Field& f) { return reinterpret_cast<uint8_t*>(&cfg) + f.offset; }

int32_t getNum(const Field& f) {
  uint8_t* p = at(f);
  switch (f.type) {
    case T::U8: return *p;
    case T::U16: return *reinterpret_cast<uint16_t*>(p);
    case T::U32: return (int32_t) * reinterpret_cast<uint32_t*>(p);
    case T::I8: return *reinterpret_cast<int8_t*>(p);
    case T::Bool: return *reinterpret_cast<bool*>(p) ? 1 : 0;
    default: return 0;
  }
}

void setNum(const Field& f, int32_t v) {
  uint8_t* p = at(f);
  switch (f.type) {
    case T::U8: *p = (uint8_t)v; break;
    case T::U16: *reinterpret_cast<uint16_t*>(p) = (uint16_t)v; break;
    case T::U32: *reinterpret_cast<uint32_t*>(p) = (uint32_t)v; break;
    case T::I8: *reinterpret_cast<int8_t*>(p) = (int8_t)v; break;
    case T::Bool: *reinterpret_cast<bool*>(p) = v != 0; break;
    default: break;
  }
}

bool printable(const char* s) {
  for (; *s; s++)
    if ((unsigned char)*s < 32 || (unsigned char)*s > 126) return false;
  return true;
}

// Checks that need more than one field or a list of allowed values. Fixes the
// value in place and says what was wrong.
void normalise(JsonArray errors) {
  const char* m = deye::normaliseModelId(cfg.model);
  if (strcmp(m, cfg.model) != 0) {
    if (!errors.isNull()) errors.add(String("model: unknown, using ") + m);
    strlcpy(cfg.model, m, sizeof(cfg.model));
  }
  static const uint32_t BAUDS[] = {1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200};
  bool baudOk = false;
  for (uint32_t b : BAUDS) baudOk |= cfg.baud == b;
  if (!baudOk) {
    if (!errors.isNull()) errors.add("baud: not a standard rate, using 9600");
    cfg.baud = 9600;
  }
  if (!strchr("NEO", cfg.parity[0]) || !cfg.parity[0]) {
    if (!errors.isNull()) errors.add("parity: use N, E or O");
    strlcpy(cfg.parity, "N", sizeof(cfg.parity));
  }
#ifdef BOARD_PINS_FIXED
  cfg.pin_rx = BOARD_PIN_RX;
  cfg.pin_tx = BOARD_PIN_TX;
  cfg.pin_de = BOARD_PIN_DE;
  if (cfg.de_mode == 0) cfg.de_mode = 1;  // the board has a DE/RE line
#endif
  if (!validPin(cfg.pin_rx) || !validPin(cfg.pin_tx) || cfg.pin_rx == cfg.pin_tx) {
    if (!errors.isNull()) errors.add("pin_rx/pin_tx: not usable on this board, using the board defaults");
    cfg.pin_rx = BOARD_PIN_RX;
    cfg.pin_tx = BOARD_PIN_TX;
  }
  if (cfg.pin_de != -1 && (!validPin(cfg.pin_de) || cfg.pin_de == cfg.pin_rx || cfg.pin_de == cfg.pin_tx)) {
    if (!errors.isNull()) errors.add("pin_de: not usable, direction pin disabled");
    cfg.pin_de = -1;
  }
  if (cfg.pin_de == -1) cfg.de_mode = 0;
  if (cfg.led_pin != -1 && !validPin(cfg.led_pin)) cfg.led_pin = -1;
  if (!cfg.device_name[0]) strlcpy(cfg.device_name, "TRIX Node Inverter", sizeof(cfg.device_name));
  if (!cfg.tz[0]) strlcpy(cfg.tz, "ICT-7", sizeof(cfg.tz));
  if (!cfg.lm_topic[0]) strlcpy(cfg.lm_topic, "deye/inv01", sizeof(cfg.lm_topic));
}

}  // namespace

#if CONFIG_IDF_TARGET_ESP32S3
// GPIOs that are safe on a plain ESP32-S3 module: not strapping (0, 3, 45,
// 46), not USB (19, 20), not SPI flash/PSRAM (26-37), not UART0 (43, 44).
bool validPin(int pin) {
  return (pin >= 1 && pin <= 18 && pin != 3) || pin == 21 || (pin >= 38 && pin <= 42) || pin == 47 ||
         pin == 48;
}
#elif defined(ARDUINO_HELTEC_WIFI_LORA_32_V2)
// Heltec WiFi LoRa 32 V2: the plain ESP32 list minus the pins wired on the
// board: SX1276 (5, 14, 18, 19, 26, 27), OLED (4, 15, 16), Vext switch (21),
// battery sense (13). 25 is the white LED.
bool validPin(int pin) {
  return pin == 17 || pin == 22 || pin == 23 || pin == 25 || pin == 32 || pin == 33;
}
#else
// Plain ESP32 (WROOM-32): not strapping (0, 2, 12, 15), not UART0 (1, 3),
// not SPI flash (6-11), not input-only (34-39, they cannot drive TX or DE).
bool validPin(int pin) {
  return pin == 4 || pin == 5 || pin == 13 || pin == 14 || (pin >= 16 && pin <= 19) ||
         (pin >= 21 && pin <= 23) || (pin >= 25 && pin <= 27) || pin == 32 || pin == 33;
}
#endif

uint32_t revision() { return _revision; }

void load() {
  Preferences p;
  if (p.begin(NVS_NS, true)) {
    for (size_t i = 0; i < FIELD_COUNT; i++) {
      const Field& f = FIELDS[i];
      if (!p.isKey(f.nvs)) continue;
      if (f.type == T::Str) {
        String v = p.getString(f.nvs, "");
        if (printable(v.c_str())) strlcpy((char*)at(f), v.c_str(), f.size);
      } else {
        int32_t v = p.getInt(f.nvs, getNum(f));
        if (v >= f.min && v <= f.max) setNum(f, v);
      }
    }
    p.end();
  }
  normalise(JsonArray());
  _revision++;
}

void save() {
  Preferences p;
  if (!p.begin(NVS_NS, false)) {
    Serial.println("[config] NVS open failed");
    return;
  }
  for (size_t i = 0; i < FIELD_COUNT; i++) {
    const Field& f = FIELDS[i];
    // Preferences skips the flash write when the value is unchanged.
    if (f.type == T::Str) p.putString(f.nvs, (const char*)at(f));
    else p.putInt(f.nvs, getNum(f));
  }
  p.end();
  _revision++;
}

void resetToDefaults() {
  Preferences p;
  if (p.begin(NVS_NS, false)) {
    p.clear();
    p.end();
  }
  cfg = AppConfig();
  _revision++;
}

void toJson(JsonObject o, bool includeSecrets) {
  for (size_t i = 0; i < FIELD_COUNT; i++) {
    const Field& f = FIELDS[i];
    if ((f.flags & SECRET) && !includeSecrets) continue;
    if (f.type == T::Str) o[f.key] = (const char*)at(f);
    else if (f.type == T::Bool) o[f.key] = getNum(f) != 0;
    else o[f.key] = getNum(f);
  }
  if (!includeSecrets) {
    o["lm_pass_set"] = cfg.lm_pass[0] != 0;
#ifdef BOARD_PINS_FIXED
    o["pins_fixed"] = true;
#endif
  }
}

int fromJson(JsonObjectConst in, JsonArray errors, bool allowSecrets) {
  int changed = 0;
  for (size_t i = 0; i < FIELD_COUNT; i++) {
    const Field& f = FIELDS[i];
    JsonVariantConst v = in[f.key];
    if (v.isNull()) continue;
    bool hash = strcmp(f.key, "web_hash") == 0 || strcmp(f.key, "admin_hash") == 0;
    if ((f.flags & SECRET) && !allowSecrets && hash) continue;  // passwords only via /api/auth
    if (f.type == T::Str) {
      const char* s = v.as<const char*>();
      if (!s) {
        errors.add(String(f.key) + ": expected text");
        continue;
      }
      // An empty secret in the settings form means "keep the stored one".
      if ((f.flags & SECRET) && !*s && !allowSecrets) continue;
      if (strlen(s) >= f.size || !printable(s)) {
        errors.add(String(f.key) + ": too long or not plain ASCII");
        continue;
      }
      if (strcmp((char*)at(f), s) != 0) {
        strlcpy((char*)at(f), s, f.size);
        changed++;
      }
    } else {
      int32_t n;
      if (v.is<bool>()) n = v.as<bool>() ? 1 : 0;
      else if (v.is<long>()) n = v.as<long>();
      else if (v.is<const char*>()) n = atol(v.as<const char*>());
      else {
        errors.add(String(f.key) + ": expected a number");
        continue;
      }
      if (n < f.min || n > f.max) {
        errors.add(String(f.key) + ": out of range " + f.min + ".." + f.max);
        continue;
      }
      if (getNum(f) != n) {
        setNum(f, n);
        changed++;
      }
    }
  }
  normalise(errors);
  if (changed) save();
  return changed;
}

}  // namespace config
