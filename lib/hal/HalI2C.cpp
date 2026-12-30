#include "HalI2C.h"

#include <driver/i2c_master.h>

namespace HalI2C {

namespace {
constexpr size_t kMaxDevices = 6;

struct DevEntry {
  uint8_t addr = 0;
  i2c_master_dev_handle_t handle = nullptr;
};

i2c_master_bus_handle_t g_bus = nullptr;
DevEntry g_devices[kMaxDevices] = {};
uint32_t g_freqHz = 400000;
int g_timeoutMs = 10;

i2c_master_dev_handle_t getDevice(uint8_t addr) {
  if (!g_bus) {
    return nullptr;
  }
  for (size_t i = 0; i < kMaxDevices; ++i) {
    if (g_devices[i].handle && g_devices[i].addr == addr) {
      return g_devices[i].handle;
    }
  }
  for (size_t i = 0; i < kMaxDevices; ++i) {
    if (!g_devices[i].handle) {
      i2c_device_config_t devCfg = {};
      devCfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
      devCfg.device_address = addr;
      devCfg.scl_speed_hz = g_freqHz;
      i2c_master_dev_handle_t dev = nullptr;
      if (i2c_master_bus_add_device(g_bus, &devCfg, &dev) != ESP_OK) {
        return nullptr;
      }
      g_devices[i].addr = addr;
      g_devices[i].handle = dev;
      return dev;
    }
  }
  return nullptr;
}
}  // namespace

bool begin(int sdaPin, int sclPin, uint32_t freqHz, int timeoutMs) {
  end();
  g_freqHz = freqHz;
  g_timeoutMs = timeoutMs;

  i2c_master_bus_config_t busCfg = {};
  busCfg.clk_source = I2C_CLK_SRC_DEFAULT;
  busCfg.i2c_port = I2C_NUM_0;
  busCfg.scl_io_num = static_cast<gpio_num_t>(sclPin);
  busCfg.sda_io_num = static_cast<gpio_num_t>(sdaPin);
  busCfg.glitch_ignore_cnt = 7;
  busCfg.flags.enable_internal_pullup = true;

  return i2c_new_master_bus(&busCfg, &g_bus) == ESP_OK;
}

void end() {
  for (size_t i = 0; i < kMaxDevices; ++i) {
    if (g_devices[i].handle) {
      i2c_master_bus_rm_device(g_devices[i].handle);
      g_devices[i].handle = nullptr;
      g_devices[i].addr = 0;
    }
  }
  if (g_bus) {
    i2c_del_master_bus(g_bus);
    g_bus = nullptr;
  }
}

void setTimeoutMs(int timeoutMs) { g_timeoutMs = timeoutMs; }

bool writeReg8(uint8_t addr, uint8_t reg, uint8_t value) {
  const uint8_t buf[2] = {reg, value};
  return writeBytes(addr, buf, sizeof(buf));
}

bool writeBytes(uint8_t addr, const uint8_t* data, size_t len) {
  i2c_master_dev_handle_t dev = getDevice(addr);
  if (!dev || !data || len == 0) {
    return false;
  }
  return i2c_master_transmit(dev, data, len, g_timeoutMs) == ESP_OK;
}

bool readReg(uint8_t addr, uint8_t reg, uint8_t* out, size_t len) {
  i2c_master_dev_handle_t dev = getDevice(addr);
  if (!dev || !out || len == 0) {
    return false;
  }
  return i2c_master_transmit_receive(dev, &reg, 1, out, len, g_timeoutMs) == ESP_OK;
}

bool readReg8(uint8_t addr, uint8_t reg, uint8_t* outValue) { return readReg(addr, reg, outValue, 1); }

bool readReg16LE(uint8_t addr, uint8_t reg, uint16_t* outValue) {
  uint8_t buf[2] = {};
  if (!readReg(addr, reg, buf, sizeof(buf))) {
    return false;
  }
  *outValue = static_cast<uint16_t>(buf[0]) | (static_cast<uint16_t>(buf[1]) << 8);
  return true;
}

}  // namespace HalI2C
