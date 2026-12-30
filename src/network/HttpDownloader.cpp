#include "HttpDownloader.h"

#include <Arduino.h>
#include <HalSys.h>
#include <Logging.h>
#include <Memory.h>
#include <base64.h>
#include <esp_heap_caps.h>

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "BearSslHttpClient.h"

// fork-only: activities show these in error messages for diagnostics
int HttpDownloader::lastHttpCode = 0;
int HttpDownloader::lastTlsError = 0;
int HttpDownloader::lastTlsFlags = 0;
int HttpDownloader::lastCrtDiag = 0;
int HttpDownloader::lastCrtErr = 0;
int HttpDownloader::lastCrtHeapKb = 0;
int HttpDownloader::lastCrtBlkKb = 0;
int HttpDownloader::lastPreHeapKb = 0;
int HttpDownloader::lastPreBlkKb = 0;
int HttpDownloader::lastFailSize = 0;
int HttpDownloader::lastFailFreeKb = 0;
int HttpDownloader::lastFailBlk = 0;

namespace {

void heapFailHook(size_t size, uint32_t /*caps*/, const char* /*fn*/) {
  if (HttpDownloader::lastFailSize != 0) return;  // keep the first failure of the request
  HttpDownloader::lastFailSize = static_cast<int>(size);
  HttpDownloader::lastFailFreeKb = static_cast<int>(halFreeHeap() / 1024);
  HttpDownloader::lastFailBlk = static_cast<int>(halMaxAllocHeap());
}

void ensureDiagnostics() {
  static bool installed = false;
  if (installed) return;
  installed = true;
  heap_caps_register_failed_alloc_callback(&heapFailHook);
}

constexpr uint32_t HTTP_TIMEOUT_MS = 60000;
constexpr size_t READ_CHUNK = 1024;
constexpr int MAX_REDIRECTS = 5;

struct Sink {
  std::function<bool(const uint8_t*, size_t)> write;  // returns false to abort the transfer
  HttpDownloader::ProgressCallback progress;
  bool* cancelFlag = nullptr;
  size_t total = 0;
  size_t downloaded = 0;
};

bool isRedirect(int status) {
  return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

HttpDownloader::DownloadError runGet(const std::string& initialUrl, const std::string& username,
                                     const std::string& password, Sink& sink,
                                     HttpDownloader::BufferProfile /*buffers*/) {
  ensureDiagnostics();
  HttpDownloader::lastPreHeapKb = static_cast<int>(halFreeHeap() / 1024);
  HttpDownloader::lastPreBlkKb = static_cast<int>(halMaxAllocHeap() / 1024);
  HttpDownloader::lastFailSize = 0;
  HttpDownloader::lastFailFreeKb = 0;
  HttpDownloader::lastFailBlk = 0;
  HttpDownloader::lastHttpCode = 0;
  HttpDownloader::lastTlsError = 0;
  HttpDownloader::lastTlsFlags = 0;
  HttpDownloader::lastCrtDiag = 0;
  HttpDownloader::lastCrtErr = 0;
  HttpDownloader::lastCrtHeapKb = 0;
  HttpDownloader::lastCrtBlkKb = 0;

  std::vector<std::pair<std::string, std::string>> headers;
  headers.reserve(2);
  headers.emplace_back("User-Agent", "CrossPoint-ESP32-" CROSSPOINT_VERSION);
  if (!username.empty() && !password.empty()) {
    const std::string credentials = username + ":" + password;
    const String encoded = base64::encode(credentials.c_str());
    headers.emplace_back("Authorization", std::string("Basic ") + encoded.c_str());
  }

  std::string currentUrl = initialUrl;
  net::BearSslHttpClient client;
  int status = 0;

  for (int hop = 0; hop <= MAX_REDIRECTS; ++hop) {
    const auto parsed = net::http_proto::parseUrl(currentUrl);
    if (!parsed.valid) {
      LOG_ERR("HTTP", "invalid URL: %s", currentUrl.c_str());
      HttpDownloader::lastHttpCode = -1;
      return HttpDownloader::HTTP_ERROR;
    }

    const int rc = client.request("GET", parsed, headers, nullptr, 0, HTTP_TIMEOUT_MS);
    if (rc != net::BearSslHttpClient::OK) {
      LOG_ERR("HTTP", "request failed (rc=%d, tls=%d) url=%s", rc, client.lastTlsError(), currentUrl.c_str());
      HttpDownloader::lastHttpCode = rc < 0 ? rc : -1;
      HttpDownloader::lastTlsError = client.lastTlsError() != 0 ? client.lastTlsError() : rc;
      client.close();
      return HttpDownloader::HTTP_ERROR;
    }

    status = client.statusCode();
    HttpDownloader::lastHttpCode = status;
    if (!isRedirect(status) || hop == MAX_REDIRECTS) {
      break;
    }

    const std::string location = client.location();
    client.close();
    if (location.empty()) {
      break;
    }
    currentUrl = net::http_proto::resolveRedirectUrl(parsed, location);
    LOG_DBG("HTTP", "redirect %d -> %s", status, currentUrl.c_str());
  }

  if (status != 200) {
    LOG_ERR("HTTP", "unexpected status: %d", status);
    client.close();
    return HttpDownloader::HTTP_ERROR;
  }

  const int64_t contentLength = client.contentLength();
  sink.total = contentLength > 0 ? static_cast<size_t>(contentLength) : 0;

  auto buf = makeUniqueNoThrow<uint8_t[]>(READ_CHUNK);
  if (!buf) {
    LOG_ERR("HTTP", "OOM: %u byte read buffer", static_cast<unsigned>(READ_CHUNK));
    client.close();
    return HttpDownloader::HTTP_ERROR;
  }

  while (true) {
    if (sink.cancelFlag && *sink.cancelFlag) {
      client.close();
      return HttpDownloader::ABORTED;
    }
    const int read = client.readBody(buf.get(), READ_CHUNK);
    if (read < 0) {
      LOG_ERR("HTTP", "read error after %zu bytes (tls=%d)", sink.downloaded, client.lastTlsError());
      HttpDownloader::lastTlsError = client.lastTlsError();
      client.close();
      return HttpDownloader::HTTP_ERROR;
    }
    if (read == 0) break;
    if (!sink.write(buf.get(), static_cast<size_t>(read))) {
      client.close();
      return HttpDownloader::FILE_ERROR;
    }
    sink.downloaded += static_cast<size_t>(read);
    if (sink.progress && sink.total > 0) sink.progress(sink.downloaded, sink.total);
  }

  const bool complete = client.isComplete();
  client.close();
  if (!complete) {
    LOG_ERR("HTTP", "incomplete: got %zu of %zu bytes", sink.downloaded, sink.total);
    return HttpDownloader::HTTP_ERROR;
  }
  return HttpDownloader::OK;
}

}  // namespace

bool HttpDownloader::fetchUrl(const std::string& url, Stream& outContent, const std::string& username,
                              const std::string& password) {
  LOG_DBG("HTTP", "Fetching: %s", url.c_str());
  Sink sink;
  sink.write = [&outContent](const uint8_t* data, size_t len) { return outContent.write(data, len) == len; };
  return runGet(url, username, password, sink, BufferProfile::COMPACT) == OK;
}

bool HttpDownloader::fetchUrl(const std::string& url, std::string& outContent, const std::string& username,
                              const std::string& password) {
  LOG_DBG("HTTP", "Fetching: %s", url.c_str());
  outContent.clear();
  Sink sink;
  sink.write = [&outContent](const uint8_t* data, size_t len) {
    outContent.append(reinterpret_cast<const char*>(data), len);
    return true;
  };
  return runGet(url, username, password, sink, BufferProfile::COMPACT) == OK;
}

bool HttpDownloader::fetchUrl(const std::string& url, const DataCallback& onData, const std::string& username,
                              const std::string& password, BufferProfile buffers) {
  LOG_DBG("HTTP", "Fetching: %s", url.c_str());
  Sink sink;
  sink.write = onData;
  return runGet(url, username, password, sink, buffers) == OK;
}

HttpDownloader::DownloadError HttpDownloader::downloadToFile(const std::string& url, const std::string& destPath,
                                                             ProgressCallback progress, bool* cancelFlag,
                                                             const std::string& username, const std::string& password,
                                                             BufferProfile buffers) {
  LOG_DBG("HTTP", "Downloading: %s -> %s", url.c_str(), destPath.c_str());

  if (Storage.exists(destPath.c_str())) {
    Storage.remove(destPath.c_str());
  }
  HalFile file;
  if (!Storage.openFileForWrite("HTTP", destPath.c_str(), file)) {
    LOG_ERR("HTTP", "Failed to open file for writing");
    return FILE_ERROR;
  }

  Sink sink;
  sink.progress = std::move(progress);
  sink.cancelFlag = cancelFlag;
  sink.write = [&file](const uint8_t* data, size_t len) { return file.write(data, len) == len; };

  const DownloadError result = runGet(url, username, password, sink, buffers);
  file.close();

  if (result != OK) {
    Storage.remove(destPath.c_str());
    return result;
  }
  if (sink.downloaded == 0) {
    LOG_ERR("HTTP", "no data received");
    Storage.remove(destPath.c_str());
    return HTTP_ERROR;
  }
  LOG_DBG("HTTP", "Downloaded %zu bytes", sink.downloaded);
  return OK;
}
