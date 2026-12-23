#include "modbus_bus.h"

#include <driver/uart.h>

ModbusBus bus;

static const uint32_t LOCK_WAIT_MS = 1000;

void ModbusBus::begin(const BusSettings& s) {
  if (!_mutex) _mutex = xSemaphoreCreateMutex();
  xSemaphoreTake(_mutex, portMAX_DELAY);

  if (_open) _ser.end();
  _s = s;
  uint32_t mode = SERIAL_8N1;
  if (s.parity == 'E') mode = s.stopbits == 2 ? SERIAL_8E2 : SERIAL_8E1;
  else if (s.parity == 'O') mode = s.stopbits == 2 ? SERIAL_8O2 : SERIAL_8O1;
  else mode = s.stopbits == 2 ? SERIAL_8N2 : SERIAL_8N1;

  _ser.setRxBufferSize(512);
  _ser.begin(s.baud, mode, s.rx, s.tx);
  if (s.de >= 0 && s.de_mode == 1) {
    _ser.setPins(s.rx, s.tx, -1, s.de);
    if (!_ser.setMode(UART_MODE_RS485_HALF_DUPLEX)) {
      Serial.println("[modbus] hardware RS485 mode refused, using software DE");
      _s.de_mode = 2;
    }
  }
  if (s.de >= 0 && _s.de_mode == 2) {
    pinMode(s.de, OUTPUT);
    digitalWrite(s.de, LOW);
  }
  // Frames are separated by 3.5 character times of silence (11 bits each),
  // with the spec's 1.75 ms floor above 19200 baud; 4 ms covers slow slaves.
  uint32_t charUs = 11000000UL / s.baud;
  _gapUs = max<uint32_t>(4000, charUs * 4);
  _open = true;
  Serial.printf("[modbus] %lu %c%u rx=%d tx=%d de=%d mode=%u timeout=%u ms\n", (unsigned long)s.baud, s.parity,
                s.stopbits, s.rx, s.tx, s.de, _s.de_mode, s.timeout_ms);
  xSemaphoreGive(_mutex);
}

void ModbusBus::count(mb::Result r) {
  if (r == mb::OK) {
    _stats.ok++;
    return;
  }
  _stats.errors++;
  if (r == mb::TIMEOUT) _stats.timeouts++;
  _stats.last_error = r;
  _stats.last_error_ms = millis();
}

mb::Result ModbusBus::transact(uint8_t slave, const uint8_t* req, size_t reqLen, uint8_t fc, uint16_t count,
                               uint8_t* rx, size_t& rxLen) {
  rxLen = 0;
  if (!_open) return mb::BUS_BUSY;
  if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(LOCK_WAIT_MS)) != pdTRUE) return mb::BUS_BUSY;

  // Silence since the previous frame, then drop anything that arrived late.
  uint32_t idle = micros() - _lastIoUs;
  if (idle < _gapUs) delayMicroseconds(_gapUs - idle);
  while (_ser.available()) _ser.read();

  if (_s.de_mode == 2) {
    digitalWrite(_s.de, HIGH);
    delayMicroseconds(50);
  }
  _ser.write(req, reqLen);
  _ser.flush();  // returns once the UART has shifted out the last bit
  if (_s.de_mode == 2) {
    delayMicroseconds(50);
    digitalWrite(_s.de, LOW);
  }

  mb::Result r = mb::TIMEOUT;
  uint32_t start = millis();
  size_t want = mb::expectedReplyLength(rx, 0, fc, count);
  while (millis() - start < _s.timeout_ms) {
    while (_ser.available() && rxLen < mb::MAX_ADU) {
      uint8_t b = _ser.read();
      // A transceiver switching direction often leaves a stray 0x00/0xFF in
      // front of the reply; a frame always starts with the slave address.
      if (rxLen == 0 && b != slave) continue;
      rx[rxLen++] = b;
      if (rxLen == 2) want = mb::expectedReplyLength(rx, rxLen, fc, count);
    }
    if (rxLen >= want) {
      r = mb::OK;
      break;
    }
    vTaskDelay(1);  // lets the idle task run; the UART driver buffers meanwhile
  }
  _lastIoUs = micros();
  xSemaphoreGive(_mutex);
  if (r == mb::OK) rxLen = want;
  return r;
}

mb::Result ModbusBus::read(uint8_t slave, uint16_t addr, uint16_t count, uint16_t* out) {
  if (count == 0 || count > mb::MAX_READ) return mb::BAD_FRAME;
  uint8_t req[mb::MAX_ADU], rx[mb::MAX_ADU];
  size_t n = mb::buildReadHolding(req, slave, addr, count), rxLen;
  mb::Result r = transact(slave, req, n, mb::FC_READ_HOLDING, count, rx, rxLen);
  if (r == mb::OK) r = mb::parseReadHolding(rx, rxLen, slave, count, out);
  this->count(r);
  return r;
}

mb::Result ModbusBus::write(uint8_t slave, uint16_t addr, const uint16_t* values, uint16_t count) {
  uint8_t req[mb::MAX_ADU], rx[mb::MAX_ADU];
  size_t n = mb::buildWriteMultiple(req, slave, addr, values, count), rxLen;
  if (!n) return mb::BAD_FRAME;
  mb::Result r = transact(slave, req, n, mb::FC_WRITE_MULTIPLE, count, rx, rxLen);
  if (r == mb::OK) r = mb::parseWriteMultiple(rx, rxLen, slave, addr, count);
  this->count(r);
  return r;
}
