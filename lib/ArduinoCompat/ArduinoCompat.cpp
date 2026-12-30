#include "Arduino.h"

#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_clk_tree.h>
#include <soc/rtc.h>

#include <algorithm>
#include <cstring>

#include "SPI.h"
#include "Wire.h"

HWCDC Serial;
TwoWire Wire;
SPIClass SPI(0);
EspCompat ESP;

namespace {
adc_oneshot_unit_handle_t g_adc1 = nullptr;
adc_cali_handle_t g_adcCali = nullptr;
bool g_adcCaliReady = false;
bool g_adcChanConfigured[5] = {};

bool ensureAdc1() {
  if (g_adc1) return true;
  adc_oneshot_unit_init_cfg_t initCfg = {};
  initCfg.unit_id = ADC_UNIT_1;
  initCfg.ulp_mode = ADC_ULP_MODE_DISABLE;
  if (adc_oneshot_new_unit(&initCfg, &g_adc1) != ESP_OK) {
    return false;
  }
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
  adc_cali_curve_fitting_config_t caliCfg = {};
  caliCfg.unit_id = ADC_UNIT_1;
  caliCfg.atten = ADC_ATTEN_DB_12;
  caliCfg.bitwidth = ADC_BITWIDTH_DEFAULT;
  if (adc_cali_create_scheme_curve_fitting(&caliCfg, &g_adcCali) == ESP_OK) {
    g_adcCaliReady = true;
  }
#endif
  return true;
}

bool pinToAdc1Channel(uint8_t pin, adc_channel_t& outChan) {
  // ESP32-C3: GPIO0..GPIO4 map to ADC1_CH0..ADC1_CH4.
  if (pin <= 4) {
    outChan = static_cast<adc_channel_t>(pin);
    return true;
  }
  return false;
}
}  // namespace

uint16_t analogRead(uint8_t pin) {
  adc_channel_t ch;
  if (!pinToAdc1Channel(pin, ch) || !ensureAdc1()) return 0;
  if (!g_adcChanConfigured[ch]) {
    adc_oneshot_chan_cfg_t cfg = {};
    cfg.bitwidth = ADC_BITWIDTH_DEFAULT;
    cfg.atten = ADC_ATTEN_DB_12;
    adc_oneshot_config_channel(g_adc1, ch, &cfg);
    g_adcChanConfigured[ch] = true;
  }
  int raw = 0;
  if (adc_oneshot_read(g_adc1, ch, &raw) != ESP_OK) return 0;
  return static_cast<uint16_t>(raw);
}

uint32_t analogReadMilliVolts(uint8_t pin) {
  adc_channel_t ch;
  if (!pinToAdc1Channel(pin, ch) || !ensureAdc1()) return 0;
  const int raw = static_cast<int>(analogRead(pin));
  if (g_adcCaliReady) {
    int mv = 0;
    if (adc_cali_raw_to_voltage(g_adcCali, raw, &mv) == ESP_OK) {
      return static_cast<uint32_t>(mv);
    }
  }
  // Rough linear fallback for 12-bit 0..3.1V range.
  return static_cast<uint32_t>((raw * 3100) / 4095);
}

uint32_t getCpuFrequencyMhz() {
  uint32_t freqHz = 0;
  if (esp_clk_tree_src_get_freq_hz(SOC_MOD_CLK_CPU, ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED, &freqHz) == ESP_OK) {
    return freqHz / 1000000U;
  }
  return 160;
}

bool setCpuFrequencyMhz(uint32_t mhz) {
  rtc_cpu_freq_config_t cfg;
  if (!rtc_clk_cpu_freq_mhz_to_config(mhz, &cfg)) {
    return false;
  }
  rtc_clk_cpu_freq_set_config(&cfg);
  return true;
}

void attachInterrupt(uint8_t pin, void (*isr)(void), int mode) {
  static bool isrServiceInstalled = false;
  if (!isrServiceInstalled) {
    if (gpio_install_isr_service(0) == ESP_OK || true) {
      isrServiceInstalled = true;
    }
  }
  const gpio_num_t g = static_cast<gpio_num_t>(pin);
  gpio_int_type_t type = GPIO_INTR_ANYEDGE;
  if (mode == RISING) type = GPIO_INTR_POSEDGE;
  else if (mode == FALLING) type = GPIO_INTR_NEGEDGE;
  gpio_set_intr_type(g, type);
  gpio_isr_handler_add(g, reinterpret_cast<gpio_isr_t>(isr), nullptr);
}

void detachInterrupt(uint8_t pin) {
  const gpio_num_t g = static_cast<gpio_num_t>(pin);
  gpio_isr_handler_remove(g);
  gpio_set_intr_type(g, GPIO_INTR_DISABLE);
}

// --- SPIClass backed by ESP-IDF spi_master ---

void SPIClass::begin(int8_t sck, int8_t miso, int8_t mosi, int8_t ss) {
  if (initialized_) return;
  sck_ = sck;
  miso_ = miso;
  mosi_ = mosi;
  ss_ = ss;

  spi_bus_config_t busCfg = {};
  busCfg.sclk_io_num = sck_;
  busCfg.mosi_io_num = mosi_;
  busCfg.miso_io_num = miso_;
  busCfg.quadwp_io_num = -1;
  busCfg.quadhd_io_num = -1;
  busCfg.max_transfer_sz = 4096;

  if (spi_bus_initialize(host_, &busCfg, SPI_DMA_CH_AUTO) == ESP_OK) {
    initialized_ = true;
    ensureDevice(defaultFreq_, SPI_MODE0);
  }
}

void SPIClass::end() {
  for (size_t i = 0; i < kMaxCachedDevices; ++i) {
    if (cache_[i].handle) {
      spi_bus_remove_device(cache_[i].handle);
      cache_[i].handle = nullptr;
      cache_[i].freqHz = 0;
      cache_[i].mode = 0xFF;
    }
  }
  dev_ = nullptr;
  if (initialized_) {
    spi_bus_free(host_);
    initialized_ = false;
  }
  curFreq_ = 0;
  curMode_ = 0xFF;
}

spi_device_handle_t SPIClass::ensureDevice(uint32_t freqHz, uint8_t mode) {
  if (!initialized_) return nullptr;
  if (dev_ && curFreq_ == freqHz && curMode_ == mode) {
    return dev_;
  }
  // Check fixed cache first (avoids remove_device/add_device thrashing
  // between SdFat and FreeInkDisplay sharing SPI2_HOST).
  for (size_t i = 0; i < kMaxCachedDevices; ++i) {
    if (cache_[i].handle && cache_[i].freqHz == freqHz && cache_[i].mode == mode) {
      dev_ = cache_[i].handle;
      curFreq_ = freqHz;
      curMode_ = mode;
      return dev_;
    }
  }
  // Find an empty slot, or evict slot 0.
  size_t slot = kMaxCachedDevices;
  for (size_t i = 0; i < kMaxCachedDevices; ++i) {
    if (!cache_[i].handle) {
      slot = i;
      break;
    }
  }
  if (slot == kMaxCachedDevices) {
    slot = 0;
    spi_bus_remove_device(cache_[slot].handle);
    cache_[slot].handle = nullptr;
  }
  spi_device_interface_config_t devCfg = {};
  devCfg.clock_speed_hz = static_cast<int>(freqHz);
  devCfg.mode = mode & 0x03;
  devCfg.spics_io_num = -1;  // callers drive CS manually via GPIO
  devCfg.queue_size = 1;
  spi_device_handle_t handle = nullptr;
  if (spi_bus_add_device(host_, &devCfg, &handle) != ESP_OK) {
    return nullptr;
  }
  cache_[slot].freqHz = freqHz;
  cache_[slot].mode = mode;
  cache_[slot].handle = handle;
  dev_ = handle;
  curFreq_ = freqHz;
  curMode_ = mode;
  return dev_;
}

void SPIClass::setFrequency(uint32_t freq) {
  defaultFreq_ = freq;
  ensureDevice(freq, curMode_ == 0xFF ? SPI_MODE0 : curMode_);
}

void SPIClass::beginTransaction(const SPISettings& settings) {
  spi_device_handle_t d = ensureDevice(settings.clock, settings.dataMode);
  if (d) {
    spi_device_acquire_bus(d, portMAX_DELAY);
  }
}

void SPIClass::endTransaction() {
  if (dev_) {
    spi_device_release_bus(dev_);
  }
}

uint8_t SPIClass::transfer(uint8_t data) {
  uint8_t rx = 0;
  spi_device_handle_t d = ensureDevice(curFreq_ ? curFreq_ : defaultFreq_, curMode_ == 0xFF ? SPI_MODE0 : curMode_);
  if (!d) return 0;
  spi_transaction_t t = {};
  t.length = 8;
  t.flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA;
  t.tx_data[0] = data;
  if (spi_device_polling_transmit(d, &t) == ESP_OK) {
    rx = t.rx_data[0];
  }
  return rx;
}

uint16_t SPIClass::transfer16(uint16_t data) {
  const uint8_t hi = transfer(static_cast<uint8_t>(data >> 8));
  const uint8_t lo = transfer(static_cast<uint8_t>(data & 0xFF));
  return (static_cast<uint16_t>(hi) << 8) | lo;
}

void SPIClass::transfer(void* data, size_t size) {
  if (!data || size == 0) return;
  transferBytes(static_cast<const uint8_t*>(data), static_cast<uint8_t*>(data), static_cast<uint32_t>(size));
}

void SPIClass::transferBytes(const uint8_t* data, uint8_t* out, uint32_t size) {
  if (size == 0) return;
  spi_device_handle_t d = ensureDevice(curFreq_ ? curFreq_ : defaultFreq_, curMode_ == 0xFF ? SPI_MODE0 : curMode_);
  if (!d) return;

  constexpr uint32_t kMaxChunk = 4096;
  uint32_t offset = 0;
  while (offset < size) {
    const uint32_t chunk = std::min(kMaxChunk, size - offset);
    spi_transaction_t t = {};
    t.length = chunk * 8;
    t.tx_buffer = data ? (data + offset) : nullptr;
    t.rx_buffer = out ? (out + offset) : nullptr;
    spi_device_polling_transmit(d, &t);
    offset += chunk;
  }
}

void SPIClass::write(uint8_t data) { transfer(data); }
void SPIClass::write16(uint16_t data) { transfer16(data); }
void SPIClass::write32(uint32_t data) {
  const uint8_t buf[4] = {
      static_cast<uint8_t>(data >> 24),
      static_cast<uint8_t>(data >> 16),
      static_cast<uint8_t>(data >> 8),
      static_cast<uint8_t>(data),
  };
  writeBytes(buf, 4);
}
void SPIClass::writeBytes(const uint8_t* data, uint32_t size) { transferBytes(data, nullptr, size); }
void SPIClass::writePattern(const uint8_t* data, uint8_t size, uint32_t repeat) {
  if (!data || size == 0 || repeat == 0) return;
  for (uint32_t i = 0; i < repeat; ++i) {
    writeBytes(data, size);
  }
}
