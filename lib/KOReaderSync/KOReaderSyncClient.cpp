#include "KOReaderSyncClient.h"

#include <ArduinoJson.h>
#include <Logging.h>
#include <base64.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "../../src/network/BearSslHttpClient.h"
#include "KOReaderCredentialStore.h"

namespace {
// Device identifier for CrossPoint reader
constexpr char DEVICE_NAME[] = "CrossPoint";
constexpr char DEVICE_ID[] = "crosspoint-reader";

struct HttpResult {
  int code = -1;  // HTTP status, or negative error on connection failure
  std::string body;
};

// Single BearSSL / LwIP HTTP(S) request.
bool doRequest(const char* method, const std::string& url, const std::string* body, HttpResult& result) {
  const auto parsed = net::http_proto::parseUrl(url);
  if (!parsed.valid) {
    LOG_ERR("KOSync", "Invalid URL: %s", url.c_str());
    return false;
  }

  std::vector<std::pair<std::string, std::string>> headers;
  headers.reserve(5);
  headers.emplace_back("Accept", "application/vnd.koreader.v1+json");
  headers.emplace_back("x-auth-user", KOREADER_STORE.getUsername());
  headers.emplace_back("x-auth-key", KOREADER_STORE.getMd5Password());

  // HTTP Basic Auth (RFC 7617) header for Calibre-Web Automated embedded sync server.
  const std::string credentials = KOREADER_STORE.getUsername() + ":" + KOREADER_STORE.getPassword();
  const String encodedCreds = base64::encode(credentials.c_str());
  headers.emplace_back("Authorization", std::string("Basic ") + encodedCreds.c_str());

  const uint8_t* bodyPtr = nullptr;
  size_t bodyLen = 0;
  if (body) {
    headers.emplace_back("Content-Type", "application/json");
    bodyPtr = reinterpret_cast<const uint8_t*>(body->data());
    bodyLen = body->size();
  }

  net::BearSslHttpClient client;
  const int rc = client.request(method, parsed, headers, bodyPtr, bodyLen, 10000);
  if (rc != net::BearSslHttpClient::OK) {
    LOG_ERR("KOSync", "BearSSL request failed (rc=%d, tls=%d)", rc, client.lastTlsError());
    result.code = -1;
    return true;
  }

  result.code = client.statusCode();
  uint8_t buf[512];
  while (true) {
    const int read = client.readBody(buf, sizeof(buf));
    if (read <= 0) break;  // 0 = end of body, <0 = read error
    result.body.append(reinterpret_cast<const char*>(buf), static_cast<size_t>(read));
  }
  client.close();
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
