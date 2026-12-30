#pragma once

#include <esp_http_server.h>

#include <Arduino.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "HttpRequestParser.h"

using HTTPMethod = httpd_method_t;

constexpr size_t CONTENT_LENGTH_UNKNOWN = static_cast<size_t>(-1);

enum HTTPUploadStatus { UPLOAD_FILE_START, UPLOAD_FILE_WRITE, UPLOAD_FILE_END, UPLOAD_FILE_ABORTED };
struct HTTPUpload {
  HTTPUploadStatus status = UPLOAD_FILE_START;
  String filename;
  const uint8_t* buf = nullptr;
  size_t currentSize = 0;
  size_t totalSize = 0;
};

enum HTTPRawStatus { RAW_START, RAW_WRITE, RAW_END, RAW_ABORTED };
struct HTTPRaw {
  HTTPRawStatus status = RAW_START;
  const uint8_t* buf = nullptr;
  size_t currentSize = 0;
  size_t totalSize = 0;
};

class EspHttpServer;

class RequestHandler {
 public:
  virtual ~RequestHandler() = default;
  virtual bool canHandle(EspHttpServer& server, HTTPMethod method, const String& uri) { return false; }
  virtual bool canRaw(EspHttpServer& server, const String& uri) { return false; }
  virtual void raw(EspHttpServer& server, const String& uri, HTTPRaw& raw) {}
  virtual bool handle(EspHttpServer& server, HTTPMethod method, const String& uri) { return false; }
};

class EspHttpClient {
 public:
  EspHttpClient() = default;
  EspHttpClient(httpd_req_t* req, bool* chunkedEnded) : req_(req), chunkedEnded_(chunkedEnded) {}

  size_t write(const uint8_t* buf, size_t len) {
    if (!req_) return 0;
    if (chunkedEnded_ && *chunkedEnded_) return 0;
    return httpd_resp_send_chunk(req_, reinterpret_cast<const char*>(buf), len) == ESP_OK ? len : 0;
  }

  template <typename FileT> size_t write(FileT& file) {
    size_t total = 0;
    uint8_t buf[1024];
    while (file.available()) {
      int n = file.read(buf, sizeof(buf));
      if (n <= 0) break;
      size_t wrote = write(buf, static_cast<size_t>(n));
      if (wrote == 0) break;
      total += wrote;
    }
    return total;
  }

  void clear() {}

 private:
  httpd_req_t* req_ = nullptr;
  bool* chunkedEnded_ = nullptr;
};

class EspHttpServer {
 public:
  explicit EspHttpServer(uint16_t port = 80);
  ~EspHttpServer();

  void begin();
  void stop();
  void handleClient() {}

  using HandlerFn = void (*)(void*);
  void on(const char* uri, HTTPMethod method, HandlerFn handler, void* ctx, HandlerFn uploadHandler = nullptr);
  void onNotFound(HandlerFn handler, void* ctx);
  void registerWebSocket(const char* uri, esp_err_t (*handler)(httpd_req_t*), void* userCtx,
                         void (*closeFn)(httpd_handle_t, int) = nullptr);
  void addHandler(RequestHandler* handler);
  void collectHeaders(const char* headerKeys[], size_t headerKeysCount);

  String uri() const { return uri_; }
  HTTPMethod method() const { return method_; }
  bool hasArg(const String& name) const;
  String arg(const String& name) const;
  String header(const String& name) const;
  size_t clientContentLength() const { return req_ ? static_cast<size_t>(req_->content_len) : 0; }
  const HTTPUpload& upload() const { return upload_; }
  EspHttpClient client() { return EspHttpClient(req_, &chunkedEnded_); }

  void setContentLength(size_t len);
  void sendHeader(const String& name, const String& value, bool first = false);
  void send(int code, const char* contentType = nullptr, const String& content = String());
  void send_P(int code, const char* contentType, const char* content, size_t contentLength);
  void sendContent(const String& content);
  void sendContent(const char* buf, size_t len);

 private:
  struct Route {
    String uri;
    HTTPMethod method = HTTP_GET;
    HandlerFn handler = nullptr;
    void* ctx = nullptr;
    HandlerFn uploadHandler = nullptr;
  };

  static esp_err_t dispatchCallback(httpd_req_t* req);
  void dispatch(httpd_req_t* req);
  void applyStatusAndType(int code, const char* contentType);
  static const char* statusText(int code);
  String getHeaderRaw(const char* name) const;

  uint16_t port_;
  httpd_handle_t server_ = nullptr;

  std::vector<Route> routes_;
  HandlerFn notFoundHandler_ = nullptr;
  void* notFoundCtx_ = nullptr;
  const char* wsUri_ = nullptr;
  esp_err_t (*wsHandler_)(httpd_req_t*) = nullptr;
  void* wsUserCtx_ = nullptr;
  void (*wsCloseFn_)(httpd_handle_t, int) = nullptr;
  std::vector<std::unique_ptr<RequestHandler>> handlers_;
  std::vector<String> collectedHeaderKeys_;

  // Per-request state (reset in dispatch()).
  httpd_req_t* req_ = nullptr;
  String uri_;
  HTTPMethod method_ = HTTP_GET;
  std::vector<std::pair<String, String>> args_;
  String plainBody_;
  size_t contentLength_ = CONTENT_LENGTH_UNKNOWN;
  bool contentLengthSet_ = false;
  String contentLengthStr_;
  std::vector<std::pair<String, String>> pendingHeaders_;
  HTTPUpload upload_;
  bool responseSent_ = false;
  bool chunkedMode_ = false;
  bool chunkedEnded_ = false;
};
