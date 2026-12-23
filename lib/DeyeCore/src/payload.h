// JSON payloads built from InverterData. Portable: the size limits are
// unit-tested on the host.
//
//   buildTelemetry   flat TRIX telemetry (trix-node/1, keys end in their unit)
//   buildStatus      nested JSON of firmware 2.x: /api/data, the local MQTT
//                    "<topic>/status" message and its Home Assistant templates
#pragma once
#include <ArduinoJson.h>

#include "inverter_model.h"

namespace deye {

struct DeviceInfo {
  const char* name;
  const char* fw;
  const char* ip;
  uint32_t uptime_ms;
};

// What a profile can report; keys for the rest are left out of telemetry.
struct Caps {
  bool battery, load, gen, freq;
};
Caps capsOf(const ModelProfile& p);

// TrixNode sends at most 1600 bytes and TRIX keeps 64 values per message.
static const size_t TELEMETRY_MAX_BYTES = 1500;
static const size_t TELEMETRY_MAX_KEYS = 62;  // leaves room for ts and seq

void buildTelemetry(JsonObject o, const InverterData& d, const ModelProfile& p);
void buildStatus(JsonObject o, const InverterData& d, const ModelProfile& p, const DeviceInfo& info);

}  // namespace deye
