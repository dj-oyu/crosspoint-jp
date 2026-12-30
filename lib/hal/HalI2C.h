#pragma once

// HalI2C: lightweight pure ESP-IDF i2c_master wrapper (Tier 6b-2).
// Replaces Arduino Wire.h with zero heap churn (small fixed device handle cache).

#include <cstddef>
#include <cstdint>

namespace HalI2C {

bool begin(int sdaPin, int sclPin, uint32_t freqHz = 400000, int timeoutMs = 10);
void end();
void setTimeoutMs(int timeoutMs);

bool writeReg8(uint8_t addr, uint8_t reg, uint8_t value);
bool writeBytes(uint8_t addr, const uint8_t* data, size_t len);
bool readReg(uint8_t addr, uint8_t reg, uint8_t* out, size_t len);
bool readReg8(uint8_t addr, uint8_t reg, uint8_t* outValue);
bool readReg16LE(uint8_t addr, uint8_t reg, uint16_t* outValue);

}  // namespace HalI2C
