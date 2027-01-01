#pragma once

// .txt のページ分割と、.txt / .md で共通の型。描画やSDに依存しないのでホストで
// テストできる（test/run_txt_page_layout_test.sh）。.md は MarkdownPageLayout.h。
//
// ファイルは Window 単位に読み込み、収まるあいだは複数ページで使い回す。結果は
// 「毎ページその先頭から Window を読み直した場合」と必ず一致する。index.bin に
// 保存したページ位置と、描画時の分割が食い違わないための条件なので、使い回しの
// 判定を変えるときは必ずテストで確かめること。
//
// Env は次を持つ型:
//   bool load(size_t offset, Window& window)             offset から読み込む
//   void prepare(const std::string& text, uint8_t mask)  これから測る文字の幅を準備する。
//                                                        mask は書体番号(0-3)ごとに1ビット
//   size_t fit(std::string& text, uint8_t style, int width)  width に収まる先頭のバイト数
//   int measure(const std::string& text, uint8_t style)

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace TxtPageLayout {

struct Params {
  size_t fileSize = 0;
  int linesPerPage = 1;
  int viewportWidth = 1;
};

struct Window {
  const uint8_t* data = nullptr;
  size_t start = 0;  // ファイル内の位置
  size_t len = 0;

  size_t end() const { return start + len; }
  bool contains(const size_t offset) const { return data && offset >= start && offset < end(); }
};

struct Run {
  std::string text;
  uint8_t style = 0;  // Markdown::StyleBit
  int x = 0;          // 本文の左端から
  int width = 0;
};

// 画面上の1行。
struct Line {
  std::vector<Run> runs;
  std::vector<int> verticals;  // 表の縦罫線の x
  int indent = 0;              // 中央・右揃えの基準になる左端
  bool rule = false;           // 水平線
  bool top = false;            // 表の横罫線
  bool bottom = false;
  int ruleWidth = 0;  // 横線の長さ
};

inline size_t codepointLen(const std::string& s, const size_t i) {
  const auto lead = static_cast<unsigned char>(s[i]);
  size_t len = 1;
  if (lead >= 0xC2 && lead <= 0xDF) {
    len = 2;
  } else if (lead >= 0xE0 && lead <= 0xEF) {
    len = 3;
  } else if (lead >= 0xF0 && lead <= 0xF4) {
    len = 4;
  }
  if (i + len > s.size()) return 1;
  for (size_t k = 1; k < len; ++k) {
    if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return 1;
  }
  return len;
}

// 英単語の途中（前後とも ASCII 印字文字）での改行なら、直前の空白まで戻す。
inline size_t backUpToSpace(const std::string& s, const size_t begin, const size_t breakPos) {
  if (breakPos >= s.size() || breakPos <= begin) return breakPos;
  const auto isWord = [&s](const size_t i) {
    const auto c = static_cast<unsigned char>(s[i]);
    return c > 0x20 && c < 0x7F;
  };
  if (!isWord(breakPos) || !isWord(breakPos - 1)) return breakPos;
  const size_t space = s.rfind(' ', breakPos - 1);
  return space != std::string::npos && space > begin ? space : breakPos;
}

// measure(text) が width 以下になる最長の先頭部分のバイト数を二分探索で求める。
// line は NUL 終端のため一時的に書き換えるが、元に戻す。
template <typename Measure>
size_t fitByBinarySearch(std::string& line, const int width, Measure&& measure) {
  if (measure(line.c_str()) <= width) return line.size();
  const auto isBoundary = [&line](const size_t i) { return (static_cast<unsigned char>(line[i]) & 0xC0) != 0x80; };
  size_t lo = 0;            // 収まる
  size_t hi = line.size();  // 収まらない
  while (true) {
    size_t mid = lo + (hi - lo) / 2;
    while (mid > lo && !isBoundary(mid)) mid--;
    if (mid == lo) {
      mid = lo + 1;
      while (mid < hi && !isBoundary(mid)) mid++;
      if (mid >= hi) return lo;
    }
    const char saved = line[mid];
    line[mid] = '\0';
    const bool fits = measure(line.c_str()) <= width;
    line[mid] = saved;
    (fits ? lo : hi) = mid;
  }
}

namespace detail {

// window 内の offset から1ページ分を並べ、行数を返す。window の終わりに達したせいで
// 結果が変わりうる場合は hitWindowEnd を立てる。
template <typename Env>
int layoutInWindow(const Window& window, const size_t offset, const Params& params, Env& env, std::vector<Line>* out,
                   size_t& nextOffset, bool& hitWindowEnd) {
  if (out) out->clear();
  hitWindowEnd = false;
  const uint8_t* const buffer = window.data + (offset - window.start);
  const size_t size = window.end() - offset;
  const bool windowReachesEof = window.end() >= params.fileSize;
  const int width = std::max(1, params.viewportWidth);
  int count = 0;

  const auto emit = [&](const std::string& text) {
    count++;
    if (!out) return;
    Line line;
    if (!text.empty()) line.runs.push_back(Run{text, 0, 0, env.measure(text, 0)});
    out->push_back(std::move(line));
  };

  size_t pos = 0;
  while (pos < size && count < params.linesPerPage) {
    const void* newline = std::memchr(buffer + pos, '\n', size - pos);
    const size_t lineEnd = newline ? static_cast<size_t>(static_cast<const uint8_t*>(newline) - buffer) : size;

    if (!newline && !windowReachesEof) {
      hitWindowEnd = true;
      if (count > 0) break;  // 途中で切れた行は次のページに回す
    }

    size_t displayLen = lineEnd - pos;
    if (displayLen > 0 && buffer[pos + displayLen - 1] == '\r') displayLen--;
    std::string line(reinterpret_cast<const char*>(buffer + pos), displayLen);
    env.prepare(line, 1);
    size_t lineBytePos = 0;

    // 空行も1行として出し、幅を超える行は折り返す。
    do {
      size_t breakPos = line.empty() ? 0 : env.fit(line, 0, width);
      if (breakPos >= line.size()) {
        emit(line);
        line.clear();
        break;
      }
      if (breakPos == 0) breakPos = codepointLen(line, 0);
      breakPos = backUpToSpace(line, 0, breakPos);
      emit(line.substr(0, breakPos));
      const size_t consumed = (breakPos < line.size() && line[breakPos] == ' ') ? breakPos + 1 : breakPos;
      lineBytePos += consumed;
      line.erase(0, consumed);
    } while (!line.empty() && count < params.linesPerPage);

    if (!line.empty()) {
      pos += lineBytePos;  // 行の途中でページが埋まった
      break;
    }
    pos = lineEnd + 1;
  }

  if (count < params.linesPerPage && !windowReachesEof) hitWindowEnd = true;
  if (pos == 0 && count > 0) pos = 1;  // 必ず前に進める
  nextOffset = std::min(offset + pos, params.fileSize);
  return count;
}

}  // namespace detail

// offset から始まる1ページを分割する。out が nullptr なら位置だけを求める。
template <typename Env>
bool layoutPage(Window& window, const size_t offset, const Params& params, Env& env, std::vector<Line>* out,
                size_t& nextOffset) {
  if (out) out->clear();
  if (offset >= params.fileSize) return false;
  if (!window.contains(offset) && !env.load(offset, window)) return false;

  bool hitWindowEnd = false;
  int count = detail::layoutInWindow(window, offset, params, env, out, nextOffset, hitWindowEnd);
  if (hitWindowEnd && window.start != offset) {
    if (!env.load(offset, window)) return false;
    count = detail::layoutInWindow(window, offset, params, env, out, nextOffset, hitWindowEnd);
  }
  return count > 0;
}

}  // namespace TxtPageLayout
