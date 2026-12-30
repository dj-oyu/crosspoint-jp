#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

// Pure-C++20 WebSocket upload START protocol, extracted from
// CrossPointWebServer so it is host-testable without Arduino / ESP-IDF.
//
// Wire format: START:<filename>:<size>:<path>
// The path is the remainder after the second colon (it may itself
// contain colons) and is normalised to an absolute path.
namespace WsUploadProtocol {

struct StartMessage {
  bool valid = false;
  std::string filename;
  size_t size = 0;
  std::string path = "/";
};

// Normalise a web path the way FsHelpers::normalisePath does, then make
// it absolute: empty / "/" -> "/", collapse "." and empty segments,
// resolve ".." against preceding segments, strip any trailing slash
// (except for the root itself).
inline std::string normalizePath(std::string_view input) {
  if (input.empty() || input == "/") {
    return "/";
  }
  std::vector<std::string> components;
  std::string current;
  for (const char c : input) {
    if (c == '/') {
      if (!current.empty()) {
        if (current == "..") {
          if (!components.empty()) {
            components.pop_back();
          }
        } else if (current != ".") {
          components.push_back(current);
        }
        current.clear();
      }
    } else {
      current.push_back(c);
    }
  }
  if (!current.empty()) {
    if (current == "..") {
      if (!components.empty()) {
        components.pop_back();
      }
    } else if (current != ".") {
      components.push_back(current);
    }
  }
  if (components.empty()) {
    return "/";
  }
  std::string result;
  for (const auto& component : components) {
    result += "/";
    result += component;
  }
  return result;
}

// Parse a START:<filename>:<size>:<path> text frame. Returns
// StartMessage{valid=false} for any malformed input: missing colons,
// empty filename, empty / non-numeric / negative / overflowing size.
// A single leading '+' on the size is accepted (as before).
inline StartMessage parseStart(std::string_view message) {
  StartMessage result;
  constexpr std::string_view prefix = "START:";
  if (message.size() <= prefix.size() || !message.starts_with(prefix)) {
    return result;
  }
  const size_t firstColon = message.find(':', prefix.size());
  if (firstColon == std::string_view::npos) {
    return result;
  }
  const size_t secondColon = message.find(':', firstColon + 1);
  if (secondColon == std::string_view::npos) {
    return result;
  }
  const std::string_view filename = message.substr(prefix.size(), firstColon - prefix.size());
  if (filename.empty()) {
    return result;
  }
  const std::string_view sizeToken = message.substr(firstColon + 1, secondColon - firstColon - 1);
  if (sizeToken.empty()) {
    return result;
  }
  size_t digitStart = 0;
  if (sizeToken.front() == '+') {
    if (sizeToken.size() < 2) {
      return result;
    }
    digitStart = 1;
  }
  size_t value = 0;
  for (size_t i = digitStart; i < sizeToken.size(); ++i) {
    const char c = sizeToken[i];
    if (c < '0' || c > '9') {
      return result;
    }
    const size_t digit = static_cast<size_t>(c - '0');
    if (value > (std::numeric_limits<size_t>::max() - digit) / 10) {
      return result;  // overflow
    }
    value = value * 10 + digit;
  }
  result.valid = true;
  result.filename = std::string(filename);
  result.size = value;
  result.path = normalizePath(message.substr(secondColon + 1));
  return result;
}

}  // namespace WsUploadProtocol
