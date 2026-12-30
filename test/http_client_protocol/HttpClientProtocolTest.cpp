#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "Base64Decode.h"
#include "HttpClientProtocol.h"

using net::http_proto::buildHttpRequest;
using net::http_proto::ChunkedDecoder;
using net::http_proto::ParsedUrl;
using net::http_proto::parseUrl;
using net::http_proto::resolveRedirectUrl;
using net::http_proto::ResponseHeaderParser;

static void testParseUrl() {
  {
    auto u = parseUrl("https://api.github.com/repos/dj-oyu/crosspoint-jp/releases/latest?per_page=1#top");
    assert(u.valid);
    assert(u.isHttps);
    assert(u.host == "api.github.com");
    assert(u.port == 443);
    assert(u.path == "/repos/dj-oyu/crosspoint-jp/releases/latest?per_page=1");
  }
  {
    auto u = parseUrl("http://192.168.1.44:8080/api/settings");
    assert(u.valid);
    assert(!u.isHttps);
    assert(u.host == "192.168.1.44");
    assert(u.port == 8080);
    assert(u.path == "/api/settings");
  }
  {
    auto u = parseUrl("https://example.com");
    assert(u.valid);
    assert(u.isHttps);
    assert(u.host == "example.com");
    assert(u.port == 443);
    assert(u.path == "/");
  }
  {
    auto u = parseUrl("http://[::1]:9000/test");
    assert(u.valid);
    assert(!u.isHttps);
    assert(u.host == "::1");
    assert(u.port == 9000);
    assert(u.path == "/test");
  }
  {
    assert(!parseUrl("ftp://example.com/file").valid);
    assert(!parseUrl("not-a-url").valid);
    assert(!parseUrl("https://").valid);
    assert(!parseUrl("https://example.com:99999/").valid);
    assert(!parseUrl("https://example.com:0/").valid);
  }
}

static void testResolveRedirectUrl() {
  auto base = parseUrl("https://example.com/a/b/file.bin?x=1");
  assert(resolveRedirectUrl(base, "https://cdn.example.net/z.bin") == "https://cdn.example.net/z.bin");
  assert(resolveRedirectUrl(base, "//cdn.example.net/z.bin") == "https://cdn.example.net/z.bin");
  assert(resolveRedirectUrl(base, "/other/path?q=2") == "https://example.com/other/path?q=2");
  assert(resolveRedirectUrl(base, "next.bin") == "https://example.com/a/b/next.bin");

  auto basePort = parseUrl("http://127.0.0.1:8080/dir/item");
  assert(resolveRedirectUrl(basePort, "/login") == "http://127.0.0.1:8080/login");
}

static void testBuildHttpRequest() {
  auto u = parseUrl("https://api.github.com/repos/foo/bar");
  std::string req = buildHttpRequest("GET", u, {{"User-Agent", "CrossPoint/1.0"}});
  assert(req.find("GET /repos/foo/bar HTTP/1.1\r\n") == 0);
  assert(req.find("Host: api.github.com\r\n") != std::string::npos);
  assert(req.find("User-Agent: CrossPoint/1.0\r\n") != std::string::npos);
  assert(req.find("Connection: close\r\n") != std::string::npos);
  assert(req.ends_with("\r\n\r\n"));

  auto u2 = parseUrl("http://192.168.1.44:8080/sync");
  std::string req2 = buildHttpRequest("POST", u2, {{"Content-Type", "application/json"}}, 42);
  assert(req2.find("Host: 192.168.1.44:8080\r\n") != std::string::npos);
  assert(req2.find("Content-Length: 42\r\n") != std::string::npos);
}

static void testResponseHeaderParser() {
  // Single chunk with trailing body bytes
  {
    ResponseHeaderParser p;
    const std::string raw =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: 5\r\n"
        "\r\n"
        "hello";
    const size_t consumed = p.feed(raw.data(), raw.size());
    assert(p.complete());
    assert(!p.hasError());
    assert(p.statusCode() == 200);
    assert(p.contentLength() == 5);
    assert(!p.isChunked());
    assert(p.contentType() == "application/json");
    assert(raw.substr(consumed) == "hello");
  }

  // Split right inside \r\n\r\n boundary
  {
    ResponseHeaderParser p;
    const std::string part1 = "HTTP/1.1 302 Found\r\nLocation: /new/path\r\n\r";
    const std::string part2 = "\nBODY";
    const size_t c1 = p.feed(part1.data(), part1.size());
    assert(!p.complete());
    assert(c1 == part1.size());
    const size_t c2 = p.feed(part2.data(), part2.size());
    assert(p.complete());
    assert(!p.hasError());
    assert(p.statusCode() == 302);
    assert(p.location() == "/new/path");
    assert(c2 == 1);
    assert(part2.substr(c2) == "BODY");
  }

  // Chunked header
  {
    ResponseHeaderParser p;
    const std::string raw = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n";
    p.feed(raw.data(), raw.size());
    assert(p.complete());
    assert(p.isChunked());
    assert(p.contentLength() == -1);
  }

  // Invalid status line
  {
    ResponseHeaderParser p;
    const std::string raw = "GARBAGE\r\n\r\n";
    p.feed(raw.data(), raw.size());
    assert(!p.complete());
    assert(p.hasError());
  }
}

static void testChunkedDecoder() {
  const std::string stream =
      "5;ext=1\r\nhello\r\n"
      "6\r\n world\r\n"
      "0\r\n"
      "X-Trailer: ok\r\n"
      "\r\n";

  // All at once
  {
    ChunkedDecoder dec;
    std::string out;
    bool ok = dec.feed(reinterpret_cast<const uint8_t*>(stream.data()), stream.size(),
                       [&](const uint8_t* p, size_t n) { out.append(reinterpret_cast<const char*>(p), n); });
    assert(ok);
    assert(dec.done());
    assert(!dec.hasError());
    assert(out == "hello world");
  }

  // Byte-by-byte
  {
    ChunkedDecoder dec;
    std::string out;
    for (size_t i = 0; i < stream.size(); ++i) {
      const uint8_t b = static_cast<uint8_t>(stream[i]);
      bool ok = dec.feed(&b, 1, [&](const uint8_t* p, size_t n) { out.append(reinterpret_cast<const char*>(p), n); });
      assert(ok);
    }
    assert(dec.done());
    assert(out == "hello world");
  }

  // Malformed chunk size
  {
    ChunkedDecoder dec;
    const std::string bad = "ZZ\r\n";
    bool ok = dec.feed(reinterpret_cast<const uint8_t*>(bad.data()), bad.size(),
                       [](const uint8_t*, size_t) {});
    assert(!ok);
    assert(dec.hasError());
  }
}

static void testBase64Decode() {
  std::string out;
  assert(obfuscation::decodeBase64("", 0, out) && out.empty());
  assert(obfuscation::decodeBase64("aA==", 4, out) && out == "h");
  assert(obfuscation::decodeBase64("aGVsbG8=", 8, out) && out == "hello");
  assert(obfuscation::decodeBase64("dGVzdDEyMw==", 12, out) && out == "test123");
  assert(obfuscation::decodeBase64("aGVs\nbG8=\r\n", 11, out) && out == "hello");
  assert(!obfuscation::decodeBase64("abc!def=", 8, out));
  assert(!obfuscation::decodeBase64("a===", 4, out));
  assert(!obfuscation::decodeBase64("a", 1, out));
  assert(!obfuscation::decodeBase64("a=b=", 4, out));
  assert(obfuscation::encodeBase64("") == "");
  assert(obfuscation::encodeBase64("h") == "aA==");
  assert(obfuscation::encodeBase64("hello") == "aGVsbG8=");
  assert(obfuscation::encodeBase64("test123") == "dGVzdDEyMw==");
}

int main() {
  testParseUrl();
  testResolveRedirectUrl();
  testBuildHttpRequest();
  testResponseHeaderParser();
  testChunkedDecoder();
  testBase64Decode();
  std::puts("HttpClientProtocolTest: ALL PASSED");
  return 0;
}
