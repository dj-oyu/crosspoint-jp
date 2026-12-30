#include "EspWifi.h"

#include <cstdio>
#include <cstring>

EspWifiClass EspWifi;

void EspWifiClass::onWifiEvent(void* arg, esp_event_base_t event_base, int32_t event_id, void* event_data) {
  auto* self = static_cast<EspWifiClass*>(arg);
  if (!self || event_base != WIFI_EVENT) return;

  switch (event_id) {
    case WIFI_EVENT_STA_DISCONNECTED: {
      auto* data = static_cast<wifi_event_sta_disconnected_t*>(event_data);
      if (data && data->reason == WIFI_REASON_NO_AP_FOUND) {
        self->_status = WL_NO_SSID_AVAIL;
      } else if (data && (data->reason == WIFI_REASON_AUTH_FAIL || data->reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
                          data->reason == WIFI_REASON_HANDSHAKE_TIMEOUT)) {
        self->_status = WL_CONNECT_FAILED;
      } else {
        self->_status = WL_DISCONNECTED;
      }
      break;
    }
    case WIFI_EVENT_SCAN_DONE:
      self->cacheScanResults();
      break;
    default:
      break;
  }
}

void EspWifiClass::onIpEvent(void* arg, esp_event_base_t event_base, int32_t event_id, void* /*event_data*/) {
  auto* self = static_cast<EspWifiClass*>(arg);
  if (!self || event_base != IP_EVENT) return;
  if (event_id == IP_EVENT_STA_GOT_IP) {
    self->_status = WL_CONNECTED;
  } else if (event_id == IP_EVENT_STA_LOST_IP) {
    self->_status = WL_CONNECTION_LOST;
  }
}

bool EspWifiClass::ensureInitialized() {
  if (_initialized) {
    return true;
  }
  esp_err_t nvsErr = nvs_flash_init();
  if (nvsErr == ESP_ERR_NVS_NO_FREE_PAGES || nvsErr == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    nvsErr = nvs_flash_init();
  }
  if (nvsErr != ESP_OK && nvsErr != ESP_ERR_INVALID_STATE) {
    return false;
  }
  const esp_err_t netifErr = esp_netif_init();
  if (netifErr != ESP_OK && netifErr != ESP_ERR_INVALID_STATE) {
    return false;
  }
  const esp_err_t loopErr = esp_event_loop_create_default();
  if (loopErr != ESP_OK && loopErr != ESP_ERR_INVALID_STATE) {
    return false;
  }
  if (esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &EspWifiClass::onWifiEvent, this, nullptr) !=
      ESP_OK) {
    return false;
  }
  if (esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID, &EspWifiClass::onIpEvent, this, nullptr) !=
      ESP_OK) {
    return false;
  }
  _initialized = true;
  return true;
}

bool EspWifiClass::ensureNetif(wifi_mode_t m) {
  if ((m == WIFI_MODE_STA || m == WIFI_MODE_APSTA) && _staNetif == nullptr) {
    _staNetif = esp_netif_create_default_wifi_sta();
    if (_staNetif == nullptr) {
      return false;
    }
    if (!_hostname.isEmpty()) {
      esp_netif_set_hostname(_staNetif, _hostname.c_str());
    }
  }
  if ((m == WIFI_MODE_AP || m == WIFI_MODE_APSTA) && _apNetif == nullptr) {
    _apNetif = esp_netif_create_default_wifi_ap();
    if (_apNetif == nullptr) {
      return false;
    }
  }
  return true;
}

void EspWifiClass::cacheScanResults() {
  uint16_t count = 0;
  if (esp_wifi_scan_get_ap_num(&count) != ESP_OK) {
    _scanRecords.clear();
    _scanState = WIFI_SCAN_FAILED;
    return;
  }
  if (count == 0) {
    _scanRecords.clear();
    _scanState = 0;
    return;
  }
  _scanRecords.resize(count);
  if (esp_wifi_scan_get_ap_records(&count, _scanRecords.data()) != ESP_OK) {
    _scanRecords.clear();
    _scanState = WIFI_SCAN_FAILED;
    return;
  }
  _scanRecords.resize(count);
  _scanState = static_cast<int16_t>(count);
}

bool EspWifiClass::mode(wifi_mode_t m) {
  if (m == WIFI_MODE_NULL) {
    if (_wifiInitialized) {
      esp_wifi_stop();
      esp_wifi_deinit();
      _wifiInitialized = false;
    }
    _mode = WIFI_MODE_NULL;
    _status = WL_DISCONNECTED;
    _scanRecords.clear();
    _scanState = WIFI_SCAN_FAILED;
    return true;
  }
  if (!ensureInitialized() || !ensureNetif(m)) {
    return false;
  }
  if (!_wifiInitialized) {
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&cfg) != ESP_OK) {
      return false;
    }
    esp_wifi_set_storage(_persistent ? WIFI_STORAGE_FLASH : WIFI_STORAGE_RAM);
    _wifiInitialized = true;
  }
  if (esp_wifi_set_mode(m) != ESP_OK) {
    return false;
  }
  _mode = m;
  const esp_err_t startErr = esp_wifi_start();
  return startErr == ESP_OK || startErr == ESP_ERR_WIFI_STATE;
}

wifi_mode_t EspWifiClass::getMode() const {
  if (!_wifiInitialized) {
    return WIFI_MODE_NULL;
  }
  wifi_mode_t m = WIFI_MODE_NULL;
  if (esp_wifi_get_mode(&m) != ESP_OK) {
    return _mode;
  }
  return m;
}

bool EspWifiClass::persistent(bool p) {
  _persistent = p;
  if (!_wifiInitialized) {
    return true;
  }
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
    const char* name = nullptr;
    if (esp_netif_get_hostname(_staNetif, &name) == ESP_OK && name != nullptr) {
      return String(name);
    }
  }
  return _hostname;
}

bool EspWifiClass::setSleep(bool enable) {
  if (!_wifiInitialized) {
    return false;
  }
  return esp_wifi_set_ps(enable ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE) == ESP_OK;
}

void EspWifiClass::begin(const char* ssid, const char* passphrase) {
  if (ssid == nullptr) {
    return;
  }
  if (_mode != WIFI_MODE_STA && _mode != WIFI_MODE_APSTA) {
    if (!mode(WIFI_MODE_STA)) {
      _status = WL_CONNECT_FAILED;
      return;
    }
  }
  wifi_config_t wifi_config{};
  std::strncpy(reinterpret_cast<char*>(wifi_config.sta.ssid), ssid, sizeof(wifi_config.sta.ssid) - 1);
  if (passphrase != nullptr && passphrase[0] != '\0') {
    std::strncpy(reinterpret_cast<char*>(wifi_config.sta.password), passphrase,
                  sizeof(wifi_config.sta.password) - 1);
    wifi_config.sta.threshold.authmode = WIFI_AUTH_WEP;
  } else {
    wifi_config.sta.threshold.authmode = WIFI_AUTH_OPEN;
  }
  _ssid = ssid;
  _status = WL_IDLE_STATUS;
  if (esp_wifi_set_config(WIFI_IF_STA, &wifi_config) == ESP_OK) {
    esp_wifi_connect();
  } else {
    _status = WL_CONNECT_FAILED;
  }
}

bool EspWifiClass::disconnect(bool wifioff, bool eraseap) {
  if (_wifiInitialized) {
    if (eraseap) {
      esp_wifi_restore();
    }
    esp_wifi_disconnect();
  }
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
  if (_wifiInitialized) {
    wifi_ap_record_t ap_info{};
    if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
      return String(reinterpret_cast<const char*>(ap_info.ssid));
    }
  }
  return _ssid;
}

String EspWifiClass::SSID(uint8_t i) const {
  if (i >= _scanRecords.size()) {
    return String();
  }
  return String(reinterpret_cast<const char*>(_scanRecords[i].ssid));
}

int32_t EspWifiClass::RSSI() const {
  if (_wifiInitialized) {
    wifi_ap_record_t ap_info{};
    if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
      return ap_info.rssi;
    }
  }
  return 0;
}

int32_t EspWifiClass::RSSI(uint8_t i) const {
  if (i >= _scanRecords.size()) {
    return 0;
  }
  return _scanRecords[i].rssi;
}

wifi_auth_mode_t EspWifiClass::encryptionType(uint8_t i) const {
  if (i >= _scanRecords.size()) {
    return WIFI_AUTH_OPEN;
  }
  return _scanRecords[i].authmode;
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
  if (_mode != WIFI_MODE_STA && _mode != WIFI_MODE_APSTA) {
    if (!mode(_mode == WIFI_MODE_AP ? WIFI_MODE_APSTA : WIFI_MODE_STA)) {
      _scanState = WIFI_SCAN_FAILED;
      return WIFI_SCAN_FAILED;
    }
  }
  _scanRecords.clear();
  _scanState = WIFI_SCAN_RUNNING;

  wifi_scan_config_t config{};
  config.show_hidden = show_hidden;
  config.scan_type = WIFI_SCAN_TYPE_ACTIVE;

  const esp_err_t err = esp_wifi_scan_start(&config, !async);
  if (err != ESP_OK) {
    _scanState = WIFI_SCAN_FAILED;
    return WIFI_SCAN_FAILED;
  }
  if (async) {
    return WIFI_SCAN_RUNNING;
  }
  cacheScanResults();
  return _scanState;
}

int16_t EspWifiClass::scanComplete() const {
  return _scanState;
}

void EspWifiClass::scanDelete() {
  _scanRecords.clear();
  _scanState = WIFI_SCAN_FAILED;
  if (_wifiInitialized) {
    esp_wifi_clear_ap_list();
  }
}

bool EspWifiClass::softAP(const char* ssid, const char* passphrase) {
  return softAP(ssid, passphrase, 1, false, 4);
}

bool EspWifiClass::softAP(const char* ssid, const char* passphrase, uint8_t channel, bool hidden,
                          uint8_t max_connection) {
  if (ssid == nullptr) {
    return false;
  }
  if (_mode != WIFI_MODE_AP && _mode != WIFI_MODE_APSTA) {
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
  wifi_config.ap.ssid_hidden = hidden ? 1 : 0;
  wifi_config.ap.max_connection = max_connection;
  wifi_config.ap.ssid_len = static_cast<uint8_t>(std::strlen(ssid));
  return esp_wifi_set_config(WIFI_IF_AP, &wifi_config) == ESP_OK;
}

bool EspWifiClass::softAPdisconnect(bool wifioff) {
  if (wifioff) {
    return mode(WIFI_MODE_NULL);
  }
  if (_mode == WIFI_MODE_APSTA) {
    return mode(WIFI_MODE_STA);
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
  if (!_wifiInitialized) {
    return 0;
  }
  wifi_sta_list_t staList{};
  if (esp_wifi_ap_get_sta_list(&staList) == ESP_OK) {
    return static_cast<uint8_t>(staList.num);
  }
  return 0;
}
