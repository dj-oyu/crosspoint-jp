#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace net::http_proto {

struct ParsedUrl {
  bool valid = false;
  bool isHttps = false;
  std::string host;
  uint16_t port = 0;
  std::string path;  // always begins with '/', includes ?query (strips #fragment)
};

inline bool equalsIgnoreCase(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

inline std::string toLowerCopy(const std::string& s) {
  std::string out = s;
  for (char& c : out) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return out;
}

inline std::string trimCopy(const std::string& s) {
  size_t start = 0;
  while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
    ++start;
  }
  size_t end = s.size();
  while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
    --end;
  }
  return s.substr(start, end - start);
}

inline ParsedUrl parseUrl(const std::string& rawUrl) {
  ParsedUrl out;
  std::string url = trimCopy(rawUrl);
  const size_t schemeEnd = url.find("://");
  if (schemeEnd == std::string::npos) {
    return out;
  }

  const std::string scheme = toLowerCopy(url.substr(0, schemeEnd));
  if (scheme == "https") {
    out.isHttps = true;
    out.port = 443;
  } else if (scheme == "http") {
    out.isHttps = false;
    out.port = 80;
  } else {
    return out;
  }

  const size_t authStart = schemeEnd + 3;
  const size_t pathStart = url.find_first_of("/?#", authStart);
  const std::string authority =
      (pathStart == std::string::npos) ? url.substr(authStart) : url.substr(authStart, pathStart - authStart);
  if (authority.empty()) {
    return out;
  }

  // Strip userinfo if present (not used by client).
  const size_t atPos = authority.rfind('@');
  const std::string hostPort = (atPos == std::string::npos) ? authority : authority.substr(atPos + 1);
  if (hostPort.empty()) {
    return out;
  }

  if (hostPort.front() == '[') {
    const size_t closeBracket = hostPort.find(']');
    if (closeBracket == std::string::npos || closeBracket == 1) {
      return out;
    }
    out.host = hostPort.substr(1, closeBracket - 1);
    if (closeBracket + 1 < hostPort.size()) {
      if (hostPort[closeBracket + 1] != ':') return out;
      const std::string portStr = hostPort.substr(closeBracket + 2);
      if (portStr.empty()) return out;
      uint32_t portVal = 0;
      for (char c : portStr) {
        if (c < '0' || c > '9') return out;
        portVal = portVal * 10 + static_cast<uint32_t>(c - '0');
        if (portVal > 65535) return out;
      }
      if (portVal == 0) return out;
      out.port = static_cast<uint16_t>(portVal);
    }
  } else {
    const size_t colonPos = hostPort.rfind(':');
    if (colonPos != std::string::npos) {
      out.host = hostPort.substr(0, colonPos);
      const std::string portStr = hostPort.substr(colonPos + 1);
      if (out.host.empty() || portStr.empty()) return out;
      uint32_t portVal = 0;
      for (char c : portStr) {
        if (c < '0' || c > '9') return out;
        portVal = portVal * 10 + static_cast<uint32_t>(c - '0');
        if (portVal > 65535) return out;
      }
      if (portVal == 0) return out;
      out.port = static_cast<uint16_t>(portVal);
    } else {
      out.host = hostPort;
    }
  }

  if (out.host.empty()) {
    return out;
  }

  if (pathStart == std::string::npos) {
    out.path = "/";
  } else {
    std::string rest = url.substr(pathStart);
    const size_t hashPos = rest.find('#');
    if (hashPos != std::string::npos) {
      rest.resize(hashPos);
    }
    if (rest.empty()) {
      out.path = "/";
    } else if (rest.front() == '?') {
      out.path = "/" + rest;
    } else {
      out.path = rest;
    }
  }

  out.valid = true;
  return out;
}

inline std::string resolveRedirectUrl(const ParsedUrl& base, const std::string& locationRaw) {
  const std::string location = trimCopy(locationRaw);
  if (location.empty()) return "";

  if (location.find("://") != std::string::npos) {
    return location;
  }

  const std::string scheme = base.isHttps ? "https" : "http";
  const bool isDefaultPort = (base.isHttps && base.port == 443) || (!base.isHttps && base.port == 80);
  const std::string hostFmt = (base.host.find(':') != std::string::npos) ? ("[" + base.host + "]") : base.host;
  const std::string origin = scheme + "://" + hostFmt + (isDefaultPort ? "" : (":" + std::to_string(base.port)));

  if (location.size() >= 2 && location[0] == '/' && location[1] == '/') {
    return scheme + ":" + location;
  }

  if (location[0] == '/') {
    return origin + location;
  }

  // Relative path against base.path directory.
  const size_t queryPos = base.path.find('?');
  const std::string basePathNoQuery = (queryPos == std::string::npos) ? base.path : base.path.substr(0, queryPos);
  const size_t lastSlash = basePathNoQuery.rfind('/');
  const std::string dir = (lastSlash == std::string::npos) ? "/" : basePathNoQuery.substr(0, lastSlash + 1);
  return origin + dir + location;
}

inline std::string buildHttpRequest(const std::string& method, const ParsedUrl& url,
                                    const std::vector<std::pair<std::string, std::string>>& headers = {},
                                    size_t bodyLen = 0) {
  const bool isDefaultPort = (url.isHttps && url.port == 443) || (!url.isHttps && url.port == 80);
  const std::string hostFmt = (url.host.find(':') != std::string::npos) ? ("[" + url.host + "]") : url.host;
  const std::string hostHeader = isDefaultPort ? hostFmt : (hostFmt + ":" + std::to_string(url.port));

  bool hasHost = false;
  bool hasConnection = false;
  bool hasContentLength = false;
  for (const auto& kv : headers) {
    if (equalsIgnoreCase(kv.first, "Host")) hasHost = true;
    if (equalsIgnoreCase(kv.first, "Connection")) hasConnection = true;
    if (equalsIgnoreCase(kv.first, "Content-Length")) hasContentLength = true;
  }

  std::string req;
  req.reserve(256 + url.path.size());
  req += method;
  req += ' ';
  req += url.path.empty() ? "/" : url.path;
  req += " HTTP/1.1\r\n";

  if (!hasHost) {
    req += "Host: ";
    req += hostHeader;
    req += "\r\n";
  }
  for (const auto& kv : headers) {
    req += kv.first;
    req += ": ";
    req += kv.second;
    req += "\r\n";
  }
  if (bodyLen > 0 && !hasContentLength) {
    req += "Content-Length: ";
    req += std::to_string(bodyLen);
    req += "\r\n";
  }
  if (!hasConnection) {
    req += "Connection: close\r\n";
  }
  req += "\r\n";
  return req;
}

class ResponseHeaderParser {
 public:
  static constexpr size_t kMaxHeaderBytes = 8192;

  // Feeds bytes from an HTTP/1.1 response stream.
  // Returns the number of bytes consumed from `data` (stopping immediately after \r\n\r\n).
  // Once complete(), remaining bytes in `data` belong to the response body.
  size_t feed(const char* data, size_t len) {
    if (done_ || error_ || data == nullptr || len == 0) {
      return 0;
    }

    const size_t prevSize = buf_.size();
    const size_t room = (prevSize < kMaxHeaderBytes) ? (kMaxHeaderBytes - prevSize) : 0;
    const size_t toAppend = std::min(len, room);
    if (toAppend == 0) {
      error_ = true;
      return 0;
    }

    buf_.append(data, toAppend);

    const size_t headerEnd = buf_.find("\r\n\r\n");
    if (headerEnd == std::string::npos) {
      if (buf_.size() >= kMaxHeaderBytes) {
        error_ = true;
      }
      return toAppend;
    }

    const size_t totalHeaderLen = headerEnd + 4;
    const size_t consumedFromChunk = (totalHeaderLen > prevSize) ? (totalHeaderLen - prevSize) : 0;

    if (!parseHeaders(buf_.substr(0, headerEnd))) {
      error_ = true;
      return consumedFromChunk;
    }

    done_ = true;
    buf_.clear();
    return consumedFromChunk;
  }

  bool complete() const { return done_; }
  bool hasError() const { return error_; }
  int statusCode() const { return statusCode_; }
  int64_t contentLength() const { return contentLength_; }  // -1 if absent
  bool isChunked() const { return chunked_; }
  const std::string& location() const { return location_; }
  const std::string& contentType() const { return contentType_; }

  void reset() {
    buf_.clear();
    done_ = false;
    error_ = false;
    statusCode_ = 0;
    contentLength_ = -1;
    chunked_ = false;
    location_.clear();
    contentType_.clear();
  }

 private:
  bool parseHeaders(const std::string& raw) {
    const size_t firstLineEnd = raw.find("\r\n");
    const std::string statusLine = (firstLineEnd == std::string::npos) ? raw : raw.substr(0, firstLineEnd);

    // Must start with "HTTP/1.x NNN"
    if (statusLine.size() < 12 || statusLine.compare(0, 7, "HTTP/1.") != 0 || statusLine[8] != ' ') {
      return false;
    }
    int code = 0;
    for (size_t i = 9; i < 12; ++i) {
      if (statusLine[i] < '0' || statusLine[i] > '9') return false;
      code = code * 10 + (statusLine[i] - '0');
    }
    statusCode_ = code;

    if (firstLineEnd == std::string::npos) {
      return true;
    }

    size_t pos = firstLineEnd + 2;
    while (pos < raw.size()) {
      const size_t next = raw.find("\r\n", pos);
      const std::string line = (next == std::string::npos) ? raw.substr(pos) : raw.substr(pos, next - pos);
      const size_t colon = line.find(':');
      if (colon != std::string::npos) {
        const std::string name = toLowerCopy(trimCopy(line.substr(0, colon)));
        const std::string value = trimCopy(line.substr(colon + 1));
        if (name == "content-length") {
          int64_t val = 0;
          bool validNum = !value.empty();
          for (char c : value) {
            if (c < '0' || c > '9') {
              validNum = false;
              break;
            }
            val = val * 10 + (c - '0');
          }
          if (validNum) contentLength_ = val;
        } else if (name == "transfer-encoding") {
          if (toLowerCopy(value).find("chunked") != std::string::npos) {
            chunked_ = true;
          }
        } else if (name == "location") {
          location_ = value;
        } else if (name == "content-type") {
          contentType_ = value;
        }
      }
      if (next == std::string::npos) break;
      pos = next + 2;
    }

    return true;
  }

  std::string buf_;
  bool done_ = false;
  bool error_ = false;
  int statusCode_ = 0;
  int64_t contentLength_ = -1;
  bool chunked_ = false;
  std::string location_;
  std::string contentType_;
};

class ChunkedDecoder {
 public:
  // Decodes HTTP/1.1 Transfer-Encoding: chunked bytes into `out`.
  // Returns true on success (including partial progress); false on malformed framing.
  template <typename Sink>
  bool feed(const uint8_t* data, size_t len, Sink&& sink) {
    if (error_) return false;
    if (done_ || data == nullptr || len == 0) return true;

    size_t i = 0;
    while (i < len && !done_) {
      const uint8_t b = data[i];
      switch (state_) {
        case State::Size: {
          if (b == '\r') {
            if (!haveDigit_) {
              error_ = true;
              return false;
            }
            state_ = State::SizeLf;
            ++i;
          } else if (b == ';') {
            if (!haveDigit_) {
              error_ = true;
              return false;
            }
            state_ = State::Extension;
            ++i;
          } else {
            const int d = hexDigit(b);
            if (d < 0) {
              error_ = true;
              return false;
            }
            chunkRemaining_ = (chunkRemaining_ << 4) | static_cast<size_t>(d);
            haveDigit_ = true;
            ++i;
          }
          break;
        }
        case State::Extension: {
          if (b == '\r') {
            state_ = State::SizeLf;
          }
          ++i;
          break;
        }
        case State::SizeLf: {
          if (b != '\n') {
            error_ = true;
            return false;
          }
          ++i;
          haveDigit_ = false;
          if (chunkRemaining_ == 0) {
            state_ = State::TrailerStart;
          } else {
            state_ = State::Data;
          }
          break;
        }
        case State::Data: {
          const size_t avail = len - i;
          const size_t take = std::min(avail, chunkRemaining_);
          sink(data + i, take);
          i += take;
          chunkRemaining_ -= take;
          if (chunkRemaining_ == 0) {
            state_ = State::DataCr;
          }
          break;
        }
        case State::DataCr: {
          if (b != '\r') {
            error_ = true;
            return false;
          }
          ++i;
          state_ = State::DataLf;
          break;
        }
        case State::DataLf: {
          if (b != '\n') {
            error_ = true;
            return false;
          }
          ++i;
          state_ = State::Size;
          break;
        }
        case State::TrailerStart: {
          if (b == '\r') {
            state_ = State::TrailerEndLf;
          } else {
            state_ = State::TrailerLine;
          }
          ++i;
          break;
        }
        case State::TrailerLine: {
          if (b == '\r') {
            state_ = State::TrailerLineLf;
          }
          ++i;
          break;
        }
        case State::TrailerLineLf: {
          if (b != '\n') {
            error_ = true;
            return false;
          }
          ++i;
          state_ = State::TrailerStart;
          break;
        }
        case State::TrailerEndLf: {
          if (b != '\n') {
            error_ = true;
            return false;
          }
          ++i;
          done_ = true;
          break;
        }
      }
    }

    return true;
  }

  bool done() const { return done_; }
  bool hasError() const { return error_; }

  void reset() {
    state_ = State::Size;
    chunkRemaining_ = 0;
    haveDigit_ = false;
    done_ = false;
    error_ = false;
  }

 private:
  enum class State {
    Size,
    Extension,
    SizeLf,
    Data,
    DataCr,
    DataLf,
    TrailerStart,
    TrailerLine,
    TrailerLineLf,
    TrailerEndLf,
  };

  static int hexDigit(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }

  State state_ = State::Size;
  size_t chunkRemaining_ = 0;
  bool haveDigit_ = false;
  bool done_ = false;
  bool error_ = false;
};

}  // namespace net::http_proto
