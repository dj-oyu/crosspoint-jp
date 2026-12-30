#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "HttpClientProtocol.h"

namespace net {

/**
 * Lightweight LwIP BSD socket + BearSSL TLS 1.2 HTTP/1.1 client.
 *
 * Uses minimal pinned root CA Trust Anchors in .rodata
 * (src/network/BearSslAnchors.generated.h) and asymmetric TLS record buffers
 * (16 KB in + 2 KB out) placed inside an external buffer (e.g. borrowed
 * framebuffer), globalScratchArena(), or a single RAII heap allocation.
 *
 * Not thread-safe (single-threaded network path on ESP32-C3).
 */
class BearSslHttpClient {
 public:
  // Error codes returned by connect() / read() / write().
  // Positive values = BearSSL engine error (br_ssl_engine_last_error).
  // Negative values = socket / protocol / memory errors.
  enum Error {
    OK = 0,
    ERR_BAD_URL = -1,
    ERR_DNS = -2,
    ERR_SOCKET = -3,
    ERR_CONNECT = -4,
    ERR_TIMEOUT = -5,
    ERR_OOM = -6,
    ERR_WRITE = -7,
    ERR_READ = -8,
    ERR_HEADER = -9,
    ERR_CLOSED = -10,
    ERR_TLS_HANDSHAKE = -11,
  };

  BearSslHttpClient() = default;
  ~BearSslHttpClient();

  BearSslHttpClient(const BearSslHttpClient&) = delete;
  BearSslHttpClient& operator=(const BearSslHttpClient&) = delete;

  // Optional caller-provided workspace (e.g., GfxRenderer::borrowFrameBuffer()).
  // Must remain valid until close().
  void setExternalBuffer(uint8_t* buf, size_t size);

  // Opens a TCP (and TLS if https://) connection, sends the HTTP/1.1 request,
  // and parses the response headers. Returns OK on success.
  int request(const std::string& method, const http_proto::ParsedUrl& url,
              const std::vector<std::pair<std::string, std::string>>& headers, const uint8_t* body, size_t bodyLen,
              uint32_t timeoutMs);

  // Reads decoded response body bytes (automatically handles Content-Length,
  // Transfer-Encoding: chunked, and close-delimited bodies).
  // Returns >0 bytes read, 0 on clean EOF, or <0 on error.
  int readBody(uint8_t* out, size_t maxLen);

  int statusCode() const { return headerParser_.statusCode(); }
  int64_t contentLength() const { return headerParser_.contentLength(); }
  bool isChunked() const { return headerParser_.isChunked(); }
  const std::string& location() const { return headerParser_.location(); }
  const std::string& contentType() const { return headerParser_.contentType(); }
  bool isComplete() const { return bodyComplete_; }

  int lastTlsError() const { return lastTlsError_; }

  void close();

 private:
  struct Workspace;

  bool acquireWorkspace();
  void releaseWorkspace();

  int openTcp(const std::string& host, uint16_t port, uint32_t timeoutMs);
  bool initTls(const std::string& host);

  int transportRead(uint8_t* buf, size_t len);
  int transportWrite(const uint8_t* buf, size_t len);
  bool sendAll(const uint8_t* data, size_t len);

  // Pulls raw HTTP response bytes (plain socket or decrypted BearSSL stream).
  int recvRaw(uint8_t* buf, size_t len);

  static int sockReadCb(void* ctx, unsigned char* buf, size_t len);
  static int sockWriteCb(void* ctx, const unsigned char* buf, size_t len);

  int sock_ = -1;
  bool isHttps_ = false;
  uint32_t timeoutMs_ = 15000;
  int lastTlsError_ = 0;

  uint8_t* extBuf_ = nullptr;
  size_t extBufSize_ = 0;
  Workspace* ws_ = nullptr;
  bool wsOwnedHeap_ = false;
  bool wsFromArena_ = false;
  size_t arenaSavedOffset_ = 0;

  http_proto::ResponseHeaderParser headerParser_;
  http_proto::ChunkedDecoder chunkedDecoder_;

  // Small leftover buffer for raw body bytes that arrived in the same packet
  // as the end of the HTTP response headers.
  std::string pendingBody_;
  size_t pendingOffset_ = 0;

  // Decoded chunked bytes that didn't fit in the caller's readBody() buffer.
  std::string decodedOverflow_;
  size_t decodedOffset_ = 0;

  int64_t bodyBytesRead_ = 0;
  bool bodyComplete_ = false;
};

}  // namespace net
