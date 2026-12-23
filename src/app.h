// Things main.cpp owns (the TrixNode object, deferred restarts) that the web
// API needs to reach.
#pragma once
#include <ArduinoJson.h>

namespace app {

void statusJson(JsonObject o);  // TRIX link, WiFi, system health
void scheduleReboot(uint32_t delayMs);
// Clears gateway settings, energy history, the audit log and the TRIX
// provisioning, then reboots into the setup portal. Runs from loop().
void scheduleFactoryReset();

}  // namespace app
