#pragma once

// ArduinoCompat/MD5Builder.h: Tiny MD5Builder shim backed by ESP32-C3 ROM MD5
// (`esp_rom_md5.h`) for Tier 6c (framework=espidf). Zero extra flash code!

#include <esp_rom_md5.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "WString.h"

class MD5Builder {
 public:
  void begin() {
    esp_rom_md5_init(&ctx_);
    std::memset(digest_, 0, sizeof(digest_));
  }
  void add(const uint8_t* data, size_t len) {
    if (data && len > 0) {
      esp_rom_md5_update(&ctx_, data, static_cast<uint32_t>(len));
    }
  }
  void add(const char* data) {
    if (data) add(reinterpret_cast<const uint8_t*>(data), std::strlen(data));
  }
  void add(const String& data) { add(reinterpret_cast<const uint8_t*>(data.c_str()), data.length()); }
  void add(const std::string& data) { add(reinterpret_cast<const uint8_t*>(data.data()), data.size()); }
  void calculate() { esp_rom_md5_final(digest_, &ctx_); }
  void getBytes(uint8_t* out) const {
    if (out) std::memcpy(out, digest_, sizeof(digest_));
  }
  String toString() const {
    char buf[33];
    for (int i = 0; i < 16; ++i) {
      std::snprintf(buf + i * 2, 3, "%02x", digest_[i]);
    }
    buf[32] = '\0';
    return String(buf);
  }

 private:
  md5_context_t ctx_;
  uint8_t digest_[16] = {};
};
