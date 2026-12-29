#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// Minimal host stand-in for the Arduino Print class (only what TxtToHtml uses).
class Print {
 public:
  virtual ~Print() = default;
  virtual size_t write(uint8_t b) = 0;
  virtual size_t write(const uint8_t* buffer, size_t size) = 0;
};
