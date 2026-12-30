#pragma once

// ArduinoCompat/Print.h: Minimal Print base class for Tier 6c (framework=espidf).
// Scheduled for removal in Tier 6e.

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "WString.h"

#define DEC 10
#define HEX 16
#define OCT 8
#define BIN 2

class Print;
class Printable {
 public:
  virtual ~Printable() = default;
  virtual size_t printTo(Print& p) const = 0;
};

class Print {
 public:
  virtual ~Print() = default;
  virtual size_t write(uint8_t) = 0;
  virtual size_t write(const uint8_t* buffer, size_t size) {
    size_t n = 0;
    while (size--) {
      if (write(*buffer++)) {
        n++;
      } else {
        break;
      }
    }
    return n;
  }
  size_t write(const char* str) { return str ? write(reinterpret_cast<const uint8_t*>(str), std::strlen(str)) : 0; }
  size_t write(const char* buf, size_t size) { return write(reinterpret_cast<const uint8_t*>(buf), size); }
  virtual void flush() {}
  virtual int availableForWrite() { return 0; }

  size_t print(const char* s) { return write(s); }
  size_t print(const __FlashStringHelper* s) { return print(reinterpret_cast<const char*>(s)); }
  size_t print(const String& s) { return write(reinterpret_cast<const uint8_t*>(s.c_str()), s.length()); }
  size_t print(char c) { return write(static_cast<uint8_t>(c)); }
  size_t print(int v, int base = DEC) { return printBase(static_cast<long>(v), base); }
  size_t print(unsigned int v, int base = DEC) { return printBase(static_cast<unsigned long>(v), base); }
  size_t print(long v, int base = DEC) { return printBase(v, base); }
  size_t print(unsigned long v, int base = DEC) { return printBase(v, base); }
  size_t println() { return write("\r\n"); }
  size_t println(const char* s) { return print(s) + println(); }
  size_t println(const __FlashStringHelper* s) { return print(reinterpret_cast<const char*>(s)) + println(); }
  size_t println(const String& s) { return print(s) + println(); }
  size_t println(char c) { return print(c) + println(); }
  size_t println(int v, int base = DEC) { return print(v, base) + println(); }
  size_t println(unsigned int v, int base = DEC) { return print(v, base) + println(); }
  size_t println(long v, int base = DEC) { return print(v, base) + println(); }
  size_t println(unsigned long v, int base = DEC) { return print(v, base) + println(); }
  size_t print(uint8_t v, int base) { return printBase(static_cast<unsigned long>(v), base); }
  size_t println(uint8_t v, int base) { return print(v, base) + println(); }

  size_t printBase(long v, int base) {
    if (base == DEC) return print(String(v));
    if (base == HEX) return printf("%lX", v);
    if (base == OCT) return printf("%lo", v);
    return print(String(v));
  }
  size_t printBase(unsigned long v, int base) {
    if (base == DEC) return print(String(v));
    if (base == HEX) return printf("%lX", v);
    if (base == OCT) return printf("%lo", v);
    return print(String(v));
  }

  size_t printf(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
    char buf[256];
    va_list args;
    va_start(args, fmt);
    const int len = std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (len <= 0) return 0;
    const size_t n = static_cast<size_t>(len) < sizeof(buf) ? static_cast<size_t>(len) : (sizeof(buf) - 1);
    return write(reinterpret_cast<const uint8_t*>(buf), n);
  }
};
