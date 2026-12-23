// Poll task: reads the active model's register blocks every cfg.poll_ms,
// decodes them and keeps the latest InverterData for everyone else.
// Also the one place that writes inverter registers (always read back).
#pragma once
#include <Arduino.h>

#include "inverter_model.h"
#include "modbus_frame.h"

namespace poller {

void begin();

// Copy of the latest data. False if the lock was busy for waitMs.
bool snapshot(deye::InverterData& out, uint32_t waitMs = 50);
const deye::ModelProfile& profile();

// Fresh data: every block answered within the last 3 poll periods (min 15 s).
bool online();
uint32_t ageMs();

// GEN-port energy is integrated by energy.cpp and merged into the data here.
void setGenEnergy(float today, float total);

// Reads blocks of any size (split into frames of at most 64 words). On an
// exception reply the block is retried word by word, so one refused address
// does not hide its neighbours. validOut (optional) marks which words came back.
mb::Result readRange(uint16_t addr, uint16_t count, uint16_t* out, bool* validOut = nullptr);

// Writes one register and reads it back. ok only when the value stuck.
struct WriteResult {
  bool ok;
  uint8_t rc;       // mb::Result of the write (or of the read-back)
  uint16_t actual;  // value read back
};
WriteResult writeRegister(uint16_t addr, uint16_t value);

}  // namespace poller
