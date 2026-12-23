#include "audit.h"

#include <ArduinoJson.h>
#include <LittleFS.h>
#include <time.h>

namespace audit {

namespace {
const size_t MAX_BYTES = 16 * 1024;
const char* FILE_NOW = "/audit.log";
const char* FILE_OLD = "/audit.log.1";
SemaphoreHandle_t lock = nullptr;
bool mounted = false;
}  // namespace

void begin() {
  lock = xSemaphoreCreateMutex();
  // label must match partitions/*.csv (the library default is "spiffs")
  mounted = LittleFS.begin(true, "/littlefs", 10, "littlefs");  // formats a blank partition on first boot
  if (!mounted) Serial.println("[audit] LittleFS mount failed, audit log off");
}

void log(const char* category, const char* fmt, ...) {
  char msg[160];
  va_list args;
  va_start(args, fmt);
  vsnprintf(msg, sizeof(msg), fmt, args);
  va_end(args);
  Serial.printf("[audit %s] %s\n", category, msg);
  if (!mounted) return;

  JsonDocument d;
  time_t now = time(nullptr);
  d["ts"] = (uint32_t)(now > 1700000000 ? now : 0);  // 0 = clock not synced yet
  d["up_s"] = millis() / 1000;
  d["cat"] = category;
  d["msg"] = msg;
  char line[256];
  size_t n = serializeJson(d, line, sizeof(line) - 1);
  line[n++] = '\n';

  xSemaphoreTake(lock, portMAX_DELAY);
  File f = LittleFS.open(FILE_NOW, "a");
  if (f && f.size() + n > MAX_BYTES) {
    f.close();
    LittleFS.remove(FILE_OLD);
    LittleFS.rename(FILE_NOW, FILE_OLD);
    f = LittleFS.open(FILE_NOW, "w");
  }
  if (f) {
    f.write((const uint8_t*)line, n);
    f.close();
  }
  xSemaphoreGive(lock);
}

void read(void (*fn)(const uint8_t*, size_t, void*), void* ctx) {
  if (!mounted) return;
  xSemaphoreTake(lock, portMAX_DELAY);
  for (const char* path : {FILE_OLD, FILE_NOW}) {
    File f = LittleFS.open(path, "r");
    if (!f) continue;
    uint8_t buf[512];
    while (f.available()) {
      size_t n = f.read(buf, sizeof(buf));
      if (!n) break;
      fn(buf, n, ctx);
    }
    f.close();
  }
  xSemaphoreGive(lock);
}

size_t size() {
  if (!mounted) return 0;
  size_t total = 0;
  xSemaphoreTake(lock, portMAX_DELAY);
  for (const char* path : {FILE_OLD, FILE_NOW}) {
    File f = LittleFS.open(path, "r");
    if (f) {
      total += f.size();
      f.close();
    }
  }
  xSemaphoreGive(lock);
  return total;
}

void clear() {
  if (!mounted) return;
  xSemaphoreTake(lock, portMAX_DELAY);
  LittleFS.remove(FILE_OLD);
  LittleFS.remove(FILE_NOW);
  xSemaphoreGive(lock);
}

}  // namespace audit
