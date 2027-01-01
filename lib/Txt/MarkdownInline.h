#pragma once

// Markdown の行内記法（強調・コード・リンク・エスケープなど）を、装飾つきの
// テキストに変換する。描画に依存しないのでホストでテストできる。

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Markdown {

// 下位2ビットは EpdFontFamily::Style の BOLD / ITALIC と同じ並び。
enum StyleBit : uint8_t { REGULAR = 0, BOLD = 1, ITALIC = 2, STRIKE = 4 };
constexpr uint8_t FONT_MASK = BOLD | ITALIC;

struct Span {
  size_t end;  // text 内での終わり
  uint8_t style;
};

struct StyledText {
  std::string text;
  std::vector<Span> spans;

  void append(const std::string_view s, const uint8_t style) {
    if (s.empty()) return;
    text.append(s);
    if (!spans.empty() && spans.back().style == style) {
      spans.back().end = text.size();
    } else {
      spans.push_back({text.size(), style});
    }
  }

  void append(const StyledText& other) {
    size_t begin = 0;
    for (const Span& span : other.spans) {
      append(std::string_view(other.text).substr(begin, span.end - begin), span.style);
      begin = span.end;
    }
  }

  // 使っている書体（BOLD | ITALIC の組み合わせ）ごとに 1 ビット。
  uint8_t fontStyleMask() const {
    uint8_t mask = 0;
    for (const Span& span : spans) mask |= static_cast<uint8_t>(1u << (span.style & FONT_MASK));
    return mask;
  }
};

namespace detail {

constexpr int MAX_INLINE_DEPTH = 6;
// 閉じ記号を探す範囲。閉じていない記号が並んだ長い行で計算量が膨らむのを防ぐ。
constexpr size_t MAX_DELIMITER_SCAN = 2048;

inline bool isSpace(const char c) { return c == ' ' || c == '\t'; }
inline bool isAlnum(const char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; }
inline bool isPunct(const char c) { return std::ispunct(static_cast<unsigned char>(c)) != 0; }

inline size_t runLength(const std::string_view s, const size_t i) {
  size_t n = 1;
  while (i + n < s.size() && s[i + n] == s[i]) n++;
  return n;
}

inline void appendUtf8(std::string& out, const uint32_t cp) {
  if (cp < 0x80) {
    out += static_cast<char>(cp);
  } else if (cp < 0x800) {
    out += static_cast<char>(0xC0 | (cp >> 6));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += static_cast<char>(0xE0 | (cp >> 12));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (cp >> 18));
    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
}

// s[i] == '&'。文字実体参照なら out に展開して長さを返す。違えば 0。
inline size_t parseEntity(const std::string_view s, const size_t i, std::string& out) {
  const size_t semi = s.substr(i, 12).find(';');
  if (semi == std::string_view::npos || semi < 2) return 0;
  const std::string_view name = s.substr(i + 1, semi - 1);
  if (name[0] == '#') {
    const bool hex = name.size() > 1 && (name[1] == 'x' || name[1] == 'X');
    const std::string_view digits = name.substr(hex ? 2 : 1);
    if (digits.empty()) return 0;
    uint32_t cp = 0;
    for (const char c : digits) {
      const auto u = static_cast<unsigned char>(c);
      if (hex ? !std::isxdigit(u) : !std::isdigit(u)) return 0;
      const int value = std::isdigit(u) ? c - '0' : std::tolower(u) - 'a' + 10;
      cp = cp * (hex ? 16 : 10) + static_cast<uint32_t>(value);
      if (cp > 0x10FFFF) return 0;
    }
    if (cp < 0x20 || (cp >= 0xD800 && cp <= 0xDFFF)) return 0;
    appendUtf8(out, cp);
    return semi + 1;
  }
  static constexpr struct {
    std::string_view name;
    std::string_view text;
  } kEntities[] = {{"lt", "<"},    {"gt", ">"},    {"amp", "&"},   {"quot", "\""}, {"apos", "'"},
                   {"nbsp", " "},  {"copy", "©"},  {"mdash", "—"}, {"ndash", "–"}, {"hellip", "…"},
                   {"lsquo", "‘"}, {"rsquo", "’"}, {"ldquo", "“"}, {"rdquo", "”"}};
  for (const auto& entity : kEntities) {
    if (entity.name == name) {
      out.append(entity.text);
      return semi + 1;
    }
  }
  return 0;
}

// s[i] の開き括弧に対応する閉じ括弧の位置。無ければ npos。
inline size_t findClosing(const std::string_view s, const size_t i, const char open, const char close) {
  int depth = 0;
  for (size_t k = i; k < s.size(); k++) {
    if (s[k] == '\\') {
      k++;
    } else if (s[k] == '`') {
      const size_t n = runLength(s, k);
      const size_t end = s.find(s.substr(k, n), k + n);
      k = end == std::string_view::npos ? k + n - 1 : end + n - 1;
    } else if (s[k] == open) {
      depth++;
    } else if (s[k] == close && --depth == 0) {
      return k;
    }
  }
  return std::string_view::npos;
}

// s[i] == '<'。HTML タグなら長さを返す。違えば 0。
inline size_t htmlTagLength(const std::string_view s, const size_t i) {
  if (s.substr(i, 4) == "<!--") {
    const size_t end = s.find("-->", i + 4);
    return end == std::string_view::npos ? 0 : end + 3 - i;
  }
  const size_t name = i + 1 < s.size() && s[i + 1] == '/' ? i + 2 : i + 1;
  if (name >= s.size() || !std::isalpha(static_cast<unsigned char>(s[name]))) return 0;
  const size_t end = s.find_first_of("<>", name);
  return end == std::string_view::npos || s[end] == '<' ? 0 : end + 1 - i;
}

// 強調の閉じ記号（marker が want 個）の位置。from は開き記号の直後。
inline size_t findEmphasisClose(const std::string_view s, const size_t from, const char marker, const size_t want) {
  const size_t limit = std::min(s.size(), from + MAX_DELIMITER_SCAN);
  for (size_t k = from; k < limit;) {
    if (s[k] == '\\') {
      k += 2;
      continue;
    }
    if (s[k] != marker && s[k] != '`') {
      k++;
      continue;
    }
    const size_t n = runLength(s, k);
    if (s[k] == '`') {
      const size_t end = s.find(s.substr(k, n), k + n);
      k = end == std::string_view::npos ? k + n : end + n;
      continue;
    }
    // 1個の強調を探しているときの2連続は、内側の太字の記号。
    const bool lengthOk = want == 1 ? n != 2 : n >= want;
    const bool intraword = marker == '_' && k + n < s.size() && isAlnum(s[k + n]);
    if (k > from && lengthOk && !isSpace(s[k - 1]) && !intraword) return n > want ? k + n - want : k;
    k += n;
  }
  return std::string_view::npos;
}

}  // namespace detail

inline void parseInline(const std::string_view s, const uint8_t style, StyledText& out, const int depth = 0) {
  using namespace detail;
  constexpr auto npos = std::string_view::npos;
  if (depth >= MAX_INLINE_DEPTH) {
    out.append(s, style);
    return;
  }
  size_t i = 0;
  while (i < s.size()) {
    const size_t special = std::min(s.find_first_of("\\`![<&*_~", i), s.size());
    out.append(s.substr(i, special - i), style);
    i = special;
    if (i >= s.size()) break;

    const char c = s[i];
    size_t literal = 1;  // 記法として成立しなかったときに、そのまま出す長さ
    if (c == '\\') {
      if (i + 1 < s.size() && isPunct(s[i + 1])) {
        out.append(s.substr(i + 1, 1), style);
        i += 2;
        continue;
      }
    } else if (c == '`') {
      const size_t n = literal = runLength(s, i);
      size_t close = s.find(s.substr(i, n), i + n);
      while (close != npos && runLength(s, close) != n) close = s.find(s.substr(i, n), close + runLength(s, close));
      if (close != npos) {
        std::string_view code = s.substr(i + n, close - i - n);
        if (code.size() > 2 && code.front() == ' ' && code.back() == ' ') code = code.substr(1, code.size() - 2);
        out.append(code, style);
        i = close + n;
        continue;
      }
    } else if (c == '[' || (c == '!' && s.substr(i, 2) == "![")) {
      const bool image = c == '!';
      const size_t open = image ? i + 1 : i;
      const size_t close = findClosing(s, open, '[', ']');
      if (close != npos) {
        const std::string_view label = s.substr(open + 1, close - open - 1);
        size_t end = npos;
        if (close + 1 < s.size() && s[close + 1] == '(') {
          end = findClosing(s, close + 1, '(', ')');
        } else if (close + 1 < s.size() && s[close + 1] == '[') {
          end = s.find(']', close + 2);
        }
        if (!image && label.size() > 1 && label[0] == '^') {
          out.append("[", style);
          out.append(label.substr(1), style);
          out.append("]", style);
          i = close + 1;
          continue;
        }
        if (end != npos) {
          if (image) out.append("[", style);
          parseInline(label, style, out, depth + 1);
          if (image) out.append("]", style);
          i = end + 1;
          continue;
        }
      }
    } else if (c == '<') {
      const size_t end = s.find('>', i);
      if (end != npos) {
        const std::string_view inner = s.substr(i + 1, end - i - 1);
        const bool isLink = inner.find(' ') == npos && inner.find('<') == npos &&
                            (inner.find("://") != npos || inner.starts_with("mailto:"));
        if (isLink) {
          out.append(inner, style);
          i = end + 1;
          continue;
        }
      }
      if (const size_t tag = htmlTagLength(s, i)) {
        if (s.substr(i, 3) == "<br" || s.substr(i, 3) == "<BR") out.append(" ", style);
        i += tag;
        continue;
      }
    } else if (c == '&') {
      std::string decoded;
      if (const size_t length = parseEntity(s, i, decoded)) {
        out.append(decoded, style);
        i += length;
        continue;
      }
    } else if (c == '*' || c == '_' || c == '~') {
      const size_t n = literal = runLength(s, i);
      const bool opens = i + n < s.size() && !isSpace(s[i + n]) && !(c == '_' && i > 0 && isAlnum(s[i - 1]));
      const size_t want = std::min<size_t>(n, c == '~' ? 2 : 3);
      if (opens && n <= 3 && (c != '~' || n == 2)) {
        const size_t close = findEmphasisClose(s, i + n, c, want);
        if (close != npos) {
          const uint8_t added = c == '~' ? STRIKE : want == 3 ? (BOLD | ITALIC) : want == 2 ? BOLD : ITALIC;
          parseInline(s.substr(i + want, close - i - want), style | added, out, depth + 1);
          i = close + want;
          continue;
        }
      }
    }
    out.append(s.substr(i, literal), style);
    i += literal;
  }
}

}  // namespace Markdown
