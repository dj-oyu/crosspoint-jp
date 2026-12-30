#include "HalSerial.h"

#include <driver/usb_serial_jtag.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace HalSerial {

namespace {
constexpr size_t kTxBufSize = 1024;
constexpr size_t kRxBufSize = 256;
constexpr size_t kPrintfBufSize = 256;
constexpr TickType_t kTxTimeoutTicks = pdMS_TO_TICKS(1) == 0 ? 1 : pdMS_TO_TICKS(1);

bool g_installed = false;
std::string g_rxLine;
}  // namespace

void begin() {
  if (g_installed) {
    return;
  }
  if (!usb_serial_jtag_is_driver_installed()) {
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    cfg.tx_buffer_size = kTxBufSize;
    cfg.rx_buffer_size = kRxBufSize;
    if (usb_serial_jtag_driver_install(&cfg) == ESP_OK) {
      g_installed = true;
    }
  } else {
    g_installed = true;
  }
}

bool isConnected() { return usb_serial_jtag_is_connected(); }

size_t write(const uint8_t* data, size_t len) {
  if (!data || len == 0) {
    return 0;
  }
  if (!g_installed) {
    begin();
  }
  // Short non-blocking timeout (like HWCDC::setTxTimeoutMs(1)) so writing
  // never stalls the device when no USB host is attached.
  const int written = usb_serial_jtag_write_bytes(data, len, kTxTimeoutTicks);
  return written > 0 ? static_cast<size_t>(written) : 0;
}

size_t write(const char* str) {
  if (!str) {
    return 0;
  }
  return write(reinterpret_cast<const uint8_t*>(str), std::strlen(str));
}

void println(const char* str) {
  if (str && str[0] != '\0') {
    write(str);
  }
  write(reinterpret_cast<const uint8_t*>("\n"), 1);
}

size_t printf(const char* fmt, ...) {
  if (!fmt) {
    return 0;
  }
  char buf[kPrintfBufSize];
  va_list args;
  va_start(args, fmt);
  const int len = std::vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  if (len <= 0) {
    return 0;
  }
  const size_t n = static_cast<size_t>(len) < sizeof(buf) ? static_cast<size_t>(len) : (sizeof(buf) - 1);
  return write(reinterpret_cast<const uint8_t*>(buf), n);
}

bool readLine(std::string& outLine) {
  if (!g_installed) {
    begin();
  }
  uint8_t ch = 0;
  while (usb_serial_jtag_read_bytes(&ch, 1, 0) > 0) {
    if (ch == '\r') {
      continue;
    }
    if (ch == '\n') {
      outLine = std::move(g_rxLine);
      g_rxLine.clear();
      return true;
    }
    if (g_rxLine.size() < 256) {
      g_rxLine.push_back(static_cast<char>(ch));
    }
  }
  return false;
}

}  // namespace HalSerial
