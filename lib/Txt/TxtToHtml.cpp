#include "TxtToHtml.h"

#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cctype>
#include <functional>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {

bool hasExtension(std::string_view fileName, std::string_view ext) {
  if (fileName.size() < ext.size()) return false;
  const size_t offset = fileName.size() - ext.size();
  for (size_t i = 0; i < ext.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(fileName[offset + i])) !=
        std::tolower(static_cast<unsigned char>(ext[i]))) {
      return false;
    }
  }
  return true;
}

bool hasMarkdownExtension(std::string_view fileName) { return hasExtension(fileName, ".md"); }

std::string fileNameWithoutExtension(std::string_view path) {
  const size_t slash = path.find_last_of('/');
  std::string name = slash == std::string_view::npos ? std::string(path) : std::string(path.substr(slash + 1));
  const size_t dot = name.find_last_of('.');
  if (dot != std::string::npos && dot > 0) name.erase(dot);
  return name;
}

// Validate a UTF-8 sequence starting at `i` (lead byte already checked to be
// >= 0xC2). On success returns the sequence length and the code point; on
// failure returns 0 (caller emits U+FFFD and advances one byte). Rejects
// overlong forms, surrogates, U+FFFE/U+FFFF and values above U+10FFFF, so the
// result is always a valid XML character.
size_t utf8SeqLength(std::string_view text, size_t i, uint32_t& cp) {
  const auto b0 = static_cast<unsigned char>(text[i]);
  const size_t need = b0 <= 0xDF ? 2 : b0 <= 0xEF ? 3 : 4;
  if (i + need > text.size()) return 0;
  cp = b0 & (need == 2 ? 0x1F : need == 3 ? 0x0F : 0x07);
  for (size_t k = 1; k < need; ++k) {
    const auto bk = static_cast<unsigned char>(text[i + k]);
    if ((bk & 0xC0) != 0x80) return 0;
    cp = (cp << 6) | (bk & 0x3F);
  }
  const uint32_t minimum = need == 2 ? 0x80 : need == 3 ? 0x800 : 0x10000;
  if (cp < minimum || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF) || cp == 0xFFFE || cp == 0xFFFF) return 0;
  return need;
}

// Repair invalid UTF-8 in `text` (used for Markdown lines, whose content is
// buffered line-by-line). Valid sequences are copied verbatim; anything else
// becomes one U+FFFD per bad lead/continuation byte.
std::string repairUtf8(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  size_t i = 0;
  while (i < text.size()) {
    const auto b = static_cast<unsigned char>(text[i]);
    if (b < 0x80) {
      out.push_back(text[i]);
      ++i;
    } else if (b >= 0xC2 && b <= 0xF4) {
      uint32_t cp = 0;
      const size_t len = utf8SeqLength(text, i, cp);
      if (len == 0) {
        out.append("\xEF\xBF\xBD");
        ++i;
      } else {
        out.append(text.substr(i, len));
        i += len;
      }
    } else {
      out.append("\xEF\xBF\xBD");
      ++i;
    }
  }
  return out;
}

void appendEscaped(std::string& out, std::string_view text) {
  for (const char c : text) {
    switch (c) {
      case '&':
        out.append("&amp;");
        break;
      case '<':
        out.append("&lt;");
        break;
      case '>':
        out.append("&gt;");
        break;
      default:
        out.push_back(c);
        break;
    }
  }
}

bool isWordChar(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || static_cast<unsigned char>(c) >= 0x80;
}

// Inline Markdown -> HTML. Japanese UTF-8 passes through untouched: only
// ASCII delimiters are recognised.
std::string inlineMarkdown(std::string_view text) {
  std::string out;
  size_t i = 0;
  while (i < text.size()) {
    const char c = text[i];
    if (c == '`') {
      const size_t end = text.find('`', i + 1);
      if (end != std::string_view::npos) {
        out.append("<code>");
        appendEscaped(out, text.substr(i + 1, end - i - 1));
        out.append("</code>");
        i = end + 1;
        continue;
      }
      out.push_back(c);
      ++i;
      continue;
    }
    if ((c == '*' || c == '_') && i + 1 < text.size() && text[i + 1] == c) {
      const std::string pair(1, c);
      const size_t end = text.find(pair + c, i + 2);
      if (end != std::string_view::npos && end > i + 2) {
        out.append("<strong>");
        out.append(inlineMarkdown(text.substr(i + 2, end - i - 2)));
        out.append("</strong>");
        i = end + 2;
        continue;
      }
      out.push_back(c);
      ++i;
      continue;
    }
    if (c == '*') {
      const size_t end = text.find('*', i + 1);
      if (end != std::string_view::npos && end > i + 1) {
        out.append("<em>");
        out.append(inlineMarkdown(text.substr(i + 1, end - i - 1)));
        out.append("</em>");
        i = end + 1;
        continue;
      }
      out.push_back(c);
      ++i;
      continue;
    }
    if (c == '_') {
      // `_` emphasis only at a word boundary (snake_case stays literal).
      const bool openOk = i == 0 || !isWordChar(text[i - 1]);
      if (openOk) {
        const size_t end = text.find('_', i + 1);
        if (end != std::string_view::npos && end > i + 1 && (end + 1 >= text.size() || !isWordChar(text[end + 1]))) {
          out.append("<em>");
          out.append(inlineMarkdown(text.substr(i + 1, end - i - 1)));
          out.append("</em>");
          i = end + 1;
          continue;
        }
      }
      out.push_back(c);
      ++i;
      continue;
    }
    if (c == '[' || (c == '!' && i + 1 < text.size() && text[i + 1] == '[')) {
      const size_t start = c == '!' ? i + 1 : i;
      const size_t closeBracket = text.find(']', start + 1);
      if (closeBracket != std::string_view::npos && closeBracket + 1 < text.size() && text[closeBracket + 1] == '(') {
        const size_t closeParen = text.find(')', closeBracket + 2);
        if (closeParen != std::string_view::npos) {
          // Link/image: keep only the visible text, drop the destination.
          out.append(inlineMarkdown(text.substr(start + 1, closeBracket - start - 1)));
          i = closeParen + 1;
          continue;
        }
      }
      out.push_back(c);
      ++i;
      continue;
    }
    if (c == '&' || c == '<' || c == '>') {
      appendEscaped(out, std::string_view(&c, 1));
    } else {
      out.push_back(c);
    }
    ++i;
  }
  return out;
}

std::string trim(std::string_view text) {
  size_t begin = 0;
  while (begin < text.size() && (text[begin] == ' ' || text[begin] == '\t')) ++begin;
  size_t end = text.size();
  while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r')) --end;
  return std::string(text.substr(begin, end - begin));
}

int headingLevel(std::string_view line) {
  size_t i = 0;
  while (i < line.size() && i < 3 && (line[i] == ' ' || line[i] == '\t')) ++i;
  int level = 0;
  while (i < line.size() && line[i] == '#') {
    ++level;
    ++i;
  }
  if (level < 1 || level > 6) return 0;
  if (i < line.size() && line[i] != ' ' && line[i] != '\t') return 0;
  return level;
}

bool isFence(std::string_view line) {
  size_t i = 0;
  while (i < line.size() && i < 3 && (line[i] == ' ' || line[i] == '\t')) ++i;
  return line.substr(i, 3) == "```";
}

bool parseListItem(std::string_view line, int& listType, std::string& content) {
  size_t i = 0;
  while (i < line.size() && i < 3 && (line[i] == ' ' || line[i] == '\t')) ++i;
  if (i + 1 < line.size() && (line[i] == '-' || line[i] == '*' || line[i] == '+') && line[i + 1] == ' ') {
    listType = 1;  // ul
    content = std::string(line.substr(i + 2));
    return true;
  }
  size_t j = i;
  while (j < line.size() && std::isdigit(static_cast<unsigned char>(line[j]))) ++j;
  if (j > i && j + 1 < line.size() && (line[j] == '.' || line[j] == ')') && line[j + 1] == ' ') {
    listType = 2;  // ol
    content = std::string(line.substr(j + 2));
    return true;
  }
  return false;
}

}  // namespace

const char* TxtToHtml::cacheVersionTag(std::string_view filename) {
  return hasMarkdownExtension(filename) ? "<!-- MD_CACHE_VERSION: 2 -->" : "<!-- TXT_CACHE_VERSION: 2 -->";
}

size_t TxtToHtml::escapedHtmlSize(const std::string_view text) {
  size_t size = 0;
  for (const char c : text) {
    size += c == '&' ? 5 : (c == '<' || c == '>') ? 4 : 1;
  }
  return size;
}

void TxtToHtml::appendEscapedHtml(std::string& out, const std::string_view text) {
  TxtToHtml::streamEscapedHtml([&out](std::string_view fragment) { out.append(fragment); }, text);
}

namespace {

// Markdown conversion: line-oriented state machine over the same readFn
// stream. Fenced code blocks are buffered until the closing fence so their
// line breaks survive; all other constructs are emitted per line. All output
// goes through `sink` (the caller's buffered writer) so ordering is kept.
class MarkdownStreamer {
 public:
  using Sink = std::function<void(std::string_view)>;
  MarkdownStreamer(Sink sink) : sink_(std::move(sink)) {}

  void feedLine(std::string_view rawLine) {
    const std::string line = repairUtf8(rawLine);
    if (inFence_) {
      if (isFence(line)) {
        flushFence();
        inFence_ = false;
      } else {
        codeLines_.push_back(line);
      }
      return;
    }
    if (isFence(line)) {
      closeList();
      inFence_ = true;
      codeLines_.clear();
      return;
    }
    const int level = headingLevel(line);
    if (level > 0) {
      closeList();
      std::string content = trim(line.substr(line.find('#') + level));
      // Strip a CommonMark-style closing hash sequence ("# Title #").
      if (!content.empty() && content.back() == '#') {
        size_t end = content.size();
        while (end > 0 && content[end - 1] == '#') --end;
        if (end == 0 || content[end - 1] == ' ') content.erase(end);
      }
      writeStr("<h" + std::to_string(level) + ">" + inlineMarkdown(content) + "</h" + std::to_string(level) + ">\n");
      return;
    }
    {
      size_t i = 0;
      while (i < line.size() && i < 3 && (line[i] == ' ' || line[i] == '\t')) ++i;
      if (i < line.size() && line[i] == '>') {
        closeList();
        std::string content = line.substr(i + 1);
        if (!content.empty() && content[0] == ' ') content.erase(0, 1);
        writeStr("<blockquote>" + inlineMarkdown(trim(content)) + "</blockquote>\n");
        return;
      }
    }
    int listType = 0;
    std::string content;
    if (parseListItem(line, listType, content)) {
      if (listType != openList_) {
        closeList();
        openList_ = listType;
        writeStr(listType == 1 ? "<ul>\n" : "<ol>\n");
      }
      writeStr("<li>" + inlineMarkdown(trim(content)) + "</li>\n");
      return;
    }
    closeList();
    if (!trim(line).empty()) {
      writeStr(inlineMarkdown(line) + "\n");
    }
  }

  void finish() {
    if (inFence_) {
      flushFence();
      inFence_ = false;
    }
    closeList();
  }

 private:
  void flushFence() {
    writeStr("<pre><code>");
    for (const auto& codeLine : codeLines_) {
      appendEscapedToOut(codeLine);
      writeStr("\n");
    }
    writeStr("</code></pre>\n");
  }

  void closeList() {
    if (openList_ != 0) {
      writeStr(openList_ == 1 ? "</ul>\n" : "</ol>\n");
      openList_ = 0;
    }
  }

  void appendEscapedToOut(std::string_view text) {
    for (const char c : text) {
      switch (c) {
        case '&':
          writeStr("&amp;");
          break;
        case '<':
          writeStr("&lt;");
          break;
        case '>':
          writeStr("&gt;");
          break;
        default:
          writeStr(std::string_view(&c, 1));
          break;
      }
    }
  }

  void writeStr(std::string_view s) { sink_(s); }

  Sink sink_;
  std::vector<std::string> codeLines_;
  bool inFence_ = false;
  int openList_ = 0;
};

}  // namespace

bool TxtToHtml::stream(std::string_view filename, void* readerCtx, int (*readFn)(void* ctx, uint8_t* buf, size_t size),
                       Print& out) {
  constexpr size_t IN_BUF_SIZE = 8192;
  constexpr size_t OUT_BUF_SIZE = 8192;

  auto inBuf = makeUniqueNoThrow<uint8_t[]>(IN_BUF_SIZE);
  auto outBuf = makeUniqueNoThrow<uint8_t[]>(OUT_BUF_SIZE);
  if (!inBuf || !outBuf) {
    LOG_ERR("TXT", "OOM: TXT/MD HTML streaming buffers");
    return false;
  }

  size_t outPos = 0;
  bool outputOk = true;
  auto flushOut = [&]() {
    if (outPos > 0) {
      const size_t written = out.write(outBuf.get(), outPos);
      outputOk = outputOk && (written == outPos);
      outPos = 0;
    }
  };

  auto writeByte = [&](uint8_t b) {
    outBuf[outPos++] = b;
    if (outPos == OUT_BUF_SIZE) flushOut();
  };

  auto writeStr = [&](std::string_view s) {
    for (char c : s) {
      writeByte(static_cast<uint8_t>(c));
    }
  };

  writeStr("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n");
  writeStr(cacheVersionTag(filename));
  writeByte('\n');
  writeStr("<!DOCTYPE html>\n<html>\n<head><title>");
  streamEscapedHtml(writeStr, fileNameWithoutExtension(filename));
  writeStr("</title></head>\n<body>\n");

  const bool isMarkdown = hasMarkdownExtension(filename);
  MarkdownStreamer markdownStreamer((MarkdownStreamer::Sink(writeStr)));
  std::string pendingLine;
  bool isStart = true;

  auto feedLine = [&](std::string_view line) {
    if (isMarkdown) {
      markdownStreamer.feedLine(line);
    } else {
      // Plain TXT: upstream byte-level behaviour (UTF-8 repair, escaping,
      // leading/mid-line space handling, <br /> per line) on the buffered
      // line. Trailing spaces at end-of-line are dropped, as upstream did.
      const std::string repaired = repairUtf8(line);
      bool atLineStart = true;
      size_t pendingSpaces = 0;
      for (char c : repaired) {
        if (c == ' ') {
          if (atLineStart) {
            writeStr("&#160;");
          } else {
            ++pendingSpaces;
          }
          continue;
        }
        if (pendingSpaces > 0) {
          for (size_t s = 0; s + 1 < pendingSpaces; ++s) writeStr("&#160;");
          writeByte(' ');
          pendingSpaces = 0;
        }
        atLineStart = false;
        if (c == '&' || c == '<' || c == '>') {
          streamEscapedHtml(writeStr, std::string_view(&c, 1));
        } else if (static_cast<unsigned char>(c) < 0x20 && c != '\t') {
          writeByte(' ');
        } else {
          writeByte(static_cast<uint8_t>(c));
        }
      }
      writeStr("<br />");
    }
  };

  int bytesRead = 0;
  while ((bytesRead = readFn(readerCtx, inBuf.get(), IN_BUF_SIZE)) > 0) {
    int startIdx = 0;
    if (isStart) {
      isStart = false;
      if (bytesRead >= 3 && inBuf[0] == 0xEF && inBuf[1] == 0xBB && inBuf[2] == 0xBF) {
        startIdx = 3;
      }
    }
    for (int i = startIdx; i < bytesRead; i++) {
      const char c = static_cast<char>(inBuf[i]);
      if (c == '\r') continue;
      if (c == '\n') {
        feedLine(pendingLine);
        pendingLine.clear();
      } else {
        pendingLine.push_back(c);
      }
    }
  }

  if (bytesRead < 0) {
    LOG_ERR("TXT", "Read error while streaming TXT/MD: %.*s", static_cast<int>(filename.size()), filename.data());
    return false;
  }

  if (!pendingLine.empty() || isMarkdown) {
    feedLine(pendingLine);
  }
  if (isMarkdown) markdownStreamer.finish();

  writeStr("\n</body>\n</html>\n");
  flushOut();
  if (!outputOk) {
    LOG_ERR("TXT", "Failed to stream complete HTML (write error or disk full)");
    return false;
  }
  return true;
}

bool TxtToHtml::stream(std::string_view filename, std::string_view content, Print& out) {
  struct ViewReader {
    std::string_view s;
    size_t pos = 0;
  } reader{content, 0};

  return stream(
      filename, &reader,
      [](void* ctx, uint8_t* buf, size_t size) -> int {
        auto* r = static_cast<ViewReader*>(ctx);
        if (r->pos >= r->s.size()) return 0;
        const size_t n = std::min(size, r->s.size() - r->pos);
        memcpy(buf, r->s.data() + r->pos, n);
        r->pos += n;
        return static_cast<int>(n);
      },
      out);
}
