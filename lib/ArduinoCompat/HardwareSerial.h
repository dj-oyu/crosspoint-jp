#pragma once

// ArduinoCompat/HardwareSerial.h: Minimal HWCDC/Serial shim over HalSerial
// for Tier 6c (framework=espidf). Scheduled for removal in Tier 6e.

#include <HalSerial.h>

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>

#include "Stream.h"

class HWCDC : public Stream {
 public:
  void begin(unsigned long = 115200) { HalSerial::begin(); }
  void end() {}
  void setTxTimeoutMs(uint32_t) {}
  operator bool() const { return HalSerial::isConnected(); }

  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }

  size_t write(uint8_t b) override { return HalSerial::write(&b, 1); }
  size_t write(const uint8_t* buffer, size_t size) override { return HalSerial::write(buffer, size); }
  void flush() override {}
};

using HardwareSerial = HWCDC;

extern HWCDC Serial;
