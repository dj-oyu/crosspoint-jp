#pragma once

// HalSerial: lightweight pure ESP-IDF USB-Serial/JTAG wrapper (Tier 6b-3).
// Replaces Arduino Serial/HWCDC/logSerial for logging and HIL CMD: I/O.

#include <cstddef>
#include <cstdint>
#include <string>

namespace HalSerial {

void begin();
bool isConnected();
size_t write(const uint8_t* data, size_t len);
size_t write(const char* str);
void println(const char* str = "");
size_t printf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
// Non-blocking line reader: returns true when a '\n'-terminated line is ready.
bool readLine(std::string& outLine);

}  // namespace HalSerial
