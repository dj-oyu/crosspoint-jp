#pragma once

// ArduinoCompat/Stream.h: Minimal Stream base class for Tier 6c (framework=espidf).
// Scheduled for removal in Tier 6e.

#include <cstddef>
#include <cstdint>

#include "Print.h"

class Stream : public Print {
 public:
  virtual int available() = 0;
  virtual int read() = 0;
  virtual int peek() = 0;
  virtual size_t readBytes(char* buffer, size_t length) {
    size_t count = 0;
    while (count < length) {
      const int c = read();
      if (c < 0) break;
      *buffer++ = static_cast<char>(c);
      count++;
    }
    return count;
  }
  size_t readBytes(uint8_t* buffer, size_t length) { return readBytes(reinterpret_cast<char*>(buffer), length); }
  void setTimeout(unsigned long timeoutMs) { timeoutMs_ = timeoutMs; }
  unsigned long getTimeout() const { return timeoutMs_; }

 protected:
  unsigned long timeoutMs_ = 1000;
};
