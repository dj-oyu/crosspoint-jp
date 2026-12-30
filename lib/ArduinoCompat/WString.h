#pragma once

// ArduinoCompat/WString.h: Minimal std::string-backed String shim for Tier 6c
// (`framework = espidf`). Scheduled for removal in Tier 6e.

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

class __FlashStringHelper;

class String {
 public:
  String() = default;
  String(const char* s) : s_(s ? s : "") {}
  String(const char* s, size_t len) : s_(s && len ? std::string(s, len) : std::string()) {}
  explicit String(const std::string& s) : s_(s) {}
  explicit String(std::string&& s) : s_(std::move(s)) {}
  explicit String(char c) : s_(1, c) {}
  explicit String(int v) : s_(std::to_string(v)) {}
  explicit String(unsigned int v) : s_(std::to_string(v)) {}
  explicit String(long v) : s_(std::to_string(v)) {}
  explicit String(unsigned long v) : s_(std::to_string(v)) {}
  explicit String(long long v) : s_(std::to_string(v)) {}
  explicit String(unsigned long long v) : s_(std::to_string(v)) {}
  explicit String(float v, unsigned int dec = 2) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.*f", static_cast<int>(dec), static_cast<double>(v));
    s_ = buf;
  }
  explicit String(double v, unsigned int dec = 2) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.*f", static_cast<int>(dec), v);
    s_ = buf;
  }

  const char* c_str() const noexcept { return s_.c_str(); }
  size_t length() const noexcept { return s_.size(); }
  bool isEmpty() const noexcept { return s_.empty(); }
  void clear() noexcept { s_.clear(); }
  bool reserve(size_t n) {
    s_.reserve(n);
    return true;
  }

  char charAt(size_t i) const { return i < s_.size() ? s_[i] : '\0'; }
  void setCharAt(size_t i, char c) {
    if (i < s_.size()) s_[i] = c;
  }
  char operator[](size_t i) const { return charAt(i); }
  char& operator[](size_t i) { return s_[i]; }

  String& operator+=(const String& rhs) {
    s_ += rhs.s_;
    return *this;
  }
  String& operator+=(const char* rhs) {
    if (rhs) s_ += rhs;
    return *this;
  }
  String& operator+=(char c) {
    s_.push_back(c);
    return *this;
  }
  String& operator+=(int v) {
    s_ += std::to_string(v);
    return *this;
  }
  String& operator+=(unsigned int v) {
    s_ += std::to_string(v);
    return *this;
  }
  bool concat(const char* cstr) {
    if (cstr) s_ += cstr;
    return true;
  }
  bool concat(const String& str) {
    s_ += str.s_;
    return true;
  }
  bool concat(char c) {
    s_.push_back(c);
    return true;
  }
  bool concat(const char* cstr, size_t len) {
    if (cstr && len) s_.append(cstr, len);
    return true;
  }

  friend String operator+(String lhs, const String& rhs) {
    lhs.s_ += rhs.s_;
    return lhs;
  }
  friend String operator+(String lhs, const char* rhs) {
    if (rhs) lhs.s_ += rhs;
    return lhs;
  }
  friend String operator+(const char* lhs, const String& rhs) {
    String out(lhs);
    out.s_ += rhs.s_;
    return out;
  }
  friend String operator+(String lhs, char c) {
    lhs.s_.push_back(c);
    return lhs;
  }

  bool operator==(const String& rhs) const noexcept { return s_ == rhs.s_; }
  bool operator==(const char* rhs) const noexcept { return rhs ? (s_ == rhs) : s_.empty(); }
  friend bool operator==(const char* lhs, const String& rhs) noexcept { return rhs == lhs; }
  bool operator!=(const String& rhs) const noexcept { return s_ != rhs.s_; }
  bool operator!=(const char* rhs) const noexcept { return !(*this == rhs); }
  bool operator<(const String& rhs) const noexcept { return s_ < rhs.s_; }
  bool operator>(const String& rhs) const noexcept { return s_ > rhs.s_; }

  bool equals(const String& rhs) const noexcept { return s_ == rhs.s_; }
  bool equals(const char* rhs) const noexcept { return *this == rhs; }
  bool equalsIgnoreCase(const String& rhs) const noexcept {
    if (s_.size() != rhs.s_.size()) return false;
    for (size_t i = 0; i < s_.size(); ++i) {
      if (std::tolower(static_cast<unsigned char>(s_[i])) != std::tolower(static_cast<unsigned char>(rhs.s_[i]))) {
        return false;
      }
    }
    return true;
  }

  bool startsWith(const String& prefix) const noexcept { return s_.rfind(prefix.s_, 0) == 0; }
  bool startsWith(const char* prefix) const noexcept { return prefix && s_.rfind(prefix, 0) == 0; }
  bool endsWith(const String& suffix) const noexcept {
    return s_.size() >= suffix.s_.size() && s_.compare(s_.size() - suffix.s_.size(), suffix.s_.size(), suffix.s_) == 0;
  }
  bool endsWith(const char* suffix) const noexcept {
    if (!suffix) return false;
    const size_t n = std::strlen(suffix);
    return s_.size() >= n && s_.compare(s_.size() - n, n, suffix) == 0;
  }

  int indexOf(char ch, size_t from = 0) const noexcept {
    const size_t pos = s_.find(ch, from);
    return pos == std::string::npos ? -1 : static_cast<int>(pos);
  }
  int indexOf(const char* sub, size_t from = 0) const noexcept {
    if (!sub) return -1;
    const size_t pos = s_.find(sub, from);
    return pos == std::string::npos ? -1 : static_cast<int>(pos);
  }
  int indexOf(const String& sub, size_t from = 0) const noexcept { return indexOf(sub.c_str(), from); }
  int lastIndexOf(char ch) const noexcept {
    const size_t pos = s_.rfind(ch);
    return pos == std::string::npos ? -1 : static_cast<int>(pos);
  }
  int lastIndexOf(const char* sub) const noexcept {
    if (!sub) return -1;
    const size_t pos = s_.rfind(sub);
    return pos == std::string::npos ? -1 : static_cast<int>(pos);
  }

  String substring(size_t begin) const { return begin >= s_.size() ? String() : String(s_.substr(begin)); }
  String substring(size_t begin, size_t end) const {
    if (begin >= s_.size() || end <= begin) return String();
    return String(s_.substr(begin, end - begin));
  }

  void trim() {
    size_t start = 0;
    while (start < s_.size() && std::isspace(static_cast<unsigned char>(s_[start]))) ++start;
    size_t end = s_.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s_[end - 1]))) --end;
    if (start > 0 || end < s_.size()) s_ = s_.substr(start, end - start);
  }
  void toLowerCase() {
    for (char& c : s_) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  void toUpperCase() {
    for (char& c : s_) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  }
  void replace(const String& find, const String& repl) {
    if (find.s_.empty()) return;
    size_t pos = 0;
    while ((pos = s_.find(find.s_, pos)) != std::string::npos) {
      s_.replace(pos, find.s_.size(), repl.s_);
      pos += repl.s_.size();
    }
  }
  void remove(size_t index, size_t count = 1) {
    if (index < s_.size()) s_.erase(index, count);
  }

  long toInt() const noexcept { return std::strtol(s_.c_str(), nullptr, 10); }
  float toFloat() const noexcept { return std::strtof(s_.c_str(), nullptr); }
  double toDouble() const noexcept { return std::strtod(s_.c_str(), nullptr); }
  void toCharArray(char* buf, size_t bufsize, size_t index = 0) const {
    if (!buf || bufsize == 0) return;
    if (index >= s_.size()) {
      buf[0] = '\0';
      return;
    }
    const size_t n = std::min(bufsize - 1, s_.size() - index);
    std::memcpy(buf, s_.data() + index, n);
    buf[n] = '\0';
  }

  size_t write(uint8_t c) {
    s_.push_back(static_cast<char>(c));
    return 1;
  }
  size_t write(const uint8_t* buf, size_t len) {
    if (!buf || len == 0) return 0;
    s_.append(reinterpret_cast<const char*>(buf), len);
    return len;
  }
  const std::string& stdString() const noexcept { return s_; }

 private:
  std::string s_;
};
