#include "modbus_frame.h"

namespace mb {

const char* resultName(uint8_t r) {
  switch (r) {
    case OK: return "ok";
    case EX_ILLEGAL_FUNCTION: return "illegal_function";
    case EX_ILLEGAL_ADDRESS: return "illegal_data_address";
    case EX_ILLEGAL_VALUE: return "illegal_data_value";
    case EX_SLAVE_FAILURE: return "slave_device_failure";
    case TIMEOUT: return "response_timeout";
    case BAD_CRC: return "invalid_crc";
    case BAD_FRAME: return "invalid_frame";
    case BUS_BUSY: return "bus_busy";
    default: return "unknown";
  }
}

uint16_t crc16(const uint8_t* data, size_t len) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < len; i++) {
    crc ^= data[i];
    for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

static void put16(uint8_t* p, uint16_t v) {
  p[0] = v >> 8;
  p[1] = v & 0xFF;
}

static size_t appendCrc(uint8_t* frame, size_t len) {
  uint16_t c = crc16(frame, len);
  frame[len] = c & 0xFF;  // CRC goes low byte first, unlike the data words
  frame[len + 1] = c >> 8;
  return len + 2;
}

static bool crcOk(const uint8_t* rx, size_t n) {
  if (n < 4) return false;
  uint16_t c = crc16(rx, n - 2);
  return rx[n - 2] == (c & 0xFF) && rx[n - 1] == (c >> 8);
}

size_t buildReadHolding(uint8_t* out, uint8_t slave, uint16_t addr, uint16_t count) {
  out[0] = slave;
  out[1] = FC_READ_HOLDING;
  put16(out + 2, addr);
  put16(out + 4, count);
  return appendCrc(out, 6);
}

size_t buildWriteMultiple(uint8_t* out, uint8_t slave, uint16_t addr, const uint16_t* values, uint16_t count) {
  if (count == 0 || count > MAX_READ) return 0;
  out[0] = slave;
  out[1] = FC_WRITE_MULTIPLE;
  put16(out + 2, addr);
  put16(out + 4, count);
  out[6] = count * 2;
  for (uint16_t i = 0; i < count; i++) put16(out + 7 + i * 2, values[i]);
  return appendCrc(out, 7 + count * 2);
}

size_t expectedReplyLength(const uint8_t* rx, size_t n, uint8_t fc, uint16_t count) {
  if (n >= 2 && (rx[1] & 0x80)) return 5;
  if (fc == FC_READ_HOLDING) return 5 + 2 * (size_t)count;
  return 8;  // FC 0x10 echoes address and count
}

static Result checkHeader(const uint8_t* rx, size_t n, uint8_t slave, uint8_t fc) {
  if (n < 5) return BAD_FRAME;
  if (!crcOk(rx, n)) return BAD_CRC;
  if (rx[0] != slave) return BAD_FRAME;
  if (rx[1] == (fc | 0x80)) {
    uint8_t ex = rx[2];
    return (ex >= 1 && ex <= 4) ? (Result)ex : EX_SLAVE_FAILURE;
  }
  if (rx[1] != fc) return BAD_FRAME;
  return OK;
}

Result parseReadHolding(const uint8_t* rx, size_t n, uint8_t slave, uint16_t count, uint16_t* out) {
  Result r = checkHeader(rx, n, slave, FC_READ_HOLDING);
  if (r != OK) return r;
  if (rx[2] != count * 2 || n != 5 + 2 * (size_t)count) return BAD_FRAME;
  for (uint16_t i = 0; i < count; i++) out[i] = ((uint16_t)rx[3 + i * 2] << 8) | rx[4 + i * 2];
  return OK;
}

Result parseWriteMultiple(const uint8_t* rx, size_t n, uint8_t slave, uint16_t addr, uint16_t count) {
  Result r = checkHeader(rx, n, slave, FC_WRITE_MULTIPLE);
  if (r != OK) return r;
  if (n != 8) return BAD_FRAME;
  uint16_t a = ((uint16_t)rx[2] << 8) | rx[3];
  uint16_t c = ((uint16_t)rx[4] << 8) | rx[5];
  return (a == addr && c == count) ? OK : BAD_FRAME;
}

}  // namespace mb
