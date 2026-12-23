// Energy kept by the gateway itself, in NVS so it survives reboots and OTA:
//   history  30 daily + 24 hourly records (solar, load, import, export, battery)
//   GEN port the Deye has no energy counter for the GEN input (micro-inverter),
//            so its power is integrated here and reset at local midnight
#pragma once
#include <ArduinoJson.h>

namespace energy {

void begin();
void tick();  // from loop(); self-throttled
void historyJson(JsonObject o);
void clear();  // history and GEN counters

}  // namespace energy
