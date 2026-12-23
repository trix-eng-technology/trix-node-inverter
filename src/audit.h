// Audit log: one JSON line per event in LittleFS (/audit.log, rotated to
// /audit.log.1 at 16 KB). Categories: boot, auth, write, sched, ota, config, system.
#pragma once
#include <Arduino.h>

namespace audit {

void begin();
void log(const char* category, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
// Calls fn for each chunk of the stored log, oldest first.
void read(void (*fn)(const uint8_t* data, size_t len, void* ctx), void* ctx);
size_t size();
void clear();

}  // namespace audit
