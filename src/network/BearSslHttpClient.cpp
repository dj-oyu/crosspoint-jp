#include "BearSslHttpClient.h"

#include <Logging.h>
#include <ScratchArena.h>
#include <bearssl.h>
#include <esp_random.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <new>

#include "BearSslAnchors.h"

extern "C" {
static int espHardwareSeeder(const br_prng_class** ctx) {
  uint8_t seed[32];
  esp_fill_random(seed, sizeof(seed));
  (*ctx)->update(ctx, seed, sizeof(seed));
  return 1;
}

br_prng_seeder br_prng_seeder_system(const char** name) {
  if (name) {
    *name = "esp_fill_random";
  }
  return &espHardwareSeeder;
}
}  // extern "C"

namespace net {

namespace {

// Asymmetric TLS record buffers:
// GitHub release CDN sends full 16,408-byte TLS records; client requests are <1.5 KB.
constexpr size_t kTlsInBufSize = 16384 + 325;  // BR_SSL_BUFSIZE_INPUT
constexpr size_t kTlsOutBufSize = 2048 + 85;   // 2 KB plaintext + TLS record overhead
constexpr size_t kHdrRecvChunk = 1024;

// Ordered modern-first cipher suites (no CBC, no DES, no Camellia, no server code).
constexpr uint16_t kClientSuites[] = {
    BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
    BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
    BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
    BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
    BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
    BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
};

// Custom X.509 time check: validates certificate dates only when system clock
// looks synced (after 2023-11-14). Signature, chain, hostname, and pinned root
// CA verification are always strictly enforced.
int x509TimeCheck(void* /*tctx*/, uint32_t not_before_days, uint32_t not_before_seconds, uint32_t not_after_days,
                  uint32_t not_after_seconds) {
  const time_t now = std::time(nullptr);
  constexpr time_t kMinValidEpoch = 1700000000;
  if (now < kMinValidEpoch) {
    return 0;  // clock not synced via NTP yet
  }
  const uint32_t days = static_cast<uint32_t>(now / 86400) + 719528U;
  const uint32_t seconds = static_cast<uint32_t>(now % 86400);
  if (days < not_before_days || (days == not_before_days && seconds < not_before_seconds)) {
    return -1;
  }
  if (days > not_after_days || (days == not_after_days && seconds > not_after_seconds)) {
    return 1;
  }
  return 0;
}

void initMinimalClientProfile(br_ssl_client_context* cc, br_x509_minimal_context* xc,
                              const br_x509_trust_anchor* anchors, size_t anchorCount) {
  br_ssl_client_zero(cc);
  br_ssl_engine_set_versions(&cc->eng, BR_TLS12, BR_TLS12);

  br_x509_minimal_init(xc, &br_sha256_vtable, anchors, anchorCount);
  br_x509_minimal_set_rsa(xc, &br_rsa_i31_pkcs1_vrfy);
  br_x509_minimal_set_ecdsa(xc, &br_ec_all_m31, &br_ecdsa_i31_vrfy_asn1);
  br_x509_minimal_set_hash(xc, br_sha256_ID, &br_sha256_vtable);
  br_x509_minimal_set_hash(xc, br_sha384_ID, &br_sha384_vtable);
  br_x509_minimal_set_hash(xc, br_sha512_ID, &br_sha512_vtable);
  br_x509_minimal_set_hash(xc, br_sha1_ID, &br_sha1_vtable);
  br_x509_minimal_set_time_callback(xc, nullptr, &x509TimeCheck);

  br_ssl_engine_set_rsavrfy(&cc->eng, &br_rsa_i31_pkcs1_vrfy);
  br_ssl_engine_set_ec(&cc->eng, &br_ec_all_m31);
  br_ssl_engine_set_ecdsa(&cc->eng, &br_ecdsa_i31_vrfy_asn1);
  br_ssl_engine_set_x509(&cc->eng, &xc->vtable);

  br_ssl_engine_set_suites(&cc->eng, kClientSuites, sizeof(kClientSuites) / sizeof(kClientSuites[0]));
  br_ssl_engine_set_hash(&cc->eng, br_sha256_ID, &br_sha256_vtable);
  br_ssl_engine_set_hash(&cc->eng, br_sha384_ID, &br_sha384_vtable);
  br_ssl_engine_set_prf_sha256(&cc->eng, &br_tls12_sha256_prf);
  br_ssl_engine_set_prf_sha384(&cc->eng, &br_tls12_sha384_prf);

  br_ssl_engine_set_gcm(&cc->eng, &br_sslrec_in_gcm_vtable, &br_sslrec_out_gcm_vtable);
  br_ssl_engine_set_aes_ctr(&cc->eng, &br_aes_small_ctr_vtable);
  br_ssl_engine_set_ghash(&cc->eng, &br_ghash_ctmul32);

  br_ssl_engine_set_chapol(&cc->eng, &br_sslrec_in_chapol_vtable, &br_sslrec_out_chapol_vtable);
  br_ssl_engine_set_chacha20(&cc->eng, &br_chacha20_ct_run);
  br_ssl_engine_set_poly1305(&cc->eng, &br_poly1305_ctmul32_run);
}

void applySocketTimeout(int fd, uint32_t timeoutMs) {
  struct timeval tv;
  tv.tv_sec = static_cast<time_t>(timeoutMs / 1000);
  tv.tv_usec = static_cast<suseconds_t>((timeoutMs % 1000) * 1000);
  lwip_setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  lwip_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

}  // namespace

struct BearSslHttpClient::Workspace {
  br_ssl_client_context sc;
  br_x509_minimal_context xc;
  br_sslio_context ioc;
  alignas(8) unsigned char inBuf[kTlsInBufSize];
  alignas(8) unsigned char outBuf[kTlsOutBufSize];
  char hdrBuf[kHdrRecvChunk];
  uint8_t chunkTmp[512];
};

BearSslHttpClient::~BearSslHttpClient() { close(); }

void BearSslHttpClient::setExternalBuffer(uint8_t* buf, size_t size) {
  extBuf_ = buf;
  extBufSize_ = size;
}

bool BearSslHttpClient::acquireWorkspace() {
  if (ws_) return true;

  // 1. Prefer caller-supplied external buffer (e.g. borrowed 48 KB framebuffer).
  if (extBuf_ && extBufSize_ >= sizeof(Workspace) + alignof(Workspace)) {
    uintptr_t addr = reinterpret_cast<uintptr_t>(extBuf_);
    const uintptr_t aligned = (addr + alignof(Workspace) - 1) & ~(static_cast<uintptr_t>(alignof(Workspace) - 1));
    if (aligned + sizeof(Workspace) <= addr + extBufSize_) {
      ws_ = reinterpret_cast<Workspace*>(aligned);
      wsOwnedHeap_ = false;
      wsFromArena_ = false;
      return true;
    }
  }

  // 2. Fallback to globalScratchArena() if attached and has enough room.
  auto& arena = globalScratchArena();
  if (arena.isInitialized() && arena.remaining() >= sizeof(Workspace) + alignof(Workspace)) {
    arenaSavedOffset_ = arena.used();
    void* mem = arena.alloc(sizeof(Workspace), alignof(Workspace));
    if (mem) {
      ws_ = static_cast<Workspace*>(mem);
      wsOwnedHeap_ = false;
      wsFromArena_ = true;
      return true;
    }
  }

  // 3. Final fallback: single RAII heap allocation.
  void* mem = std::malloc(sizeof(Workspace));
  if (!mem) {
    LOG_ERR("BSSL", "OOM allocating %u byte TLS workspace", static_cast<unsigned>(sizeof(Workspace)));
    return false;
  }
  ws_ = static_cast<Workspace*>(mem);
  wsOwnedHeap_ = true;
  wsFromArena_ = false;
  return true;
}

void BearSslHttpClient::releaseWorkspace() {
  if (!ws_) return;
  if (wsOwnedHeap_) {
    std::free(ws_);
  } else if (wsFromArena_) {
    globalScratchArena().rewind(arenaSavedOffset_);
  }
  ws_ = nullptr;
  wsOwnedHeap_ = false;
  wsFromArena_ = false;
  arenaSavedOffset_ = 0;
}

int BearSslHttpClient::sockReadCb(void* ctx, unsigned char* buf, size_t len) {
  auto* self = static_cast<BearSslHttpClient*>(ctx);
  if (self->sock_ < 0) return -1;
  const int r = lwip_recv(self->sock_, buf, len, 0);
  if (r <= 0) {
    return -1;
  }
  return r;
}

int BearSslHttpClient::sockWriteCb(void* ctx, const unsigned char* buf, size_t len) {
  auto* self = static_cast<BearSslHttpClient*>(ctx);
  if (self->sock_ < 0) return -1;
  const int w = lwip_send(self->sock_, buf, len, 0);
  if (w <= 0) {
    return -1;
  }
  return w;
}

int BearSslHttpClient::openTcp(const std::string& host, uint16_t port, uint32_t timeoutMs) {
  struct addrinfo hints = {};
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;

  char portStr[8];
  std::snprintf(portStr, sizeof(portStr), "%u", static_cast<unsigned>(port));

  struct addrinfo* res = nullptr;
  const int gai = lwip_getaddrinfo(host.c_str(), portStr, &hints, &res);
  if (gai != 0 || !res) {
    LOG_ERR("BSSL", "DNS resolve failed for %s (gai=%d)", host.c_str(), gai);
    return ERR_DNS;
  }

  int fd = lwip_socket(res->ai_family, res->ai_socktype, res->ai_protocol);
  if (fd < 0) {
    lwip_freeaddrinfo(res);
    return ERR_SOCKET;
  }

  applySocketTimeout(fd, timeoutMs);

  const int rc = lwip_connect(fd, res->ai_addr, res->ai_addrlen);
  lwip_freeaddrinfo(res);
  if (rc != 0) {
    LOG_ERR("BSSL", "connect failed to %s:%u (errno=%d)", host.c_str(), static_cast<unsigned>(port), errno);
    lwip_close(fd);
    return (errno == ETIMEDOUT || errno == EAGAIN) ? ERR_TIMEOUT : ERR_CONNECT;
  }

  sock_ = fd;
  return OK;
}

bool BearSslHttpClient::initTls(const std::string& host) {
  if (!acquireWorkspace()) {
    return false;
  }

  initMinimalClientProfile(&ws_->sc, &ws_->xc, bearssl_anchors::kTrustAnchors, bearssl_anchors::kTrustAnchorCount);

  uint8_t entropy[32];
  esp_fill_random(entropy, sizeof(entropy));
  br_ssl_engine_inject_entropy(&ws_->sc.eng, entropy, sizeof(entropy));

  br_ssl_engine_set_buffers_bidi(&ws_->sc.eng, ws_->inBuf, sizeof(ws_->inBuf), ws_->outBuf, sizeof(ws_->outBuf));

  if (!br_ssl_client_reset(&ws_->sc, host.c_str(), 0)) {
    lastTlsError_ = br_ssl_engine_last_error(&ws_->sc.eng);
    LOG_ERR("BSSL", "client_reset failed (err=%d)", lastTlsError_);
    return false;
  }

  br_sslio_init(&ws_->ioc, &ws_->sc.eng, &sockReadCb, this, &sockWriteCb, this);
  return true;
}

bool BearSslHttpClient::sendAll(const uint8_t* data, size_t len) {
  if (isHttps_) {
    if (br_sslio_write_all(&ws_->ioc, data, len) != 0) {
      lastTlsError_ = br_ssl_engine_last_error(&ws_->sc.eng);
      return false;
    }
    if (br_sslio_flush(&ws_->ioc) != 0) {
      lastTlsError_ = br_ssl_engine_last_error(&ws_->sc.eng);
      return false;
    }
    return true;
  }

  size_t sent = 0;
  while (sent < len) {
    const int w = lwip_send(sock_, data + sent, len - sent, 0);
    if (w <= 0) return false;
    sent += static_cast<size_t>(w);
  }
  return true;
}

int BearSslHttpClient::recvRaw(uint8_t* buf, size_t len) {
  if (isHttps_) {
    const int r = br_sslio_read(&ws_->ioc, buf, len);
    if (r < 0) {
      const int err = br_ssl_engine_last_error(&ws_->sc.eng);
      if (err == BR_ERR_OK) {
        return 0;  // clean close_notify
      }
      lastTlsError_ = err;
      LOG_ERR("BSSL", "TLS read error: %d", err);
      return -1;
    }
    return r;
  }

  const int r = lwip_recv(sock_, buf, len, 0);
  if (r < 0) {
    LOG_ERR("BSSL", "TCP recv error (errno=%d)", errno);
    return -1;
  }
  return r;
}

int BearSslHttpClient::request(const std::string& method, const http_proto::ParsedUrl& url,
                               const std::vector<std::pair<std::string, std::string>>& headers, const uint8_t* body,
                               size_t bodyLen, uint32_t timeoutMs) {
  close();
  if (!url.valid || url.host.empty()) {
    return ERR_BAD_URL;
  }

  timeoutMs_ = timeoutMs;
  isHttps_ = url.isHttps;
  lastTlsError_ = 0;
  headerParser_.reset();
  chunkedDecoder_.reset();
  pendingBody_.clear();
  pendingOffset_ = 0;
  decodedOverflow_.clear();
  decodedOffset_ = 0;
  bodyBytesRead_ = 0;
  bodyComplete_ = false;

  const int tcpErr = openTcp(url.host, url.port, timeoutMs);
  if (tcpErr != OK) {
    return tcpErr;
  }

  if (isHttps_ && !initTls(url.host)) {
    const int err = lastTlsError_ != 0 ? lastTlsError_ : (ws_ ? ERR_TLS_HANDSHAKE : ERR_OOM);
    close();
    return err;
  }

  // Ensure workspace exists for hdrBuf even on plain http:// (keeps 1 KB off loopTask stack).
  if (!acquireWorkspace()) {
    close();
    return ERR_OOM;
  }

  const std::string req = http_proto::buildHttpRequest(method, url, headers, bodyLen);
  if (!sendAll(reinterpret_cast<const uint8_t*>(req.data()), req.size())) {
    const int err = (isHttps_ && lastTlsError_ != 0) ? lastTlsError_ : ERR_WRITE;
    close();
    return err;
  }

  if (body && bodyLen > 0) {
    if (!sendAll(body, bodyLen)) {
      const int err = (isHttps_ && lastTlsError_ != 0) ? lastTlsError_ : ERR_WRITE;
      close();
      return err;
    }
  }

  // Read and parse HTTP response headers using workspace buffer (saves 1 KB stack).
  char* hdrBuf = ws_->hdrBuf;
  while (!headerParser_.complete()) {
    const int r = recvRaw(reinterpret_cast<uint8_t*>(hdrBuf), kHdrRecvChunk);
    if (r <= 0) {
      const int err = (isHttps_ && lastTlsError_ != 0) ? lastTlsError_ : ERR_READ;
      close();
      return err;
    }
    const size_t consumed = headerParser_.feed(hdrBuf, static_cast<size_t>(r));
    if (headerParser_.hasError()) {
      close();
      return ERR_HEADER;
    }
    if (headerParser_.complete() && consumed < static_cast<size_t>(r)) {
      pendingBody_.assign(hdrBuf + consumed, static_cast<size_t>(r) - consumed);
    }
  }

  if (headerParser_.contentLength() == 0 && !headerParser_.isChunked()) {
    bodyComplete_ = true;
  }

  return OK;
}

int BearSslHttpClient::readBody(uint8_t* out, size_t maxLen) {
  if (bodyComplete_ || maxLen == 0) return 0;

  // Bounded read if Content-Length is known.
  const int64_t expected = headerParser_.contentLength();
  if (!headerParser_.isChunked() && expected >= 0) {
    const int64_t remaining = expected - bodyBytesRead_;
    if (remaining <= 0) {
      bodyComplete_ = true;
      return 0;
    }
    if (static_cast<int64_t>(maxLen) > remaining) {
      maxLen = static_cast<size_t>(remaining);
    }
  }

  // Serve any previously decoded chunked overflow first.
  if (decodedOffset_ < decodedOverflow_.size()) {
    const size_t avail = decodedOverflow_.size() - decodedOffset_;
    const size_t take = std::min(maxLen, avail);
    std::memcpy(out, decodedOverflow_.data() + decodedOffset_, take);
    decodedOffset_ += take;
    if (decodedOffset_ >= decodedOverflow_.size()) {
      decodedOverflow_.clear();
      decodedOffset_ = 0;
    }
    bodyBytesRead_ += static_cast<int64_t>(take);
    return static_cast<int>(take);
  }

  auto consumeChunked = [&](const uint8_t* src, size_t srcLen) -> int {
    size_t written = 0;
    bool ok = chunkedDecoder_.feed(src, srcLen, [&](const uint8_t* p, size_t n) {
      if (written < maxLen) {
        const size_t take = std::min(maxLen - written, n);
        std::memcpy(out + written, p, take);
        written += take;
        if (take < n) {
          decodedOverflow_.append(reinterpret_cast<const char*>(p + take), n - take);
        }
      } else {
        decodedOverflow_.append(reinterpret_cast<const char*>(p), n);
      }
    });
    if (!ok) return ERR_READ;
    if (chunkedDecoder_.done() && decodedOffset_ >= decodedOverflow_.size()) {
      bodyComplete_ = true;
    }
    bodyBytesRead_ += static_cast<int64_t>(written);
    return static_cast<int>(written);
  };

  // Serve leftover raw bytes from header read packet first.
  if (pendingOffset_ < pendingBody_.size()) {
    if (headerParser_.isChunked()) {
      std::string rawChunk = std::move(pendingBody_);
      const size_t off = pendingOffset_;
      pendingBody_.clear();
      pendingOffset_ = 0;
      return consumeChunked(reinterpret_cast<const uint8_t*>(rawChunk.data() + off), rawChunk.size() - off);
    }
    const uint8_t* src = reinterpret_cast<const uint8_t*>(pendingBody_.data() + pendingOffset_);
    const size_t avail = pendingBody_.size() - pendingOffset_;
    const size_t take = std::min(maxLen, avail);
    std::memcpy(out, src, take);
    pendingOffset_ += take;
    if (pendingOffset_ >= pendingBody_.size()) {
      pendingBody_.clear();
      pendingOffset_ = 0;
    }
    bodyBytesRead_ += static_cast<int64_t>(take);
    if (expected >= 0 && bodyBytesRead_ >= expected) {
      bodyComplete_ = true;
    }
    return static_cast<int>(take);
  }

  if (headerParser_.isChunked()) {
    // Loop until we produce at least 1 decoded byte or hit EOF/error.
    uint8_t* tmp = ws_->chunkTmp;
    while (!chunkedDecoder_.done()) {
      const int r = recvRaw(tmp, sizeof(ws_->chunkTmp));
      if (r < 0) return ERR_READ;
      if (r == 0) {
        bodyComplete_ = chunkedDecoder_.done();
        return chunkedDecoder_.done() ? 0 : ERR_READ;
      }
      const int produced = consumeChunked(tmp, static_cast<size_t>(r));
      if (produced < 0) return produced;
      if (produced > 0) return produced;
    }
    bodyComplete_ = true;
    return 0;
  }

  const int r = recvRaw(out, maxLen);
  if (r < 0) return ERR_READ;
  if (r == 0) {
    bodyComplete_ = (expected < 0) || (bodyBytesRead_ >= expected);
    return 0;
  }
  bodyBytesRead_ += r;
  if (expected >= 0 && bodyBytesRead_ >= expected) {
    bodyComplete_ = true;
  }
  return r;
}

void BearSslHttpClient::close() {
  if (sock_ >= 0) {
    lwip_close(sock_);
    sock_ = -1;
  }
  releaseWorkspace();
  pendingBody_.clear();
  pendingOffset_ = 0;
  decodedOverflow_.clear();
  decodedOffset_ = 0;
  isHttps_ = false;
}

}  // namespace net
