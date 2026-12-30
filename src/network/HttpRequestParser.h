#pragma once

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace HttpRequestParser {

inline int hexValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Percent-decode %XX sequences. When plusToSpace is true (query / form
// args), '+' decodes to a space; in path mode (plusToSpace == false) '+'
// stays '+'. Invalid % sequences are left as-is.
inline std::string urlDecode(std::string_view input, bool plusToSpace = true) {
  std::string out;
  out.reserve(input.size());
  for (size_t i = 0; i < input.size(); ++i) {
    const char c = input[i];
    if (c == '%' && i + 2 < input.size()) {
      const int hi = hexValue(input[i + 1]);
      const int lo = hexValue(input[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out.push_back(static_cast<char>(hi * 16 + lo));
        i += 2;
        continue;
      }
    }
    if (c == '+' && plusToSpace) {
      out.push_back(' ');
    } else {
      out.push_back(c);
    }
  }
  return out;
}

inline std::vector<std::pair<std::string, std::string>> parseQueryArgs(std::string_view query) {
  std::vector<std::pair<std::string, std::string>> result;
  if (query.empty()) return result;
  size_t start = 0;
  while (start <= query.size()) {
    const size_t amp = query.find('&', start);
    const std::string_view token = amp == std::string_view::npos ? query.substr(start) : query.substr(start, amp - start);
    if (!token.empty()) {
      const size_t eq = token.find('=');
      if (eq == std::string_view::npos) {
        result.emplace_back(urlDecode(token), "");
      } else {
        result.emplace_back(urlDecode(token.substr(0, eq)), urlDecode(token.substr(eq + 1)));
      }
    }
    if (amp == std::string_view::npos) break;
    start = amp + 1;
  }
  return result;
}

inline std::string extractMultipartBoundary(std::string_view contentType) {
  const std::string_view key = "boundary=";
  size_t pos = std::string_view::npos;
  // Case-insensitive search for "boundary=".
  if (contentType.size() >= key.size()) {
    for (size_t i = 0; i + key.size() <= contentType.size(); ++i) {
      bool match = true;
      for (size_t j = 0; j < key.size(); ++j) {
        if (std::tolower(static_cast<unsigned char>(contentType[i + j])) != key[j]) { match = false; break; }
      }
      if (match) { pos = i + key.size(); break; }
    }
  }
  if (pos == std::string_view::npos) return "";
  std::string_view rest = contentType.substr(pos);
  // Skip leading whitespace.
  while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) rest.remove_prefix(1);
  if (!rest.empty() && rest.front() == '"') {
    const size_t end = rest.find('"', 1);
    if (end == std::string_view::npos) return std::string(rest.substr(1));
    return std::string(rest.substr(1, end - 1));
  }
  const size_t end = rest.find_first_of("; \t\r\n");
  if (end == std::string_view::npos) return std::string(rest);
  return std::string(rest.substr(0, end));
}

class StreamingMultipartParser {
 public:
  std::function<void(const std::string& filename)> onFileStart;
  std::function<void(const uint8_t* data, size_t len)> onFileData;
  std::function<void()> onFileEnd;

  explicit StreamingMultipartParser(std::string boundary) : boundary_(std::move(boundary)) {}

  void feed(const char* data, size_t len) { feed(reinterpret_cast<const uint8_t*>(data), len); }
  void feed(const uint8_t* data, size_t len) {
    if (len == 0 || done_) return;
    buffer_.append(reinterpret_cast<const char*>(data), len);
    process();
  }
  void feed(std::string_view data) { feed(reinterpret_cast<const uint8_t*>(data.data()), data.size()); }

  // Flush any held-back bytes as file data and terminate the file part
  // if it is still open (e.g. stream ended without a final delimiter).
  void finish() {
    if (done_ || state_ != State::kBody) return;
    if (!buffer_.empty()) {
      emitData(buffer_.data(), buffer_.size());
      buffer_.clear();
    }
    if (!fileEnded_) {
      fileEnded_ = true;
      done_ = true;
      if (onFileEnd) onFileEnd();
    }
  }

  bool inFile() const { return state_ == State::kBody; }
  bool fileStarted() const { return fileStarted_; }
  bool fileEnded() const { return fileEnded_; }
  bool done() const { return done_; }

 private:
  enum class State { kPreamble, kHeaders, kBody, kSkipBody };
  State state_ = State::kPreamble;
  std::string boundary_;
  std::string buffer_;
  bool fileStarted_ = false;
  bool fileEnded_ = false;
  bool done_ = false;

  void emitData(const char* data, size_t len) {
    if (len > 0 && onFileData) onFileData(reinterpret_cast<const uint8_t*>(data), len);
  }

  // Length of the longest suffix of `buf` that is a proper prefix of
  // `delimiter` (used to hold back bytes that may complete a boundary
  // split across chunks).
  static size_t holdBack(const std::string& buf, const std::string& delimiter) {
    size_t maxK = std::min(buf.size(), delimiter.size() - 1);
    for (size_t k = maxK; k > 0; --k) {
      if (buf.compare(buf.size() - k, k, delimiter, 0, k) == 0) return k;
    }
    return 0;
  }

  void process() {
    while (!done_) {
      if (state_ == State::kPreamble) {
        const std::string delim = "--" + boundary_;
        const size_t pos = buffer_.find(delim);
        if (pos == std::string::npos) {
          const size_t hold = holdBack(buffer_, delim);
          if (buffer_.size() > hold) buffer_.erase(0, buffer_.size() - hold);
          return;
        }
        if (buffer_.size() < pos + delim.size() + 2) return;  // need 2 bytes after
        if (buffer_.compare(pos + delim.size(), 2, "--") == 0) {
          done_ = true;
          buffer_.clear();
          return;
        }
        if (buffer_.compare(pos + delim.size(), 2, "\r\n") != 0) {
          // Malformed; wait for more data / treat as preamble.
          return;
        }
        buffer_.erase(0, pos + delim.size() + 2);
        state_ = State::kHeaders;
      } else if (state_ == State::kHeaders) {
        const size_t pos = buffer_.find("\r\n\r\n");
        if (pos == std::string::npos) return;
        const std::string headers = buffer_.substr(0, pos);
        buffer_.erase(0, pos + 4);
        std::string filename;
        bool isFile = false;
        // Parse Content-Disposition filename=...
        size_t fp = headers.find("filename=");
        if (fp != std::string::npos) {
          fp += std::string("filename=").size();
          if (fp < headers.size() && headers[fp] == '"') {
            ++fp;
            std::string value;
            while (fp < headers.size()) {
              if (headers[fp] == '\\' && fp + 1 < headers.size()) { value.push_back(headers[fp + 1]); fp += 2; }
              else if (headers[fp] == '"') { ++fp; break; }
              else { value.push_back(headers[fp]); ++fp; }
            }
            filename = value;
            isFile = true;
          } else {
            const size_t end = headers.find_first_of(";\r\n", fp);
            filename = headers.substr(fp, end == std::string::npos ? std::string::npos : end - fp);
            isFile = true;
          }
        }
        if (isFile && !fileStarted_) {
          fileStarted_ = true;
          if (onFileStart) onFileStart(filename);
          state_ = State::kBody;
        } else {
          state_ = State::kSkipBody;
        }
      } else if (state_ == State::kBody) {
        const std::string delim = "\r\n--" + boundary_;
        const size_t pos = buffer_.find(delim);
        if (pos == std::string::npos) {
          const size_t hold = holdBack(buffer_, delim);
          if (buffer_.size() > hold) {
            emitData(buffer_.data(), buffer_.size() - hold);
            buffer_.erase(0, buffer_.size() - hold);
          }
          return;
        }
        if (buffer_.size() < pos + delim.size() + 2) return;  // need 2 bytes after
        if (buffer_.compare(pos + delim.size(), 2, "--") == 0 ||
            buffer_.compare(pos + delim.size(), 2, "\r\n") == 0) {
          emitData(buffer_.data(), pos);  // strips the CRLF before --boundary
          fileEnded_ = true;
          done_ = true;
          buffer_.clear();
          if (onFileEnd) onFileEnd();
          return;
        }
        // Not a real boundary (e.g. --BX inside content): emit first byte
        // of the candidate delimiter and rescan.
        emitData(buffer_.data(), pos + 1);
        buffer_.erase(0, pos + 1);
      } else {  // kSkipBody
        const std::string delim = "\r\n--" + boundary_;
        const size_t pos = buffer_.find(delim);
        if (pos == std::string::npos) {
          const size_t hold = holdBack(buffer_, delim);
          if (buffer_.size() > hold) buffer_.erase(0, buffer_.size() - hold);
          return;
        }
        if (buffer_.size() < pos + delim.size() + 2) return;
        if (buffer_.compare(pos + delim.size(), 2, "--") == 0) {
          done_ = true;
          buffer_.clear();
          return;
        }
        buffer_.erase(0, pos + delim.size() + 2);  // skip delimiter + CRLF
        state_ = State::kHeaders;
      }
    }
  }
};

}  // namespace HttpRequestParser
