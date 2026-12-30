#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace obfuscation {

// Pure C++20 RFC 4648 Base64 decoder (zero mbedTLS dependency).
// Accepts standard Base64 with '=' padding and ignores ASCII whitespace
// (\r, \n, ' ', '\t'). Returns true on success and writes decoded bytes to out.
inline bool decodeBase64(const char* input, size_t len, std::string& out) {
  out.clear();
  if (input == nullptr) {
    return len == 0;
  }

  auto decodeChar = [](unsigned char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };

  out.reserve((len * 3) / 4);

  uint32_t buf = 0;
  int bits = 0;
  int pad = 0;
  bool seenPad = false;

  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = static_cast<unsigned char>(input[i]);
    if (c == '\r' || c == '\n' || c == ' ' || c == '\t') {
      continue;
    }
    if (c == '=') {
      seenPad = true;
      ++pad;
      if (pad > 2) {
        out.clear();
        return false;
      }
      continue;
    }
    if (seenPad) {
      // Data character after padding is invalid.
      out.clear();
      return false;
    }

    const int val = decodeChar(c);
    if (val < 0) {
      out.clear();
      return false;
    }

    buf = (buf << 6) | static_cast<uint32_t>(val);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<char>((buf >> bits) & 0xFF));
    }
  }

  // Validate leftover bit count and padding consistency.
  if (pad == 0) {
    if (bits == 6) {
      // Single dangling base64 char (6 bits) cannot represent valid bytes.
      out.clear();
      return false;
    }
  } else if (pad == 1) {
    // 3 chars + '=' => 18 bits => 2 bytes emitted, 2 leftover bits.
    if (bits != 2) {
      out.clear();
      return false;
    }
  } else if (pad == 2) {
    // 2 chars + '==' => 12 bits => 1 byte emitted, 4 leftover bits.
    if (bits != 4) {
      out.clear();
      return false;
    }
  }

  return true;
}

inline bool decodeBase64(const std::string& input, std::string& out) {
  return decodeBase64(input.data(), input.size(), out);
}

}  // namespace obfuscation
