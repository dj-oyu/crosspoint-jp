#pragma once

#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace MarkdownLine {

// Host-testable style flag: Bold maps to EpdFontFamily::BOLD in the reader.
enum class Style : uint8_t { Regular = 0, Bold = 1 };

struct DisplayLine {
  std::string text;
  Style style = Style::Regular;
  int indentPx = 0;
  bool skip = false;  // HTML comment / fence delimiter: emit no display line.
};

inline bool isMarkdownPath(std::string_view path) {
  const size_t slash = path.find_last_of("/\\");
  std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
  const size_t dot = name.find_last_of('.');
  if (dot == std::string_view::npos || dot + 1 >= name.size()) return false;
  std::string_view ext = name.substr(dot + 1);
  auto eq = [&](std::string_view want) {
    if (ext.size() != want.size()) return false;
    for (size_t i = 0; i < ext.size(); ++i) {
      if (std::tolower(static_cast<unsigned char>(ext[i])) != std::tolower(static_cast<unsigned char>(want[i])))
        return false;
    }
    return true;
  };
  return eq("md") || eq("markdown");
}

namespace detail {

inline std::string_view ltrim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  return s;
}

inline bool startsWithFence(std::string_view s) {
  return s.starts_with("```") || s.starts_with("~~~");
}

// Strip ** / __ / `...` wrappers and [label](url) links. Only ASCII
// delimiters are examined, so UTF-8 (e.g. Japanese) bytes pass through intact.
inline std::string cleanInline(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  size_t i = 0;
  while (i < input.size()) {
    if (input[i] == '[') {
      const size_t close = input.find(']', i + 1);
      if (close != std::string_view::npos && close + 1 < input.size() && input[close + 1] == '(') {
        const size_t end = input.find(')', close + 2);
        if (end != std::string_view::npos) {
          out += cleanInline(input.substr(i + 1, close - i - 1));
          i = end + 1;
          continue;
        }
      }
    }
    if (input.substr(i, 2) == "**" || input.substr(i, 2) == "__") {
      const std::string_view delim = input.substr(i, 2);
      const size_t close = input.find(delim, i + 2);
      if (close != std::string_view::npos && close > i + 2) {
        out += cleanInline(input.substr(i + 2, close - i - 2));
        i = close + 2;
        continue;
      }
    }
    if (input[i] == '`') {
      const size_t close = input.find('`', i + 1);
      if (close != std::string_view::npos && close > i + 1) {
        out += cleanInline(input.substr(i + 1, close - i - 1));
        i = close + 1;
        continue;
      }
    }
    out.push_back(input[i++]);
  }
  return out;
}

}  // namespace detail

// Stateful transformer: code fences and multi-line HTML comments span lines.
class Processor {
 public:
  void reset() {
    inCodeBlock_ = false;
    inHtmlComment_ = false;
  }

  DisplayLine process(const std::string& raw) {
    const std::string_view view(raw);
    const std::string_view trimmed = detail::ltrim(view);

    if (inHtmlComment_) {
      if (trimmed.find("-->") != std::string_view::npos) inHtmlComment_ = false;
      return DisplayLine{"", Style::Regular, 0, true};
    }
    if (inCodeBlock_) {
      if (detail::startsWithFence(trimmed)) {
        inCodeBlock_ = false;
        return DisplayLine{"", Style::Regular, 0, true};
      }
      return DisplayLine{raw, Style::Regular, 16, false};
    }
    if (detail::startsWithFence(trimmed)) {
      inCodeBlock_ = true;
      return DisplayLine{"", Style::Regular, 0, true};
    }
    if (trimmed.starts_with("<!--")) {
      if (trimmed.find("-->", 4) == std::string_view::npos) inHtmlComment_ = true;
      return DisplayLine{"", Style::Regular, 0, true};
    }

    // Headings: 1-6 '#' followed by a space (or end of line).
    size_t hashes = 0;
    while (hashes < trimmed.size() && trimmed[hashes] == '#') ++hashes;
    if (hashes >= 1 && hashes <= 6 &&
        (hashes == trimmed.size() || trimmed[hashes] == ' ' || trimmed[hashes] == '\t')) {
      std::string_view rest = trimmed.substr(hashes);
      while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) rest.remove_prefix(1);
      return DisplayLine{detail::cleanInline(rest), Style::Bold, 0, false};
    }

    // Blockquotes.
    if (!trimmed.empty() && trimmed.front() == '>') {
      std::string_view rest = trimmed.substr(1);
      if (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
      return DisplayLine{detail::cleanInline(rest), Style::Regular, 16, false};
    }

    // Unordered list items, preserving leading indentation.
    const size_t indentLen = view.size() - trimmed.size();
    if (!trimmed.empty() && (trimmed.front() == '-' || trimmed.front() == '*' || trimmed.front() == '+') &&
        (trimmed.size() == 1 || trimmed[1] == ' ' || trimmed[1] == '\t')) {
      std::string_view rest = trimmed.substr(1);
      while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) rest.remove_prefix(1);
      std::string text(view.substr(0, indentLen));
      text += "\xE2\x80\xA2 ";  // '• '
      text += detail::cleanInline(rest);
      return DisplayLine{std::move(text), Style::Regular, 0, false};
    }

    return DisplayLine{detail::cleanInline(view), Style::Regular, 0, false};
  }

 private:
  bool inCodeBlock_ = false;
  bool inHtmlComment_ = false;
};

}  // namespace MarkdownLine
