#pragma once

// HalSys: Arduino-free time / delay / heap / restart primitives (Tier 6a).
//
// Pure ESP-IDF implementations that behave identically to the Arduino-ESP32
// core (millis/micros/delay/ESP.*), so application code no longer needs
// <Arduino.h> for them and keeps building after `framework = espidf` (Tier 6c).

#include <esp_heap_caps.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstddef>
#include <cstdint>

// Milliseconds since boot (wraps at 2^32 like Arduino millis()).
inline uint32_t halMillis() { return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL); }

// Microseconds since boot (wraps at 2^32 like Arduino micros()).
inline uint32_t halMicros() { return static_cast<uint32_t>(esp_timer_get_time()); }

// Blocking delay that yields to other FreeRTOS tasks (Arduino delay() semantics).
inline void halDelayMs(uint32_t ms) {
  if (ms == 0) {
    taskYIELD();
    return;
  }
  vTaskDelay(pdMS_TO_TICKS(ms) == 0 ? 1 : pdMS_TO_TICKS(ms));
}

// Internal heap statistics (same capability mask as Arduino's ESP.get*Heap()).
inline size_t halFreeHeap() { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL); }
inline size_t halMaxAllocHeap() { return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL); }
inline size_t halMinFreeHeap() { return heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL); }
inline size_t halHeapSize() { return heap_caps_get_total_size(MALLOC_CAP_INTERNAL); }

[[noreturn]] inline void halRestart() { esp_restart(); }
