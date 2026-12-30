#include "KOReaderSyncClient.h"

#include <ArduinoJson.h>
#include <Logging.h>
#include <base64.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>

#include <cstdint>
#include <string>

#include "KOReaderCredentialStore.h"

namespace {
// Device identifier for CrossPoint reader
constexpr char DEVICE_NAME[] = "CrossPoint";
constexpr char DEVICE_ID[] = "crosspoint-reader";

bool isHttpsUrl(const std::string& url) { return url.rfind("https://", 0) == 0; }

struct HttpResult {
  int code = -1;  // HTTP status, or negative esp_err on connection failure
  std::string body;
};

// Single ESP-IDF esp_http_client request. Headers are set before open();
// the response body is streamed into result.body (drained even when the
// caller only needs the status). Returns false only on client init failure.
bool doRequest(const char* method, const std::string& url, const std::string* body, HttpResult& result) {
  esp_http_client_config_t config = {};
  config.url = url.c_str();
  config.method = static_cast<esp_http_client_method_t>(method == std::string("GET") ? HTTP_METHOD_GET
                                                      : method == std::string("PUT") ? HTTP_METHOD_PUT
                                                                                     : HTTP_METHOD_POST);
  config.buffer_size = 2048;
  config.buffer_size_tx = 512;
  config.timeout_ms = 10000;
  if (isHttpsUrl(url)) {
    config.crt_bundle_attach = esp_crt_bundle_attach;
  }

  esp_http_client_handle_t client = esp_http_client_init(&config);
  if (!client) {
    LOG_ERR("KOSync", "esp_http_client init failed");
    return false;
  }

  esp_http_client_set_header(client, "Accept", "application/vnd.koreader.v1+json");
  esp_http_client_set_header(client, "x-auth-user", KOREADER_STORE.getUsername().c_str());
  esp_http_client_set_header(client, "x-auth-key", KOREADER_STORE.getMd5Password().c_str());

  // HTTP Basic Auth (RFC 7617) header. This is needed to support koreader sync server embedded in Calibre Web Automated
  // (https://github.com/crocodilestick/Calibre-Web-Automated/blob/main/cps/progress_syncing/protocols/kosync.py)
  const std::string credentials = KOREADER_STORE.getUsername() + ":" + KOREADER_STORE.getPassword();
  const String encodedCreds = base64::encode(credentials.c_str());
  const std::string authHeader = std::string("Basic ") + encodedCreds.c_str();
  esp_http_client_set_header(client, "Authorization", authHeader.c_str());

  const int writeLen = body ? static_cast<int>(body->size()) : 0;
  if (body) {
    esp_http_client_set_header(client, "Content-Type", "application/json");
  }

  if (esp_http_client_open(client, writeLen) != ESP_OK) {
    LOG_ERR("KOSync", "esp_http_client open failed");
    result.code = -1;
    esp_http_client_cleanup(client);
    return true;
  }
  if (body && writeLen > 0) {
    const int written = esp_http_client_write(client, body->data(), writeLen);
    if (written != writeLen) {
      LOG_ERR("KOSync", "esp_http_client write failed (%d/%d)", written, writeLen);
      result.code = -1;
      esp_http_client_close(client);
      esp_http_client_cleanup(client);
      return true;
    }
  }
  esp_http_client_fetch_headers(client);
  result.code = esp_http_client_get_status_code(client);

  char buf[512];
  while (true) {
    const int read = esp_http_client_read(client, buf, sizeof(buf));
    if (read <= 0) break;  // 0 = end of body, <0 = read error
    result.body.append(buf, static_cast<size_t>(read));
  }
  esp_http_client_cleanup(client);
  return true;
}
}  // namespace

KOReaderSyncClient::Error KOReaderSyncClient::authenticate() {
  if (!KOREADER_STORE.hasCredentials()) {
    LOG_DBG("KOSync", "No credentials configured");
    return NO_CREDENTIALS;
  }

  const std::string url = KOREADER_STORE.getBaseUrl() + "/users/auth";
  LOG_DBG("KOSync", "Authenticating: %s", url.c_str());

  HttpResult result;
  if (!doRequest("GET", url, nullptr, result)) return NETWORK_ERROR;
  LOG_DBG("KOSync", "Auth response: %d", result.code);

  if (result.code == 200) {
    return OK;
  } else if (result.code == 401) {
    return AUTH_FAILED;
  } else if (result.code < 0) {
    return NETWORK_ERROR;
  }
  return SERVER_ERROR;
}

KOReaderSyncClient::Error KOReaderSyncClient::getProgress(const std::string& documentHash,
                                                          KOReaderProgress& outProgress) {
  if (!KOREADER_STORE.hasCredentials()) {
    LOG_DBG("KOSync", "No credentials configured");
    return NO_CREDENTIALS;
  }

  const std::string url = KOREADER_STORE.getBaseUrl() + "/syncs/progress/" + documentHash;
  LOG_DBG("KOSync", "Getting progress: %s", url.c_str());

  HttpResult result;
  if (!doRequest("GET", url, nullptr, result)) return NETWORK_ERROR;

  if (result.code == 200) {
    JsonDocument doc;
    const DeserializationError error = deserializeJson(doc, result.body);
    if (error) {
      LOG_ERR("KOSync", "JSON parse failed: %s", error.c_str());
      return JSON_ERROR;
    }

    outProgress.document = documentHash;
    outProgress.progress = doc["progress"].as<std::string>();
    outProgress.percentage = doc["percentage"].as<float>();
    outProgress.device = doc["device"].as<std::string>();
    outProgress.deviceId = doc["device_id"].as<std::string>();
    outProgress.timestamp = doc["timestamp"].as<int64_t>();

    LOG_DBG("KOSync", "Got progress: %.2f%% at %s", outProgress.percentage * 100, outProgress.progress.c_str());
    return OK;
  }

  LOG_DBG("KOSync", "Get progress response: %d", result.code);
  if (result.code == 401) {
    return AUTH_FAILED;
  } else if (result.code == 404) {
    return NOT_FOUND;
  } else if (result.code < 0) {
    return NETWORK_ERROR;
  }
  return SERVER_ERROR;
}

KOReaderSyncClient::Error KOReaderSyncClient::updateProgress(const KOReaderProgress& progress) {
  if (!KOREADER_STORE.hasCredentials()) {
    LOG_DBG("KOSync", "No credentials configured");
    return NO_CREDENTIALS;
  }

  const std::string url = KOREADER_STORE.getBaseUrl() + "/syncs/progress";
  LOG_DBG("KOSync", "Updating progress: %s", url.c_str());

  // Build JSON body (timestamp not required per API spec)
  JsonDocument doc;
  doc["document"] = progress.document;
  doc["progress"] = progress.progress;
  doc["percentage"] = progress.percentage;
  doc["device"] = DEVICE_NAME;
  doc["device_id"] = DEVICE_ID;

  std::string body;
  serializeJson(doc, body);
  LOG_DBG("KOSync", "Request body: %s", body.c_str());

  HttpResult result;
  if (!doRequest("PUT", url, &body, result)) return NETWORK_ERROR;
  LOG_DBG("KOSync", "Update progress response: %d", result.code);

  if (result.code == 200 || result.code == 202) {
    return OK;
  } else if (result.code == 401) {
    return AUTH_FAILED;
  } else if (result.code < 0) {
    return NETWORK_ERROR;
  }
  return SERVER_ERROR;
}

const char* KOReaderSyncClient::errorString(Error error) {
  switch (error) {
    case OK:
      return "Success";
    case NO_CREDENTIALS:
      return "No credentials configured";
    case NETWORK_ERROR:
      return "Network error";
    case AUTH_FAILED:
      return "Authentication failed";
    case SERVER_ERROR:
      return "Server error (try again later)";
    case JSON_ERROR:
      return "JSON parse error";
    case NOT_FOUND:
      return "No progress found";
    default:
      return "Unknown error";
  }
}
