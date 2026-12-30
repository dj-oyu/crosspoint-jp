#pragma once

// ArduinoCompat/Arduino.h: Minimal ESP-IDF-backed Arduino shim for Tier 6c
// (`framework = espidf`). Scheduled for removal/shrinking in Tier 6e.

#include <HalSys.h>
#include <driver/gpio.h>
#include <esp_random.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "HardwareSerial.h"
#include "IPAddress.h"
#include "Print.h"
#include "Stream.h"
#include "WString.h"
#include "pgmspace.h"

#define HIGH 1
#define LOW 0
#ifndef SS
#define SS 7
#endif

#define INPUT 0x01
#define OUTPUT 0x03
#define PULLUP 0x04
#define INPUT_PULLUP 0x05
#define PULLDOWN 0x08
#define INPUT_PULLDOWN 0x09

#define MSBFIRST 1
#define LSBFIRST 0

using byte = uint8_t;
using boolean = bool;
using std::abs;
using std::max;
using std::min;

#ifndef PROGMEM
#define PROGMEM
#endif
#ifndef pgm_read_byte
#define pgm_read_byte(addr) (*(const uint8_t*)(addr))
#endif
#ifndef pgm_read_word
#define pgm_read_word(addr) (*(const uint16_t*)(addr))
#endif
#ifndef pgm_read_dword
#define pgm_read_dword(addr) (*(const uint32_t*)(addr))
#endif
#ifndef PSTR
#define PSTR(s) (s)
#endif
#ifndef F
#define F(s) (s)
#endif

// Timing
inline uint32_t millis() { return halMillis(); }
inline uint32_t micros() { return halMicros(); }
inline void delay(uint32_t ms) { halDelayMs(ms); }
inline void delayMicroseconds(uint32_t us) { esp_rom_delay_us(us); }
inline void yield() { taskYIELD(); }

// GPIO
inline void pinMode(uint8_t pin, uint8_t mode) {
  const gpio_num_t g = static_cast<gpio_num_t>(pin);
  if (mode == OUTPUT) {
    gpio_set_direction(g, GPIO_MODE_INPUT_OUTPUT);
    gpio_set_pull_mode(g, GPIO_FLOATING);
  } else if (mode == INPUT_PULLUP) {
    gpio_set_direction(g, GPIO_MODE_INPUT);
    gpio_set_pull_mode(g, GPIO_PULLUP_ONLY);
  } else if (mode == INPUT_PULLDOWN) {
    gpio_set_direction(g, GPIO_MODE_INPUT);
    gpio_set_pull_mode(g, GPIO_PULLDOWN_ONLY);
  } else {
    gpio_set_direction(g, GPIO_MODE_INPUT);
    gpio_set_pull_mode(g, GPIO_FLOATING);
  }
}

inline void digitalWrite(uint8_t pin, uint8_t val) { gpio_set_level(static_cast<gpio_num_t>(pin), val ? 1 : 0); }
inline int digitalRead(uint8_t pin) { return gpio_get_level(static_cast<gpio_num_t>(pin)); }

// ADC (implemented in ArduinoCompat.cpp via esp_adc/adc_oneshot.h)
enum adc_attenuation_t { ADC_0db = 0, ADC_2_5db = 1, ADC_6db = 2, ADC_11db = 3 };
inline void analogSetAttenuation(adc_attenuation_t) {}
uint16_t analogRead(uint8_t pin);
uint32_t analogReadMilliVolts(uint8_t pin);

// GPIO interrupt compat (for FreeInkDisplay EpdBus busy-wait)
#define RISING 1
#define FALLING 2
#define CHANGE 3
#define digitalPinToInterrupt(p) (p)
void attachInterrupt(uint8_t pin, void (*isr)(void), int mode);
void detachInterrupt(uint8_t pin);

// CPU frequency helper
uint32_t getCpuFrequencyMhz();
bool setCpuFrequencyMhz(uint32_t mhz);

// Random helper
inline long random(long howbig) { return howbig <= 0 ? 0 : static_cast<long>(esp_random() % static_cast<uint32_t>(howbig)); }
inline long random(long howsmall, long howbig) {
  if (howsmall >= howbig) return howsmall;
  return howsmall + random(howbig - howsmall);
}

// Minimal ESP singleton compat for any remaining third-party reference
struct EspCompat {
  size_t getFreeHeap() const { return halFreeHeap(); }
  size_t getMaxAllocHeap() const { return halMaxAllocHeap(); }
  size_t getMinFreeHeap() const { return halMinFreeHeap(); }
  size_t getHeapSize() const { return halHeapSize(); }
  [[noreturn]] void restart() const { halRestart(); }
};
extern EspCompat ESP;
