#include "EspWifi.h"

#include <cstring>
#include <string>

namespace {

void onWifiEvent(void* /*arg*/, esp_event_base_t event_base, int32_t event_id, void* event_data) {
  if (event_base == WIFI_EVENT) {
    switch (event_id) {
      case WIFI_EVENT_STA_CONNECTED:
        EspWifi.statusRefForEvent() = WL_CONNECTED;
        break;
      case WIFI_EVENT_STA_DISCONNECTED: {
        auto* data = static_cast<wifi_event_sta_disconnected_t*>(event_data);
        EspWifi.statusRefForEvent() =
            (data != nullptr && data->reason >= WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT && data->reason < WIFI_REASON_BEACON_TIMEOUT)
                ? WL_CONNECT_FAILED
                : WL_DISCONNECTED;
        break;
      }
      case WIFI_EVENT_SCAN_DONE:
        EspWifi.statusRefForEvent() = WL_SCAN_COMPLETED;
        break;
      default:
        break;
    }
  }
}

void onIpEvent(void* /*arg*/, esp_event_base_t event_base, int32_t event_id, void* /*event_data*/) {
  if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
    EspWifi.statusRefForEvent() = WL_CONNECTED;
  }
}

}  // namespace

EspWifiClass EspWifi;

bool EspWifiClass::ensureInitialized() {
  if (_initialized) {
    return true;
  }
  if (!_eventLoopCreated) {
    if (esp_event_loop_create_default() != ESP_OK) {
      return false;
    }
    _eventLoopCreated = true;
  }
  if (esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &onWifiEvent, nullptr, nullptr) != ESP_OK) {
    return false;
  }
  if (esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &onIpEvent, nullptr, nullptr) != ESP_OK) {
    return false;
  }
  _initialized = true;
  return true;
}

bool EspWifiClass::ensureNetif(wifi_mode_t m) {
  if ((m & WIFI_MODE_STA) != 0 && !_staNetifCreated) {
    _staNetif = esp_netif_create_default_wifi_sta();
    if (_staNetif == nullptr) {
      return false;
    }
    _staNetifCreated = true;
    if (!_hostname.isEmpty()) {
      esp_netif_set_hostname(_staNetif, _hostname.c_str());
    }
  }
  if ((m & WIFI_MODE_AP) != 0 && !_apNetifCreated) {
    _apNetif = esp_netif_create_default_wifi_ap();
    if (_apNetif == nullptr) {
      return false;
    }
    _apNetifCreated = true;
  }
  return true;
}

bool EspWifiClass::mode(wifi_mode_t m) {
  if (m == WIFI_MODE_NULL) {
    if (_mode != WIFI_MODE_NULL) {
      esp_wifi_stop();
      esp_wifi_deinit();
      _mode = WIFI_MODE_NULL;
      _wifiInitialized = false;
      _initialized = false;
      _status = WL_IDLE_STATUS;
    }
    return true;
  }
  if (!ensureInitialized() || !ensureNetif(m)) {
    return false;
  }
  if (!_wifiInitialized) {
    if (esp_wifi_init(&g_wifi_init_config_default) != ESP_OK) {
      return false;
    }
    _wifiInitialized = true;
  }
  if (esp_wifi_set_mode(m) != ESP_OK) {
    return false;
  }
  _mode = m;
  // Ensure the driver is running; esp_wifi_start() is a no-op error if already started.
  esp_wifi_start();
  return true;
}

wifi_mode_t EspWifiClass::getMode() const {
  wifi_mode_t m = WIFI_MODE_NULL;
  if (esp_wifi_get_mode(&m) != ESP_OK) {
    return _mode;
  }
  return m;
}

bool EspWifiClass::persistent(bool p) {
  _persistent = p;
  return esp_wifi_set_storage(p ? WIFI_STORAGE_FLASH : WIFI_STORAGE_RAM) == ESP_OK;
}

bool EspWifiClass::setHostname(const char* name) {
  if (name == nullptr) {
    return false;
  }
  _hostname = name;
  if (_staNetif != nullptr) {
    return esp_netif_set_hostname(_staNetif, name) == ESP_OK;
  }
  return true;
}

String EspWifiClass::getHostname() const {
  if (_staNetif != nullptr) {
    char buf[32] = {};
    if (esp_netif_get_hostname(_staNetif, buf, sizeof(buf)) == ESP_OK) {
      return String(buf);
    }
  }
  return _hostname;
}

bool EspWifiClass::setSleep(bool enable) {
  return esp_wifi_set_ps(enable ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE) == ESP_OK;
}

void EspWifiClass::begin(const char* ssid, const char* passphrase) {
  if (ssid == nullptr) {
    return;
  }
  if ((_mode & WIFI_MODE_STA) == 0) {
    mode(WIFI_MODE_STA);
  }
  wifi_config_t wifi_config{};
  std::strncpy(reinterpret_cast<char*>(wifi_config.sta.ssid), ssid, sizeof(wifi_config.sta.ssid) - 1);
  if (passphrase != nullptr) {
    std::strncpy(reinterpret_cast<char*>(wifi_config.sta.password), passphrase,
                  sizeof(wifi_config.sta.password) - 1);
  }
  wifi_config.sta.threshold.authmode = passphrase != nullptr ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
  _ssid = ssid;
  _status = WL_IDLE_STATUS;
  if (esp_wifi_set_config(WIFI_IF_STA, &wifi_config) == ESP_OK) {
    esp_wifi_connect();
  }
}

bool EspWifiClass::disconnect(bool wifioff, bool eraseap) {
  if (eraseap) {
    esp_wifi_restore();
  }
  esp_wifi_disconnect();
  _status = WL_DISCONNECTED;
  if (wifioff) {
    return mode(WIFI_MODE_NULL);
  }
  return true;
}

wl_status_t EspWifiClass::status() const {
  return _status;
}

IPAddress EspWifiClass::localIP() const {
  if (_staNetif != nullptr) {
    esp_netif_ip_info_t info{};
    if (esp_netif_get_ip_info(_staNetif, &info) == ESP_OK) {
      return IPAddress(info.ip.addr);
    }
  }
  return IPAddress(0, 0, 0, 0);
}

String EspWifiClass::SSID() const {
  wifi_ap_record_t ap_info{};
  if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
    return String(reinterpret_cast<const char*>(ap_info.ssid));
  }
  return _ssid;
}

String EspWifiClass::SSID(uint8_t i) const {
  wifi_ap_record_t* records = nullptr;
  uint16_t count = 0;
  if (esp_wifi_scan_get_ap_num(&count) != ESP_OK || i >= count) {
    return String();
  }
  records = new wifi_ap_record_t[count];
  if (records == nullptr) {
    return String();
  }
  const esp_err_t err = esp_wifi_scan_get_ap_records(&count, records);
  String result;
  if (err == ESP_OK && i < count) {
    result = String(reinterpret_cast<const char*>(records[i].ssid));
  }
  delete[] records;
  return result;
}

int32_t EspWifiClass::RSSI() const {
  wifi_ap_record_t ap_info{};
  if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
    return ap_info.rssi;
  }
  return 0;
}

int32_t EspWifiClass::RSSI(uint8_t i) const {
  wifi_ap_record_t* records = nullptr;
  uint16_t count = 0;
  if (esp_wifi_scan_get_ap_num(&count) != ESP_OK || i >= count) {
    return 0;
  }
  records = new wifi_ap_record_t[count];
  if (records == nullptr) {
    return 0;
  }
  const esp_err_t err = esp_wifi_scan_get_ap_records(&count, records);
  int32_t result = 0;
  if (err == ESP_OK && i < count) {
    result = records[i].rssi;
  }
  delete[] records;
  return result;
}

wifi_auth_mode_t EspWifiClass::encryptionType(uint8_t i) const {
  wifi_ap_record_t* records = nullptr;
  uint16_t count = 0;
  if (esp_wifi_scan_get_ap_num(&count) != ESP_OK || i >= count) {
    return WIFI_AUTH_OPEN;
  }
  records = new wifi_ap_record_t[count];
  if (records == nullptr) {
    return WIFI_AUTH_OPEN;
  }
  const esp_err_t err = esp_wifi_scan_get_ap_records(&count, records);
  wifi_auth_mode_t result = WIFI_AUTH_OPEN;
  if (err == ESP_OK && i < count) {
    result = records[i].authmode;
  }
  delete[] records;
  return result;
}

String EspWifiClass::macAddress() const {
  uint8_t mac[6] = {};
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
    return String();
  }
  char buf[18];
  std::snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return String(buf);
}

void EspWifiClass::macAddress(uint8_t* mac) const {
  if (mac != nullptr) {
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
  }
}

int16_t EspWifiClass::scanNetworks(bool async, bool show_hidden) {
  wifi_scan_config_t config{};
  config.ssid = nullptr;
  config.bssid = nullptr;
  config.channel = 0;
  config.show_hidden = show_hidden;
  config.scan_type = async ? WIFI_SCAN_TYPE_ACTIVE : WIFI_SCAN_TYPE_ACTIVE;
  const esp_err_t err = esp_wifi_scan(&config, async);
  if (err != ESP_OK) {
    return WIFI_SCAN_FAILED;
  }
  if (async) {
    return WIFI_SCAN_RUNNING;
  }
  uint16_t count = 0;
  if (esp_wifi_scan_get_ap_num(&count) != ESP_OK) {
    return WIFI_SCAN_FAILED;
  }
  return static_cast<int16_t>(count);
}

int16_t EspWifiClass::scanComplete() const {
  // ESP-IDF has no blocking "scan complete" poll; scan results are available
  // once esp_wifi_scan() has returned (sync) or once the SCAN_DONE event
  // fired (async). _status tracks that via the event handler.
  if (_status == WL_SCAN_COMPLETED) {
    uint16_t count = 0;
    if (esp_wifi_scan_get_ap_num(&count) == ESP_OK) {
      return static_cast<int16_t>(count);
    }
  }
  // Heuristic fallback: if a scan was requested, results are not yet ready
  // until SCAN_DONE sets _status. Callers poll until != WIFI_SCAN_RUNNING.
  return WIFI_SCAN_RUNNING;
}

void EspWifiClass::scanDelete() {
  esp_wifi_clear_ap_list();
  _status = WL_IDLE_STATUS;
}

bool EspWifiClass::softAP(const char* ssid, const char* passphrase) {
  return softAP(ssid, passphrase, 1, false, 4);
}

bool EspWifiClass::softAP(const char* ssid, const char* passphrase, uint8_t channel, bool hidden,
                          uint8_t max_connection) {
  if (ssid == nullptr) {
    return false;
  }
  if ((_mode & WIFI_MODE_AP) == 0) {
    if (!mode(WIFI_MODE_AP)) {
      return false;
    }
  }
  wifi_config_t wifi_config{};
  std::strncpy(reinterpret_cast<char*>(wifi_config.ap.ssid), ssid, sizeof(wifi_config.ap.ssid) - 1);
  if (passphrase != nullptr && passphrase[0] != '\0') {
    std::strncpy(reinterpret_cast<char*>(wifi_config.ap.password), passphrase,
                  sizeof(wifi_config.ap.password) - 1);
    wifi_config.ap.authmode = WIFI_AUTH_WPA2_PSK;
  } else {
    wifi_config.ap.authmode = WIFI_AUTH_OPEN;
  }
  wifi_config.ap.channel = channel;
  wifi_config.ap.max_connection = max_connection;
  wifi_config.ap.ssid_len = std::strlen(ssid);
  return esp_wifi_set_config(WIFI_IF_AP, &wifi_config) == ESP_OK;
}

bool EspWifiClass::softAPdisconnect(bool wifioff) {
  esp_wifi_disconnect();
  if (wifioff) {
    return mode(WIFI_MODE_NULL);
  }
  return true;
}

IPAddress EspWifiClass::softAPIP() const {
  if (_apNetif != nullptr) {
    esp_netif_ip_info_t info{};
    if (esp_netif_get_ip_info(_apNetif, &info) == ESP_OK) {
      return IPAddress(info.ip.addr);
    }
  }
  return IPAddress(0, 0, 0, 0);
}

uint8_t EspWifiClass::softAPgetStationNum() const {
  uint16_t count = 0;
  if (esp_wifi_ap_get_sta_num(&count) == ESP_OK) {
    return static_cast<uint8_t>(count);
  }
  return 0;
}
