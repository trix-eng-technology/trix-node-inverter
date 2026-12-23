// RS485 Modbus RTU master on UART1. One transaction at a time, guarded by a
// mutex, so the poll task and web requests can share the bus.
//
// Direction control (cfg.de_mode):
//   0  transceiver switches by itself (auto-direction module, no DE pin)
//   1  UART hardware RS485 half duplex: the UART drives DE/RE on its RTS pin,
//      released exactly after the last stop bit
//   2  DE/RE toggled in software around the write (fallback for odd boards)
#pragma once
#include <Arduino.h>

#include "modbus_frame.h"

struct BusSettings {
  uint32_t baud;
  char parity;
  uint8_t stopbits;
  int8_t rx, tx, de;
  uint8_t de_mode;
  uint16_t timeout_ms;
};

struct BusStats {
  uint32_t ok = 0, errors = 0, timeouts = 0;
  uint8_t last_error = 0;
  uint32_t last_error_ms = 0;
};

class ModbusBus {
 public:
  void begin(const BusSettings& s);
  mb::Result read(uint8_t slave, uint16_t addr, uint16_t count, uint16_t* out);
  mb::Result write(uint8_t slave, uint16_t addr, const uint16_t* values, uint16_t count);
  BusStats stats() const { return _stats; }

 private:
  mb::Result transact(uint8_t slave, const uint8_t* req, size_t reqLen, uint8_t fc, uint16_t count, uint8_t* rx,
                      size_t& rxLen);
  void count(mb::Result r);

  HardwareSerial& _ser = Serial1;
  SemaphoreHandle_t _mutex = nullptr;
  BusSettings _s{};
  bool _open = false;
  uint32_t _gapUs = 4000;
  uint32_t _lastIoUs = 0;
  BusStats _stats;
};

extern ModbusBus bus;
