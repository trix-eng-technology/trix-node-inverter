#include "auth.h"

#include <esp_random.h>
#include <mbedtls/sha256.h>

#include "app_config.h"

namespace auth {

namespace {

const int MAX_SESSIONS = 8;
const int HASH_ROUNDS = 2000;

struct Slot {
  char token[33];
  uint32_t createdS;
  uint32_t elevatedUntilS;
};
Slot slots[MAX_SESSIONS] = {};
SemaphoreHandle_t lock = nullptr;

uint8_t failures = 0;
uint32_t lockedUntilS = 0;

uint32_t nowS() { return millis() / 1000; }

void ensureLock() {
  if (!lock) lock = xSemaphoreCreateMutex();
}

void hex(const uint8_t* in, size_t n, char* out) {
  static const char* H = "0123456789abcdef";
  for (size_t i = 0; i < n; i++) {
    out[i * 2] = H[in[i] >> 4];
    out[i * 2 + 1] = H[in[i] & 15];
  }
  out[n * 2] = 0;
}

void digest(const char* saltHex, const char* password, char outHex[65]) {
  uint8_t h[32];
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  mbedtls_sha256_update(&c, (const uint8_t*)saltHex, strlen(saltHex));
  mbedtls_sha256_update(&c, (const uint8_t*)password, strlen(password));
  mbedtls_sha256_finish(&c, h);
  for (int i = 1; i < HASH_ROUNDS; i++) {
    mbedtls_sha256_starts(&c, 0);
    mbedtls_sha256_update(&c, h, sizeof(h));
    mbedtls_sha256_update(&c, (const uint8_t*)password, strlen(password));
    mbedtls_sha256_finish(&c, h);
  }
  mbedtls_sha256_free(&c);
  hex(h, sizeof(h), outHex);
}

// Constant time, so the comparison does not leak how many characters match.
bool sameText(const char* a, const char* b) {
  size_t na = strlen(a), nb = strlen(b);
  uint8_t diff = na != nb;
  for (size_t i = 0; i < na && i < nb; i++) diff |= a[i] ^ b[i];
  return diff == 0;
}

Slot* find(const String& token) {
  if (token.length() != 32) return nullptr;
  for (Slot& s : slots) {
    if (!s.token[0]) continue;
    if (nowS() - s.createdS > SESSION_TTL_S) {
      s.token[0] = 0;
      continue;
    }
    if (sameText(s.token, token.c_str())) return &s;
  }
  return nullptr;
}

}  // namespace

bool webPasswordSet() { return cfg.web_hash[0] != 0; }
bool adminPasswordSet() { return cfg.admin_hash[0] != 0; }

String hashPassword(const char* password) {
  uint8_t salt[8];
  esp_fill_random(salt, sizeof(salt));
  char saltHex[17], h[65];
  hex(salt, sizeof(salt), saltHex);
  digest(saltHex, password, h);
  return String(saltHex) + "$" + h;
}

bool checkPassword(const char* password, const char* stored) {
  const char* sep = strchr(stored, '$');
  if (!sep || sep - stored != 16 || strlen(sep + 1) != 64) return false;
  char saltHex[17];
  memcpy(saltHex, stored, 16);
  saltHex[16] = 0;
  char h[65];
  digest(saltHex, password, h);
  return sameText(h, sep + 1);
}

bool throttled() { return lockedUntilS && (int32_t)(lockedUntilS - nowS()) > 0; }

void noteFailure() {
  delay(300);  // slows a scripted guess loop on its own
  if (++failures >= 5) {
    lockedUntilS = nowS() + 60;
    failures = 0;
  }
}

void noteSuccess() { failures = 0; }

String createSession() {
  ensureLock();
  uint8_t raw[16];
  esp_fill_random(raw, sizeof(raw));
  char tok[33];
  hex(raw, sizeof(raw), tok);
  xSemaphoreTake(lock, portMAX_DELAY);
  Slot* use = &slots[0];
  for (Slot& s : slots) {
    if (!s.token[0]) {
      use = &s;
      break;
    }
    if (s.createdS < use->createdS) use = &s;  // evict the oldest
  }
  strlcpy(use->token, tok, sizeof(use->token));
  use->createdS = nowS();
  use->elevatedUntilS = 0;
  xSemaphoreGive(lock);
  return String(tok);
}

void dropSession(const String& token) {
  ensureLock();
  xSemaphoreTake(lock, portMAX_DELAY);
  if (Slot* s = find(token)) s->token[0] = 0;
  xSemaphoreGive(lock);
}

void dropAll() {
  ensureLock();
  xSemaphoreTake(lock, portMAX_DELAY);
  for (Slot& s : slots) s.token[0] = 0;
  xSemaphoreGive(lock);
}

Session check(const String& token) {
  ensureLock();
  Session r{false, false, 0};
  xSemaphoreTake(lock, portMAX_DELAY);
  if (Slot* s = find(token)) {
    r.valid = true;
    int32_t left = (int32_t)(s->elevatedUntilS - nowS());
    if (s->elevatedUntilS && left > 0) {
      r.elevated = true;
      r.elevatedLeftS = left;
    }
  }
  xSemaphoreGive(lock);
  return r;
}

bool elevate(const String& token) {
  ensureLock();
  xSemaphoreTake(lock, portMAX_DELAY);
  Slot* s = find(token);
  if (s) s->elevatedUntilS = nowS() + ELEVATE_S;
  xSemaphoreGive(lock);
  return s != nullptr;
}

void unelevate(const String& token) {
  ensureLock();
  xSemaphoreTake(lock, portMAX_DELAY);
  if (Slot* s = find(token)) s->elevatedUntilS = 0;
  xSemaphoreGive(lock);
}

}  // namespace auth
