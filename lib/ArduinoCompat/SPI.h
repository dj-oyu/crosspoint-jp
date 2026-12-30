#pragma once

// ArduinoCompat/SPI.h: Minimal SPIClass/SPI shim backed by ESP-IDF spi_master
// for Tier 6c (framework=espidf). Allows freeink-sdk (FreeInkDisplay + SdFat)
// to compile cleanly without the Arduino core.

#include <driver/spi_master.h>

#include <cstddef>
#include <cstdint>

#define SPI_MODE0 0x00
#define SPI_MODE1 0x01
#define SPI_MODE2 0x02
#define SPI_MODE3 0x03

#define MSBFIRST 1
#define LSBFIRST 0

struct SPISettings {
  uint32_t clock = 4000000;
  uint8_t bitOrder = MSBFIRST;
  uint8_t dataMode = SPI_MODE0;

  SPISettings() = default;
  SPISettings(uint32_t c, uint8_t b, uint8_t m) : clock(c), bitOrder(b), dataMode(m) {}
};

class SPIClass {
 public:
  explicit SPIClass(int busNum = 0) : host_(busNum == 0 ? SPI2_HOST : SPI2_HOST) {}

  void begin(int8_t sck = -1, int8_t miso = -1, int8_t mosi = -1, int8_t ss = -1);
  void end();
  void setFrequency(uint32_t freq);
  void beginTransaction(const SPISettings& settings);
  void endTransaction();

  uint8_t transfer(uint8_t data);
  uint16_t transfer16(uint16_t data);
  void transfer(void* data, size_t size);
  void transferBytes(const uint8_t* data, uint8_t* out, uint32_t size);
  void write(uint8_t data);
  void write16(uint16_t data);
  void write32(uint32_t data);
  void writeBytes(const uint8_t* data, uint32_t size);
  void writePattern(const uint8_t* data, uint8_t size, uint32_t repeat);

 private:
  static constexpr size_t kMaxCachedDevices = 4;
  struct CachedDev {
    uint32_t freqHz = 0;
    uint8_t mode = 0xFF;
    spi_device_handle_t handle = nullptr;
  };

  spi_device_handle_t ensureDevice(uint32_t freqHz, uint8_t mode);

  spi_host_device_t host_;
  bool initialized_ = false;
  int8_t sck_ = -1;
  int8_t miso_ = -1;
  int8_t mosi_ = -1;
  int8_t ss_ = -1;
  CachedDev cache_[kMaxCachedDevices] = {};
  spi_device_handle_t dev_ = nullptr;
  uint32_t curFreq_ = 0;
  uint8_t curMode_ = 0xFF;
  uint32_t defaultFreq_ = 4000000;
};

extern SPIClass SPI;
