// Modbus RTU framing: build requests, recognise and check responses.
// Portable (no Arduino headers) so the frame logic is unit-tested on the host;
// the UART transport that moves the bytes lives in src/modbus_bus.cpp.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace mb {

enum Result : uint8_t {
  OK = 0x00,
  // Exception codes returned by the slave.
  EX_ILLEGAL_FUNCTION = 0x01,
  EX_ILLEGAL_ADDRESS = 0x02,
  EX_ILLEGAL_VALUE = 0x03,
  EX_SLAVE_FAILURE = 0x04,
  // Local errors.
  TIMEOUT = 0xE2,
  BAD_CRC = 0xE3,
  BAD_FRAME = 0xE4,
  BUS_BUSY = 0xFE,
};

const char* resultName(uint8_t r);

static const uint8_t FC_READ_HOLDING = 0x03;
static const uint8_t FC_WRITE_MULTIPLE = 0x10;
// One request never asks for more than this; Deye answers 125 but the blocks
// used here stay well under it.
static const uint16_t MAX_READ = 64;
static const size_t MAX_ADU = 5 + 2 * MAX_READ + 4;

uint16_t crc16(const uint8_t* data, size_t len);

// Each returns the request length written to out (out must hold MAX_ADU).
size_t buildReadHolding(uint8_t* out, uint8_t slave, uint16_t addr, uint16_t count);
size_t buildWriteMultiple(uint8_t* out, uint8_t slave, uint16_t addr, const uint16_t* values, uint16_t count);

// How many bytes the reply to (fc, count) needs, judged from what has arrived
// so far: an exception reply is 5 bytes, a normal one depends on the function.
size_t expectedReplyLength(const uint8_t* rx, size_t n, uint8_t fc, uint16_t count);

// Check a complete reply. Read results land in out (count words).
Result parseReadHolding(const uint8_t* rx, size_t n, uint8_t slave, uint16_t count, uint16_t* out);
Result parseWriteMultiple(const uint8_t* rx, size_t n, uint8_t slave, uint16_t addr, uint16_t count);

}  // namespace mb
