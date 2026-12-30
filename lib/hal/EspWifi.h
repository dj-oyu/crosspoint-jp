#pragma once

#include <Arduino.h>
#include <esp_event.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_wifi.h>
#include <lwip/ip4_addr.h>
#include <nvs_flash.h>

#include <cstdint>

#ifndef WL_IDLE_STATUS
enum wl_status_t {
  WL_IDLE_STATUS = 0,
  WL_NO_SSID_AVAIL = 1,
  WL_SCAN_COMPLETED = 2,
  WL_CONNECTED = 3,
  WL_CONNECT_FAILED = 4,
  WL_CONNECTION_LOST = 5,
  WL_DISCONNECTED = 6,
};
using EspWifiStatus = wl_status_t;
#else
using EspWifiStatus = wl_status_t;
#endif

constexpr int16_t WIFI_SCAN_RUNNING = -1;
constexpr int16_t WIFI_SCAN_FAILED = -2;
constexpr wifi_mode_t WIFI_OFF = WIFI_MODE_NULL;
constexpr wifi_mode_t WIFI_STA = WIFI_MODE_STA;
constexpr wifi_mode_t WIFI_AP = WIFI_MODE_AP;
constexpr wifi_mode_t WIFI_AP_STA = WIFI_MODE_APSTA;

class EspWifiClass {
 public:
  bool mode(wifi_mode_t m);
  wifi_mode_t getMode() const;
  bool persistent(bool p);
  bool setHostname(const char* name);
  String getHostname() const;
  bool setSleep(bool enable);
  void begin(const char* ssid, const char* passphrase = nullptr);
  bool disconnect(bool wifioff = false, bool eraseap = false);
  wl_status_t status() const;
  IPAddress localIP() const;
  String SSID() const;
  String SSID(uint8_t i) const;
  int32_t RSSI() const;
  int32_t RSSI(uint8_t i) const;
  wifi_auth_mode_t encryptionType(uint8_t i) const;
  String macAddress() const;
  void macAddress(uint8_t* mac) const;
  int16_t scanNetworks(bool async = false, bool show_hidden = false);
  int16_t scanComplete() const;
  void scanDelete();
  bool softAP(const char* ssid, const char* passphrase = nullptr);
  bool softAP(const char* ssid, const char* passphrase, uint8_t channel, bool hidden, uint8_t max_connection);
  bool softAPdisconnect(bool wifioff = false);
  IPAddress softAPIP() const;
  uint8_t softAPgetStationNum() const;

 private:
  wl_status_t& statusRefForEvent() { return _status; }
  bool ensureInitialized();
  bool ensureNetif(wifi_mode_t m);

  mutable bool _initialized = false;
  mutable bool _wifiInitialized = false;
  mutable bool _eventLoopCreated = false;
  mutable bool _staNetifCreated = false;
  mutable bool _apNetifCreated = false;
  mutable esp_netif_t* _staNetif = nullptr;
  mutable esp_netif_t* _apNetif = nullptr;
  mutable wifi_mode_t _mode = WIFI_MODE_NULL;
  mutable wl_status_t _status = WL_IDLE_STATUS;
  mutable String _hostname;
  mutable String _ssid;
  mutable bool _persistent = true;
};

extern EspWifiClass EspWifi;
