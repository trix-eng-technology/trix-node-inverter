// Gateway settings, kept in the chip's internal NVS (namespace "deye").
//
// WiFi, broker and TRIX credentials are not here: TrixNode owns them in its
// own namespace ("trix") and fills them from the TRIX provisioning URL.
//
// Every setting is described once in the field table (app_config.cpp), which
// drives NVS load/save, range checks, the /api/config JSON and backups.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

// Pin defaults per board, set by the env in platformio.ini.
#ifndef BOARD_PIN_RX
#define BOARD_PIN_RX 16
#define BOARD_PIN_TX 17
#define BOARD_PIN_DE 5
#endif
// BOARD_PINS_FIXED: the RS485 pins are soldered on this board, so the
// saved pin settings are ignored and the web page does not offer them.
#ifndef BOARD_LED_PIN
#define BOARD_LED_PIN -1
#endif

struct AppConfig {
  char device_name[32] = "TRIX Node Inverter";  // product name; Home Assistant ids derive from it

  // Inverter and RS485
  char model[24] = "SG04LP1";
  uint8_t modbus_id = 1;
  uint32_t baud = 9600;
  char parity[2] = "N";
  uint8_t stopbits = 1;
  int8_t pin_rx = BOARD_PIN_RX;
  int8_t pin_tx = BOARD_PIN_TX;
  int8_t pin_de = BOARD_PIN_DE;  // -1 = transceiver switches direction by itself
  uint8_t de_mode = 1;      // 0 none, 1 UART hardware RS485 (RTS), 2 GPIO toggled in software
  uint16_t poll_ms = 2000;  // pause between polls
  uint16_t mb_timeout_ms = 300;

  char tz[32] = "ICT-7";    // POSIX TZ, used for day boundaries and the schedule
  int8_t led_pin = BOARD_LED_PIN;

  // Monthly Solar Sell schedule: 0 = off, 1-31 = day of month.
  uint8_t sell_on_day = 0;
  uint8_t sell_off_day = 0;

  // Let TRIX change the allowed inverter settings (cmd inv_set). Off until
  // someone turns it on here, on the local page, with the admin password.
  bool remote_control = false;

  // Optional second broker for Home Assistant / older consumers (v2 payload).
  bool lm_enabled = false;
  char lm_host[64] = "";
  uint16_t lm_port = 1883;
  char lm_user[32] = "";
  char lm_pass[64] = "";
  char lm_topic[64] = "deye/inv01";
  uint16_t lm_interval_s = 10;
  bool lm_ha = false;

  // Password hashes: "<salt hex>$<sha256 hex>", empty = not set.
  char web_hash[84] = "";
  char admin_hash[84] = "";
};

extern AppConfig cfg;

namespace config {

void load();
void save();
void resetToDefaults();  // keeps nothing; TrixNode settings are separate

// JSON view for the web UI and backups. Secrets are never exported unless
// includeSecrets (backup file); password hashes are restored as hashes.
void toJson(JsonObject o, bool includeSecrets);
// Applies known keys, validates, saves when something changed. Messages for
// rejected keys go into errors. Returns the number of fields changed.
int fromJson(JsonObjectConst in, JsonArray errors, bool allowSecrets);

// Bumped on every change so the poller can re-open the bus.
uint32_t revision();

bool validPin(int pin);

}  // namespace config
