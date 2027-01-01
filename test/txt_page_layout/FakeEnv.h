#pragma once

// TxtPageLayout / MarkdownPageLayout のテスト用 Env。文字幅を固定値で返し、
// prepare() していない文字を測ったら missing に数える。

#include <algorithm>
#include <set>
#include <string>
#include <utility>

#include "TxtPageLayout.h"

struct FakeEnv {
  const std::string& file;
  size_t chunk;
  std::string buffer;
  std::set<std::pair<int, std::string>> ready;
  int loads = 0;
  int missing = 0;

  FakeEnv(const std::string& file, const size_t chunk) : file(file), chunk(chunk) {}

  static int cpWidth(const std::string& cp, const uint8_t style) {
    const int base = cp.size() > 1 ? 24 : 8 + static_cast<unsigned char>(cp[0]) % 7;
    return base + ((style & 1) ? 2 : 0);
  }

  bool load(const size_t offset, TxtPageLayout::Window& window) {
    loads++;
    buffer = file.substr(offset, chunk);
    window = {reinterpret_cast<const uint8_t*>(buffer.data()), offset, buffer.size()};
    return true;
  }

  // 直前に準備したぶんしか残らない、実機で最も厳しい場合を再現する。
  void prepare(const std::string& text, const uint8_t mask) {
    ready.clear();
    for (size_t i = 0; i < text.size(); i += TxtPageLayout::codepointLen(text, i)) {
      for (int style = 0; style < 4; style++) {
        if (mask & (1 << style)) ready.emplace(style, text.substr(i, TxtPageLayout::codepointLen(text, i)));
      }
    }
  }

  size_t fit(std::string& text, const uint8_t style, const int width) {
    int used = 0;
    for (size_t i = 0; i < text.size();) {
      const size_t n = TxtPageLayout::codepointLen(text, i);
      used += widthOf(text.substr(i, n), style);
      if (used > width) return i;
      i += n;
    }
    return text.size();
  }

  int measure(const std::string& text, const uint8_t style) {
    int used = 0;
    for (size_t i = 0; i < text.size(); i += TxtPageLayout::codepointLen(text, i)) {
      used += widthOf(text.substr(i, TxtPageLayout::codepointLen(text, i)), style);
    }
    return used;
  }

 private:
  int widthOf(const std::string& cp, const uint8_t style) {
    if (!ready.count({style & 3, cp})) missing++;
    return cpWidth(cp, style);
  }
};
