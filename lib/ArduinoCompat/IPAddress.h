#pragma once

// ArduinoCompat/IPAddress.h: Minimal IPv4 address shim for Tier 6c (framework=espidf).

#include <cstdint>
#include <cstdio>

#include "WString.h"

class IPAddress {
 public:
  IPAddress() = default;
  IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d) : octets_{a, b, c, d} {}
  explicit IPAddress(uint32_t raw) {
    octets_[0] = static_cast<uint8_t>(raw & 0xFF);
    octets_[1] = static_cast<uint8_t>((raw >> 8) & 0xFF);
    octets_[2] = static_cast<uint8_t>((raw >> 16) & 0xFF);
    octets_[3] = static_cast<uint8_t>((raw >> 24) & 0xFF);
  }

  uint8_t operator[](int idx) const { return (idx >= 0 && idx < 4) ? octets_[idx] : 0; }
  uint8_t& operator[](int idx) { return octets_[idx & 3]; }

  operator uint32_t() const {
    return static_cast<uint32_t>(octets_[0]) | (static_cast<uint32_t>(octets_[1]) << 8) |
           (static_cast<uint32_t>(octets_[2]) << 16) | (static_cast<uint32_t>(octets_[3]) << 24);
  }

  bool operator==(const IPAddress& other) const {
    return octets_[0] == other.octets_[0] && octets_[1] == other.octets_[1] && octets_[2] == other.octets_[2] &&
           octets_[3] == other.octets_[3];
  }
  bool operator!=(const IPAddress& other) const { return !(*this == other); }

  String toString() const {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u", octets_[0], octets_[1], octets_[2], octets_[3]);
    return String(buf);
  }

  bool fromString(const char* address) {
    if (!address) return false;
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (std::sscanf(address, "%u.%u.%u.%u", &a, &b, &c, &d) != 4) return false;
    if (a > 255 || b > 255 || c > 255 || d > 255) return false;
    octets_[0] = static_cast<uint8_t>(a);
    octets_[1] = static_cast<uint8_t>(b);
    octets_[2] = static_cast<uint8_t>(c);
    octets_[3] = static_cast<uint8_t>(d);
    return true;
  }

 private:
  uint8_t octets_[4] = {0, 0, 0, 0};
};
