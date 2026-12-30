#pragma once

// Lightweight serial [BENCH] timing / heap helper.
//
// Header-only and Arduino-optional so host tests can include it without any
// firmware headers: with ARDUINO defined it uses halMicros() / Serial /
// halFreeHeap(); without it, steady_clock / std::printf and a free-heap
// of 0. The sink is injectable for tests.
//
// Usage:
//   bench::Timer timer("TxtToHtml convert");   // logs on scope exit
//   bench::logElapsed("label", elapsedUs);     // one-shot

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>

#if defined(ARDUINO)
#include <Arduino.h>
#include <HalSerial.h>
#include <HalSys.h>
#endif

namespace bench {

inline std::function<void(const char*)> sink_{};

// Microseconds since an arbitrary epoch (halMicros() on Arduino, steady_clock on host).
inline uint32_t nowUs() {
#if defined(ARDUINO)
  return halMicros();
#else
  static const auto epoch = std::chrono::steady_clock::now();
  const auto delta = std::chrono::steady_clock::now() - epoch;
  return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::microseconds>(delta).count());
#endif
}

// Free heap in bytes (0 on host builds, where there is no heap to report).
inline size_t freeHeapBytes() {
#if defined(ARDUINO) && defined(ESP32)
  return halFreeHeap();
#else
  return 0;
#endif
}

inline void setSink(std::function<void(const char*)> sink) { sink_ = std::move(sink); }

inline void emit(const char* line) {
  if (sink_) {
    sink_(line);
  }
#if defined(ARDUINO)
  else {
    HalSerial::println(line);
  }
#else
  else {
    std::printf("%s\n", line);
    std::fflush(stdout);
  }
#endif
}

// Pure formatting, unit-tested on host: "[BENCH] <label>: <us> us, freeHeap=<bytes>"
inline std::string formatElapsed(const char* label, uint32_t elapsedUs, size_t heapBefore, size_t heapAfter) {
  char buf[160];
  std::snprintf(buf, sizeof(buf), "[BENCH] %s: %u us, freeHeap=%zu->%zu", label ? label : "?", elapsedUs, heapBefore,
                heapAfter);
  return std::string(buf);
}

inline void logElapsed(const char* label, uint32_t elapsedUs, size_t heapBefore, size_t heapAfter) {
  emit(formatElapsed(label, elapsedUs, heapBefore, heapAfter).c_str());
}

inline void logElapsed(const char* label, uint32_t elapsedUs) { logElapsed(label, elapsedUs, freeHeapBytes(), freeHeapBytes()); }

class Timer {
 public:
  explicit Timer(const char* label) : label_(label ? label : "?"), startUs_(nowUs()), heapBefore_(freeHeapBytes()) {}
  ~Timer() { logElapsed(label_.c_str(), elapsedUs(), heapBefore_, freeHeapBytes()); }
  Timer(const Timer&) = delete;
  Timer& operator=(const Timer&) = delete;

  [[nodiscard]] uint32_t elapsedUs() const { return nowUs() - startUs_; }
  [[nodiscard]] uint32_t elapsedMs() const { return elapsedUs() / 1000; }

 private:
  std::string label_;
  uint32_t startUs_;
  size_t heapBefore_;
};

}  // namespace bench
