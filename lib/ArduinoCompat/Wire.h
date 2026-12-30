#pragma once

// ArduinoCompat/Wire.h: Thin TwoWire/Wire shim over HalI2C for Tier 6c
// (framework=espidf). Scheduled for removal in Tier 6e.

#include <HalI2C.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

class TwoWire {
 public:
  bool begin(int sda = -1, int scl = -1, uint32_t freq = 400000) {
    if (sda < 0 || scl < 0) return false;
    return HalI2C::begin(sda, scl, freq, timeoutMs_);
  }
  void end() { HalI2C::end(); }
  void setTimeOut(uint16_t ms) {
    timeoutMs_ = ms;
    HalI2C::setTimeoutMs(ms);
  }
  void beginTransmission(uint8_t addr) {
    txAddr_ = addr;
    txLen_ = 0;
  }
  size_t write(uint8_t b) {
    if (txLen_ >= sizeof(txBuf_)) return 0;
    txBuf_[txLen_++] = b;
    return 1;
  }
  size_t write(const uint8_t* data, size_t len) {
    size_t n = 0;
    while (n < len && txLen_ < sizeof(txBuf_)) txBuf_[txLen_++] = data[n++];
    return n;
  }
  uint8_t endTransmission(bool sendStop = true) {
    if (!sendStop && txLen_ == 1) {
      pendingReg_ = txBuf_[0];
      hasPendingReg_ = true;
      return 0;
    }
    hasPendingReg_ = false;
    return HalI2C::writeBytes(txAddr_, txBuf_, txLen_) ? 0 : 4;
  }
  uint8_t requestFrom(uint8_t addr, uint8_t qty, uint8_t = 1) {
    if (qty > sizeof(rxBuf_)) qty = sizeof(rxBuf_);
    rxPos_ = 0;
    rxLen_ = 0;
    if (hasPendingReg_) {
      hasPendingReg_ = false;
      if (HalI2C::readReg(addr, pendingReg_, rxBuf_, qty)) {
        rxLen_ = qty;
      }
    }
    return rxLen_;
  }
  int available() const { return rxLen_ - rxPos_; }
  int read() { return rxPos_ < rxLen_ ? rxBuf_[rxPos_++] : -1; }

 private:
  int timeoutMs_ = 10;
  uint8_t txAddr_ = 0;
  uint8_t txBuf_[32] = {};
  size_t txLen_ = 0;
  uint8_t pendingReg_ = 0;
  bool hasPendingReg_ = false;
  uint8_t rxBuf_[32] = {};
  size_t rxPos_ = 0;
  size_t rxLen_ = 0;
};

extern TwoWire Wire;
