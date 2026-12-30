#include "EspHttpServer.h"

#include <Logging.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstring>
#include <new>

namespace {
constexpr size_t kBodyChunkSize = 1024;
constexpr size_t kMaxPlainBody = 16384;
}  // namespace

EspHttpServer::EspHttpServer(uint16_t port) : port_(port) {}

EspHttpServer::~EspHttpServer() { stop(); }

void EspHttpServer::begin() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.server_port = port_;
  config.ctrl_port = 32768;
  config.stack_size = 8192;
  config.max_open_sockets = 6;
  if (wsCloseFn_) config.close_fn = wsCloseFn_;
  config.lru_purge_enable = true;
  config.uri_match_fn = httpd_uri_match_wildcard;
  esp_err_t err = httpd_start(&server_, &config);
  if (err != ESP_OK || !server_) {
    LOG_ERR("HTTP", "httpd_start failed: %s (0x%x), free=%u max=%u", esp_err_to_name(err), (unsigned)err,
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    return;
  }
  LOG_INF("HTTP", "httpd_start OK on port %u", (unsigned)port_);
  if (wsHandler_) {
    httpd_uri_t wsUri{};
    wsUri.uri = wsUri_ ? wsUri_ : "/ws";
    wsUri.method = HTTP_GET;
    wsUri.handler = wsHandler_;
    wsUri.user_ctx = wsUserCtx_;
    wsUri.is_websocket = true;
    httpd_register_uri_handler(server_, &wsUri);
  }
  httpd_uri_t uri{};
  uri.uri = "/*";
  uri.method = static_cast<httpd_method_t>(HTTP_ANY);
  uri.handler = dispatchCallback;
  uri.user_ctx = this;
  httpd_register_uri_handler(server_, &uri);
}

void EspHttpServer::stop() {
  if (server_) {
    httpd_stop(server_);
    server_ = nullptr;
  }
  handlers_.clear();
}

void EspHttpServer::on(const char* uri, HTTPMethod method, HandlerFn handler, void* ctx, HandlerFn uploadHandler) {
  Route route;
  route.uri = String(uri ? uri : "");
  route.method = method;
  route.handler = handler;
  route.ctx = ctx;
  route.uploadHandler = uploadHandler;
  routes_.push_back(std::move(route));
}

void EspHttpServer::onNotFound(HandlerFn handler, void* ctx) {
  notFoundHandler_ = handler;
  notFoundCtx_ = ctx;
}

void EspHttpServer::registerWebSocket(const char* uri, esp_err_t (*handler)(httpd_req_t*), void* userCtx,
                                       void (*closeFn)(httpd_handle_t, int)) {
  wsUri_ = uri;
  wsHandler_ = handler;
  wsUserCtx_ = userCtx;
  wsCloseFn_ = closeFn;
}

void EspHttpServer::addHandler(RequestHandler* handler) {
  if (handler) handlers_.push_back(std::unique_ptr<RequestHandler>(handler));
}

void EspHttpServer::collectHeaders(const char* headerKeys[], size_t headerKeysCount) {
  collectedHeaderKeys_.clear();
  if (!headerKeys) return;
  for (size_t i = 0; i < headerKeysCount; ++i) {
    if (headerKeys[i]) collectedHeaderKeys_.push_back(String(headerKeys[i]));
  }
}

bool EspHttpServer::hasArg(const String& name) const {
  if (name == "plain") return !plainBody_.isEmpty();
  for (const auto& pair : args_) {
    if (pair.first == name) return true;
  }
  return false;
}

String EspHttpServer::arg(const String& name) const {
  if (name == "plain") return plainBody_;
  for (const auto& pair : args_) {
    if (pair.first == name) return pair.second;
  }
  return String("");
}

String EspHttpServer::header(const String& name) const {
  if (!req_) return String("");
  char buf[512] = {0};
  if (httpd_req_get_hdr_value_str(req_, name.c_str(), buf, sizeof(buf)) != ESP_OK) return String("");
  return String(buf);
}

String EspHttpServer::getHeaderRaw(const char* name) const {
  if (!req_) return String("");
  char buf[512] = {0};
  if (httpd_req_get_hdr_value_str(req_, name, buf, sizeof(buf)) != ESP_OK) return String("");
  return String(buf);
}

void EspHttpServer::setContentLength(size_t len) {
  contentLengthSet_ = true;
  contentLength_ = len;
  contentLengthStr_ = String(len);
}

void EspHttpServer::sendHeader(const String& name, const String& value, bool first) {
  if (first) pendingHeaders_.clear();
  pendingHeaders_.push_back(std::make_pair(name, value));
}

const char* EspHttpServer::statusText(int code) {
  switch (code) {
    case 200: return "200 OK";
    case 201: return "201 Created";
    case 204: return "204 No Content";
    case 207: return "207 Multi-Status";
    case 400: return "400 Bad Request";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 405: return "405 Method Not Allowed";
    case 409: return "409 Conflict";
    case 412: return "412 Precondition Failed";
    case 415: return "415 Unsupported Media Type";
    case 500: return "500 Internal Server Error";
    case 503: return "503 Service Unavailable";
    default: return "200 OK";
  }
}

void EspHttpServer::applyStatusAndType(int code, const char* contentType) {
  if (!req_) return;
  httpd_resp_set_status(req_, statusText(code));
  for (const auto& pair : pendingHeaders_) {
    httpd_resp_set_hdr(req_, pair.first.c_str(), pair.second.c_str());
  }
  if (contentType) httpd_resp_set_type(req_, contentType);
}

void EspHttpServer::send(int code, const char* contentType, const String& content) {
  if (!req_) return;
  applyStatusAndType(code, contentType);
  const bool chunked =
      (contentLengthSet_ && contentLength_ == CONTENT_LENGTH_UNKNOWN) ||
      (contentLengthSet_ && contentLength_ > 0 && content.isEmpty() && code == 200 && method_ != HTTP_HEAD);
  if (chunked) {
    chunkedMode_ = true;
    if (!content.isEmpty()) {
      httpd_resp_send_chunk(req_, content.c_str(), content.length());
    }
    return;
  }
  // httpd_resp_send() automatically emits Content-Length; setting it manually
  // via httpd_resp_set_hdr() produces a duplicate Content-Length header that
  // strict HTTP/1.1 clients reject. Only add it explicitly for HEAD requests.
  if (method_ == HTTP_HEAD && contentLengthSet_ && contentLength_ != CONTENT_LENGTH_UNKNOWN) {
    httpd_resp_set_hdr(req_, "Content-Length", contentLengthStr_.c_str());
  }
  httpd_resp_send(req_, content.c_str(), content.length());
  responseSent_ = true;
}

void EspHttpServer::send_P(int code, const char* contentType, const char* content, size_t contentLength) {
  if (!req_ || !content) return;
  applyStatusAndType(code, contentType);
  httpd_resp_send(req_, content, contentLength);
  responseSent_ = true;
  chunkedMode_ = false;
}

void EspHttpServer::sendContent(const String& content) {
  if (!req_) return;
  if (content.isEmpty()) {
    if (chunkedMode_ && !chunkedEnded_) {
      httpd_resp_send_chunk(req_, nullptr, 0);
      chunkedEnded_ = true;
    }
    return;
  }
  if (chunkedMode_ && !chunkedEnded_) {
    httpd_resp_send_chunk(req_, content.c_str(), content.length());
  }
}

void EspHttpServer::sendContent(const char* buf, size_t len) {
  if (!req_) return;
  if (len == 0) {
    if (chunkedMode_ && !chunkedEnded_) {
      httpd_resp_send_chunk(req_, nullptr, 0);
      chunkedEnded_ = true;
    }
    return;
  }
  if (chunkedMode_ && !chunkedEnded_ && buf) {
    httpd_resp_send_chunk(req_, buf, len);
  }
}

esp_err_t EspHttpServer::dispatchCallback(httpd_req_t* req) {
  auto* self = req ? static_cast<EspHttpServer*>(req->user_ctx) : nullptr;
  if (self) self->dispatch(req);
  return ESP_OK;
}

void EspHttpServer::dispatch(httpd_req_t* req) {
  // 1. Reset per-request state.
  req_ = req;
  uri_ = String("");
  args_.clear();
  plainBody_ = String("");
  pendingHeaders_.clear();
  contentLength_ = CONTENT_LENGTH_UNKNOWN;
  contentLengthSet_ = false;
  contentLengthStr_ = String("");
  responseSent_ = false;
  chunkedMode_ = false;
  chunkedEnded_ = false;
  upload_ = HTTPUpload{};
  method_ = req ? static_cast<HTTPMethod>(req->method) : HTTP_GET;

  if (!req) return;

  // 2. Split path / query.
  const char* rawUri = req->uri ? req->uri : "";
  const char* queryStart = std::strchr(rawUri, '?');
  if (queryStart) {
    uri_ = String(std::string(rawUri, queryStart - rawUri).c_str());
    for (const auto& pair : HttpRequestParser::parseQueryArgs(std::string_view(queryStart + 1))) {
      args_.push_back(std::make_pair(String(pair.first.c_str()), String(pair.second.c_str())));
    }
  } else {
    uri_ = String(rawUri);
  }

  const size_t contentLen = static_cast<size_t>(req->content_len);

  // 3. Match route.
  const Route* matched = nullptr;
  for (const auto& route : routes_) {
    if (route.uri == uri_ && route.method == method_) { matched = &route; break; }
  }

  if (matched) {
    if (matched->uploadHandler) {
      const String contentType = getHeaderRaw("Content-Type");
      HttpRequestParser::StreamingMultipartParser parser(
          HttpRequestParser::extractMultipartBoundary(contentType.c_str()));
      bool fileStarted = false;
      bool fileEnded = false;
      bool aborted = false;
      parser.onFileStart = [this, &fileStarted, matched, contentLen](const std::string& filename) {
        fileStarted = true;
        upload_.status = UPLOAD_FILE_START;
        upload_.filename = String(filename.c_str());
        upload_.currentSize = 0;
        upload_.totalSize = contentLen;
        if (matched->uploadHandler) matched->uploadHandler(matched->ctx);
      };
      parser.onFileData = [this, matched, contentLen](const uint8_t* data, size_t len) {
        upload_.status = UPLOAD_FILE_WRITE;
        upload_.buf = data;
        upload_.currentSize = len;
        upload_.totalSize = contentLen;
        if (matched->uploadHandler) matched->uploadHandler(matched->ctx);
      };
      parser.onFileEnd = [this, &fileEnded, matched, contentLen]() {
        fileEnded = true;
        upload_.status = UPLOAD_FILE_END;
        upload_.currentSize = 0;
        upload_.totalSize = contentLen;
        if (matched->uploadHandler) matched->uploadHandler(matched->ctx);
      };
      auto buf = std::unique_ptr<char[]>(new (std::nothrow) char[kBodyChunkSize]);
      if (!buf) {
        send(503, "text/plain", "Out of memory");
        return;
      }
      size_t remaining = contentLen;
      while (remaining > 0) {
        const size_t toRead = std::min<size_t>(kBodyChunkSize, remaining);
        const int n = httpd_req_recv(req, buf.get(), toRead);
        if (n > 0) {
          parser.feed(buf.get(), static_cast<size_t>(n));
          remaining -= static_cast<size_t>(n);
        } else if (n == HTTPD_SOCK_ERR_TIMEOUT) {
          continue;
        } else {
          aborted = true;
          break;
        }
      }
      if (aborted && fileStarted && !fileEnded && !parser.done()) {
        upload_.status = UPLOAD_FILE_ABORTED;
        upload_.currentSize = 0;
        upload_.totalSize = contentLen;
        if (matched->uploadHandler) matched->uploadHandler(matched->ctx);
      } else if (!parser.done()) {
        parser.finish();
      }
      if (matched->handler) matched->handler(matched->ctx);
    } else if (contentLen > 0 && (method_ == HTTP_POST || method_ == HTTP_PUT)) {
      const size_t toRead = std::min(contentLen, kMaxPlainBody);
      std::vector<char> bodyBuf(toRead);
      size_t received = 0;
      while (received < toRead) {
        const int n = httpd_req_recv(req, bodyBuf.data() + received, static_cast<int>(toRead - received));
        if (n > 0) received += static_cast<size_t>(n);
        else break;
      }
      plainBody_ = String(reinterpret_cast<const char*>(bodyBuf.data()), static_cast<int>(received));
      const String contentType = getHeaderRaw("Content-Type");
      if (contentType.startsWith("application/x-www-form-urlencoded")) {
        for (const auto& pair : HttpRequestParser::parseQueryArgs(std::string_view(plainBody_.c_str(), plainBody_.length()))) {
          args_.push_back(std::make_pair(String(pair.first.c_str()), String(pair.second.c_str())));
        }
      }
      if (matched->handler) matched->handler(matched->ctx);
    } else if (matched->handler) {
      matched->handler(matched->ctx);
    }
  } else {
    // 4. WebDAV-style handlers.
    bool handled = false;
    for (const auto& handler : handlers_) {
      if (handler->canRaw(*this, uri_) && method_ == HTTP_PUT) {
        HTTPRaw raw;
        raw.status = RAW_START;
        raw.buf = nullptr;
        raw.currentSize = 0;
        raw.totalSize = contentLen;
        handler->raw(*this, uri_, raw);
        auto buf = std::unique_ptr<char[]>(new (std::nothrow) char[kBodyChunkSize]);
        if (!buf) {
          HTTPRaw abortRaw;
          abortRaw.status = RAW_ABORTED;
          abortRaw.buf = nullptr;
          abortRaw.currentSize = 0;
          abortRaw.totalSize = contentLen;
          handler->raw(*this, uri_, abortRaw);
          send(503, "text/plain", "Out of memory");
          return;
        }
        size_t remaining = contentLen;
        bool aborted = false;
        while (remaining > 0) {
          const size_t toRead = std::min<size_t>(kBodyChunkSize, remaining);
          const int n = httpd_req_recv(req, buf.get(), toRead);
          if (n > 0) {
            HTTPRaw chunk;
            chunk.status = RAW_WRITE;
            chunk.buf = reinterpret_cast<const uint8_t*>(buf.get());
            chunk.currentSize = static_cast<size_t>(n);
            chunk.totalSize = contentLen;
            handler->raw(*this, uri_, chunk);
            remaining -= static_cast<size_t>(n);
          } else if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
          } else {
            aborted = true;
            break;
          }
        }
        if (aborted) {
          HTTPRaw abortRaw;
          abortRaw.status = RAW_ABORTED;
          abortRaw.buf = nullptr;
          abortRaw.currentSize = 0;
          abortRaw.totalSize = contentLen;
          handler->raw(*this, uri_, abortRaw);
        } else {
          HTTPRaw endRaw;
          endRaw.status = RAW_END;
          endRaw.buf = nullptr;
          endRaw.currentSize = 0;
          endRaw.totalSize = contentLen;
          handler->raw(*this, uri_, endRaw);
        }
        if (handler->canHandle(*this, method_, uri_)) {
          handler->handle(*this, method_, uri_);
        }
        handled = true;
        break;
      }
      if (handler->canHandle(*this, method_, uri_)) {
        handler->handle(*this, method_, uri_);
        handled = true;
        break;
      }
    }
    if (!handled) {
      // 5. Not found.
      if (notFoundHandler_) {
        notFoundHandler_(notFoundCtx_);
      } else {
        // 6. Default 404.
        send(404, "text/plain", "Not Found");
      }
    }
  }

  // 7. Terminate chunked responses.
  if (chunkedMode_ && !chunkedEnded_ && req_) {
    httpd_resp_send_chunk(req_, nullptr, 0);
    chunkedEnded_ = true;
  }
}
