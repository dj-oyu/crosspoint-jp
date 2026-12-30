#pragma once

// ArduinoCompat/FS.h: Minimal fs::File forward-compat shim for SdFat.h
// inclusion order under Tier 6c (framework=espidf).

#include <cstdint>

#include "Stream.h"

namespace fs {
class File : public Stream {
 public:
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  size_t write(uint8_t) override { return 0; }
};
}  // namespace fs
