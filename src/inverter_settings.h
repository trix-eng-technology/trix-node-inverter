// Writable inverter registers shown on the Inverter page: the settings table,
// the Time-of-Use program and a read-only reactive power monitor.
//
// Writes go through poller::writeRegister (read back after every write) and
// are only reachable from an elevated web session or the monthly schedule.
#pragma once
#include <ArduinoJson.h>

namespace inverter_settings {

static const uint16_t REG_SOLAR_SELL = 247;

void readJson(JsonObject o);  // definitions, current values, TOU, monitor
// Each applies the keys present in `in` and reports per field.
void writeSettings(JsonObjectConst in, JsonObject out, const char* who);
void writeTou(JsonObjectConst in, JsonObject out, const char* who);

// Remote control from TRIX (cmd inv_get / inv_set). Only the keys in
// REMOTE_KEYS and the TOU program are reachable; the export cap, PF/Q and any
// grid protection setting are local only. Replies are compact to fit one ack.
extern const char* const REMOTE_KEYS[];
extern const size_t REMOTE_KEY_COUNT;
bool remoteKey(const char* key);
void remoteGet(JsonObject out);
// Checks every key before writing anything; returns false (and writes
// nothing) when a key is not allowed or a value is out of range.
bool remoteSet(JsonObjectConst in, JsonObject out);

}  // namespace inverter_settings
