#pragma once

// .md のページ分割。見出し・リスト・引用・コード・表などをブロックごとに画面の行へ
// 変換する。描画やSDに依存しないのでホストでテストできる
// （test/run_markdown_page_layout_test.sh）。
//
// 表示される文字は原文のバイト列と対応しない（記号が消え、表は並べ替わる）ので、
// ページの先頭は「ブロックの先頭のバイト位置 + そのブロックで飛ばす表示行数」で表す。
// 行数はブロックを毎回同じ手順で組み直して数えるため、どのページから描き始めても
// 続きがずれない。

#include <string>
#include <string_view>
#include <vector>

#include "MarkdownInline.h"
#include "TxtPageLayout.h"

namespace Markdown {

using TxtPageLayout::Line;
using TxtPageLayout::Params;
using TxtPageLayout::Run;
using TxtPageLayout::Window;

inline bool isMarkdownPath(const std::string_view path) {
  const size_t dot = path.find_last_of("./\\");
  if (dot == std::string_view::npos || path[dot] != '.') return false;
  std::string ext(path.substr(dot + 1));
  for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return ext == "md" || ext == "markdown";
}

constexpr uint32_t NO_TABLE = UINT32_MAX;

struct PagePos {
  enum State : uint8_t { IN_CODE = 1, IN_COMMENT = 2, MID_LINE = 4, TILDE_FENCE = 8 };
  uint32_t offset = 0;        // ブロックの先頭
  uint32_t table = NO_TABLE;  // 表の行なら、表の見出し行の位置
  uint16_t skip = 0;          // ブロックの先頭から飛ばす表示行数
  uint8_t state = 0;

  bool operator==(const PagePos&) const = default;
};

// 表の列幅。表の先頭から Window 1つ分までの行で決めるので、表の途中のページから
// 組み直しても同じ結果になる。
struct TableLayout {
  enum class Align : uint8_t { Left, Center, Right };
  uint32_t offset = NO_TABLE;
  bool grid = false;  // false なら1行ずつ「見出し: 値」で並べる
  std::vector<StyledText> headers;
  std::vector<Align> aligns;
  std::vector<int> widths;
};

namespace detail {

constexpr int INDENT_PX = 16;         // 引用・コードの字下げ
constexpr int SPACE_INDENT_PX = 8;    // 行頭の空白1つぶんの字下げ
constexpr int CELL_PADDING_PX = 5;    // 表のセルの左右の余白
constexpr int MAX_MIN_COLUMN_EM = 6;  // 列の最小幅の上限（全角の文字数）

inline std::string_view trim(std::string_view s) {
  while (!s.empty() && isSpace(s.front())) s.remove_prefix(1);
  while (!s.empty() && isSpace(s.back())) s.remove_suffix(1);
  return s;
}

inline std::vector<std::string_view> splitRow(std::string_view line) {
  line = trim(line);
  if (!line.empty() && line.front() == '|') line.remove_prefix(1);
  std::vector<std::string_view> cells;
  size_t begin = 0;
  for (size_t i = 0; i < line.size(); i++) {
    if (line[i] == '\\') {
      i++;
    } else if (line[i] == '|') {
      cells.push_back(trim(line.substr(begin, i - begin)));
      begin = i + 1;
    }
  }
  if (!trim(line.substr(std::min(begin, line.size()))).empty()) cells.push_back(trim(line.substr(begin)));
  return cells;
}

// 表の中では、コードの中でも `\|` が '|' を表す。
inline StyledText parseCell(const std::string_view cell, const uint8_t style) {
  std::string unescaped;
  for (size_t i = 0; i < cell.size(); i++) {
    if (cell[i] == '\\' && i + 1 < cell.size() && cell[i + 1] == '|') continue;
    unescaped += cell[i];
  }
  StyledText out;
  parseInline(unescaped, style, out);
  return out;
}

inline bool parseSeparator(const std::string_view line, std::vector<TableLayout::Align>& aligns) {
  aligns.clear();
  if (line.find('-') == std::string_view::npos || line.find('|') == std::string_view::npos) return false;
  for (std::string_view cell : splitRow(line)) {
    const bool left = !cell.empty() && cell.front() == ':';
    if (left) cell.remove_prefix(1);
    const bool right = !cell.empty() && cell.back() == ':';
    if (right) cell.remove_suffix(1);
    if (cell.empty() || cell.find_first_not_of('-') != std::string_view::npos) return false;
    aligns.push_back(right ? (left ? TableLayout::Align::Center : TableLayout::Align::Right)
                           : TableLayout::Align::Left);
  }
  return !aligns.empty();
}

inline bool isTableRow(const std::string_view line) { return line.find('|') != std::string_view::npos; }

inline bool isThematicBreak(const std::string_view trimmed) {
  if (trimmed.empty() || (trimmed[0] != '-' && trimmed[0] != '*' && trimmed[0] != '_')) return false;
  int count = 0;
  for (const char c : trimmed) {
    if (c == trimmed[0]) {
      count++;
    } else if (!isSpace(c)) {
      return false;
    }
  }
  return count >= 3;
}

inline bool isSetextUnderline(const std::string_view line) {
  const std::string_view s = trim(line);
  return !s.empty() && (s[0] == '=' || s[0] == '-') && s.find_first_not_of(s[0]) == std::string_view::npos;
}

// 見出しの '#' の数。見出しでなければ 0。
inline size_t headingLevel(const std::string_view s) {
  if (s.empty() || s[0] != '#') return 0;
  const size_t n = runLength(s, 0);
  return n <= 6 && (n == s.size() || isSpace(s[n])) ? n : 0;
}

inline std::string_view headingText(const std::string_view s, const size_t level) {
  std::string_view text = trim(s.substr(level));
  const size_t last = text.find_last_not_of('#');
  if (last == std::string_view::npos) return {};
  if (last + 1 < text.size() && isSpace(text[last])) text = trim(text.substr(0, last));
  return text;
}

// リストの記号（"-" や "12."）の長さ。リストでなければ 0。
inline size_t listMarkerLength(const std::string_view s) {
  size_t n = 0;
  if (!s.empty() && (s[0] == '-' || s[0] == '*' || s[0] == '+')) {
    n = 1;
  } else {
    while (n < s.size() && n < 9 && std::isdigit(static_cast<unsigned char>(s[n]))) n++;
    if (n == 0 || n >= s.size() || (s[n] != '.' && s[n] != ')')) return 0;
    n++;
  }
  return n == s.size() || isSpace(s[n]) ? n : 0;
}

inline size_t leadingColumns(const std::string_view s) {
  size_t columns = 0;
  for (const char c : s) {
    if (!isSpace(c)) break;
    columns += c == '\t' ? 4 : 1;
  }
  return columns;
}

template <typename Env>
class Paginator {
 public:
  Paginator(Window& window, TableLayout& table, const Params& params, Env& env, std::vector<Line>* out)
      : window_(window), table_(table), params_(params), env_(env), out_(out) {}

  // pos から1ページを組み、次のページの先頭を next に入れる。読み込みに失敗したら false。
  bool run(PagePos pos, PagePos& next) {
    if (out_) out_->clear();
    // ページが埋まった後も、次の表示行が現れるまでは進める。末尾がコメントなどの
    // 見えない行だけのとき、空のページを作らないため。
    while (pos.offset < params_.fileSize) {
      PagePos after;
      if (!layoutBlock(pos, after)) return false;
      if (overflow_) {
        next = pos;
        next.skip = static_cast<uint16_t>(blockLines_ - 1);
        return true;
      }
      pos = after;
    }
    next = pos;
    return true;
  }

 private:
  Window& window_;
  TableLayout& table_;
  const Params& params_;
  Env& env_;
  std::vector<Line>* out_;
  int pageLines_ = 0;
  int blockLines_ = 0;
  int skip_ = 0;
  bool overflow_ = false;

  struct SourceLine {
    std::string_view text;
    size_t next = 0;       // 次の行の位置
    bool complete = true;  // false なら Window の終わりで切れている
  };

  SourceLine lineAt(const size_t offset) const {
    SourceLine line;
    if (!window_.contains(offset)) {
      line.next = offset;
      line.complete = offset >= params_.fileSize;
      return line;
    }
    const auto* const begin = reinterpret_cast<const char*>(window_.data + (offset - window_.start));
    size_t size = window_.end() - offset;
    if (const void* newline = std::memchr(begin, '\n', size)) {
      size = static_cast<size_t>(static_cast<const char*>(newline) - begin);
      line.next = offset + size + 1;
      if (size > 0 && begin[size - 1] == '\r') size--;
    } else if (window_.end() < params_.fileSize) {
      line.complete = false;
      // 文字の途中で切らない
      size_t cut = size;
      while (cut > 1 && size - cut < 4 && (static_cast<unsigned char>(begin[cut - 1]) & 0xC0) == 0x80) cut--;
      if (cut > 1 && static_cast<unsigned char>(begin[cut - 1]) >= 0xC0) size = cut - 1;
      line.next = offset + size;
    } else {
      line.next = params_.fileSize;
    }
    line.text = std::string_view(begin, size);
    return line;
  }

  // ---- 表示行の出力 ----

  // この行を表示するか。ページがあふれたら overflow_ を立てる。
  bool nextLineVisible() {
    if (overflow_) return false;
    blockLines_++;
    if (blockLines_ <= skip_) return false;
    if (pageLines_ >= params_.linesPerPage) {
      overflow_ = true;
      return false;
    }
    pageLines_++;
    return out_ != nullptr;
  }

  // text の [begin, end) を書体ごとに分けて runs に足す。
  void appendRuns(const StyledText& text, size_t begin, const size_t end, int x, std::vector<Run>& runs) {
    for (const Span& span : text.spans) {
      if (span.end <= begin) continue;
      if (begin >= end) break;
      const size_t stop = std::min(span.end, end);
      Run run{text.text.substr(begin, stop - begin), span.style, x, 0};
      run.width = env_.measure(run.text, span.style);
      x += run.width;
      runs.push_back(std::move(run));
      begin = stop;
    }
  }

  // begin から width に収まる範囲の終わり。必ず1文字以上進む。
  size_t breakAfter(const StyledText& text, const size_t begin, int width) {
    constexpr size_t PIECE = 1024;  // 1行に入りきらない量。長い段落で毎回全体を複製しない
    size_t pos = begin;
    for (const Span& span : text.spans) {
      while (pos < span.end) {
        size_t stop = std::min(span.end, pos + PIECE);
        while (stop < span.end && stop > pos + 1 && (static_cast<unsigned char>(text.text[stop]) & 0xC0) == 0x80) {
          stop--;
        }
        std::string piece = text.text.substr(pos, stop - pos);
        const size_t fitted = env_.fit(piece, span.style, width);
        if (fitted < piece.size()) {
          pos += fitted;
          if (pos == begin) return begin + TxtPageLayout::codepointLen(text.text, begin);
          return TxtPageLayout::backUpToSpace(text.text, begin, pos);
        }
        pos = stop;
        if (pos < text.text.size()) width -= env_.measure(piece, span.style);
      }
    }
    return pos;
  }

  // 折り返して、行ごとに sink(begin, end) を呼ぶ。空なら1回も呼ばない。
  template <typename Sink>
  void wrap(const StyledText& text, const int firstWidth, const int restWidth, Sink&& sink) {
    size_t begin = 0;
    while (begin < text.text.size()) {
      const size_t end = breakAfter(text, begin, std::max(1, begin == 0 ? firstWidth : restWidth));
      if (!sink(begin, end)) return;
      begin = end < text.text.size() && text.text[end] == ' ' ? end + 1 : end;
    }
  }

  void emitEmpty() {
    if (nextLineVisible()) out_->emplace_back();
  }

  // 本文。marker があれば左に置き、2行目以降は marker の右にそろえる。
  void emitText(const StyledText& text, const int indent, const std::string& marker = {}) {
    int bodyX = indent;
    int markerWidth = 0;
    if (!marker.empty()) {
      const std::string spaced = marker + " ";
      env_.prepare(spaced, 1);
      bodyX += env_.measure(spaced, 0);
      markerWidth = env_.measure(marker, 0);
    }
    bodyX = std::min(bodyX, params_.viewportWidth * 2 / 3);
    const int width = params_.viewportWidth - bodyX;
    bool first = true;
    const auto emitLine = [&](const size_t begin, const size_t end) {
      if (nextLineVisible()) {
        Line line;
        line.indent = indent;
        if (first && !marker.empty()) line.runs.push_back(Run{marker, REGULAR, indent, markerWidth});
        appendRuns(text, begin, end, bodyX, line.runs);
        out_->push_back(std::move(line));
      }
      first = false;
      return !overflow_;
    };
    if (text.text.empty()) {
      if (!marker.empty()) emitLine(0, 0);
      return;
    }
    env_.prepare(text.text, text.fontStyleMask());
    wrap(text, width, width, emitLine);
  }

  // ---- 表 ----

  // 表の先頭から列幅を決める。
  bool prepareTable(const uint32_t offset) {
    if (table_.offset == offset) return true;
    if (!window_.contains(offset) && !env_.load(offset, window_)) return false;
    while (true) {
      const bool complete = measureTable(offset);
      if (complete || window_.start == offset) break;
      if (!env_.load(offset, window_)) return false;
    }
    table_.offset = offset;
    return true;
  }

  // 表の終わりまで Window に入っていれば true。
  bool measureTable(const uint32_t offset) {
    const SourceLine header = lineAt(offset);
    const SourceLine separator = lineAt(header.next);
    parseSeparator(separator.text, table_.aligns);
    const size_t columns = table_.aligns.size();

    table_.headers.clear();
    table_.headers.resize(columns);
    std::vector<int> natural(columns, 0);
    std::vector<int> minimum(columns, 0);
    const std::string em = "\xE3\x81\x82";  // あ
    env_.prepare(em, 1);
    const int emPx = std::max(1, env_.measure(em, 0));

    const auto measureRow = [&](const std::string_view row, const bool isHeader) {
      const auto cells = splitRow(row);
      for (size_t c = 0; c < columns && c < cells.size(); c++) {
        StyledText cell = parseCell(cells[c], isHeader ? BOLD : REGULAR);
        env_.prepare(cell.text, cell.fontStyleMask());
        int width = 0;
        size_t begin = 0;
        for (const Span& span : cell.spans) {
          const std::string piece = cell.text.substr(begin, span.end - begin);
          width += env_.measure(piece, span.style);
          // 途中で折り返したくない英単語の幅
          for (size_t word = 0; word < piece.size(); word++) {
            size_t stop = word;
            while (stop < piece.size() && std::isgraph(static_cast<unsigned char>(piece[stop]))) stop++;
            if (stop == word) continue;
            minimum[c] = std::max(minimum[c], env_.measure(piece.substr(word, stop - word), span.style));
            word = stop;
          }
          begin = span.end;
        }
        natural[c] = std::max(natural[c], width);
        if (isHeader) table_.headers[c] = std::move(cell);
      }
    };
    measureRow(header.text, true);

    size_t at = separator.next;
    bool complete = separator.complete;
    while (complete && at < params_.fileSize) {
      const SourceLine row = lineAt(at);
      if (!row.complete) {
        complete = false;
        break;
      }
      if (!isTableRow(row.text)) break;
      measureRow(row.text, false);
      at = row.next;
    }

    const int available = params_.viewportWidth - 1 - static_cast<int>(columns) * 2 * CELL_PADDING_PX;
    int naturalSum = 0;
    int minimumSum = 0;
    for (size_t c = 0; c < columns; c++) {
      natural[c] = std::max(natural[c], emPx);
      minimum[c] = std::min(natural[c], std::clamp(minimum[c], emPx * 3, emPx * MAX_MIN_COLUMN_EM));
      naturalSum += natural[c];
      minimumSum += minimum[c];
    }
    table_.widths = natural;
    table_.grid = minimumSum <= available;
    if (table_.grid && naturalSum > available) {
      const int extra = available - minimumSum;
      const int wanted = naturalSum - minimumSum;
      for (size_t c = 0; c < columns; c++) {
        table_.widths[c] =
            minimum[c] + static_cast<int>(static_cast<int64_t>(natural[c] - minimum[c]) * extra / wanted);
      }
    }
    return complete;
  }

  void emitGridRow(const std::vector<StyledText>& cells) {
    std::vector<std::vector<std::pair<size_t, size_t>>> wrapped(cells.size());
    size_t rows = 1;
    for (size_t c = 0; c < cells.size(); c++) {
      env_.prepare(cells[c].text, cells[c].fontStyleMask());
      wrap(cells[c], table_.widths[c], table_.widths[c], [&](const size_t begin, const size_t end) {
        wrapped[c].emplace_back(begin, end);
        return true;
      });
      rows = std::max(rows, wrapped[c].size());
    }
    for (size_t r = 0; r < rows && !overflow_; r++) {
      if (!nextLineVisible()) continue;
      Line line;
      line.top = r == 0;
      line.bottom = r + 1 == rows;
      line.verticals.push_back(0);
      int left = 0;
      for (size_t c = 0; c < cells.size(); c++) {
        if (r < wrapped[c].size()) {
          env_.prepare(cells[c].text, cells[c].fontStyleMask());
          const size_t firstRun = line.runs.size();
          appendRuns(cells[c], wrapped[c][r].first, wrapped[c][r].second, left + CELL_PADDING_PX, line.runs);
          int used = 0;
          for (size_t k = firstRun; k < line.runs.size(); k++) used += line.runs[k].width;
          const int space = std::max(0, table_.widths[c] - used);
          const int shift = table_.aligns[c] == TableLayout::Align::Right    ? space
                            : table_.aligns[c] == TableLayout::Align::Center ? space / 2
                                                                             : 0;
          for (size_t k = firstRun; k < line.runs.size(); k++) line.runs[k].x += shift;
        }
        left += table_.widths[c] + 2 * CELL_PADDING_PX;
        line.verticals.push_back(left);
      }
      line.ruleWidth = left;
      out_->push_back(std::move(line));
    }
  }

  // 横に収まらない表は、1行ずつ「見出し: 値」で並べる。
  void emitListRow(const std::vector<StyledText>& cells) {
    size_t last = cells.size();
    for (size_t c = 0; c < cells.size(); c++) {
      if (!cells[c].text.empty()) last = c;
    }
    bool top = true;
    for (size_t c = 0; c < cells.size() && last < cells.size() && !overflow_; c++) {
      if (cells[c].text.empty()) continue;
      StyledText text;
      if (!table_.headers[c].text.empty()) {
        text.append(table_.headers[c]);
        text.append(": ", BOLD);
      }
      text.append(cells[c]);
      env_.prepare(text.text, text.fontStyleMask());
      wrap(text, params_.viewportWidth, params_.viewportWidth - INDENT_PX, [&](const size_t begin, const size_t end) {
        if (nextLineVisible()) {
          Line line;
          line.top = top;
          line.bottom = c == last && end >= text.text.size();
          line.ruleWidth = params_.viewportWidth - 1;
          appendRuns(text, begin, end, begin == 0 ? 0 : INDENT_PX, line.runs);
          out_->push_back(std::move(line));
        }
        top = false;
        return !overflow_;
      });
    }
  }

  void emitTableRow(const std::string_view row) {
    const auto parts = splitRow(row);
    std::vector<StyledText> cells(table_.aligns.size());
    for (size_t c = 0; c < cells.size() && c < parts.size(); c++) cells[c] = parseCell(parts[c], REGULAR);
    if (table_.grid) {
      emitGridRow(cells);
    } else {
      emitListRow(cells);
    }
  }

  // ---- ブロック ----

  bool layoutBlock(const PagePos& pos, PagePos& after) {
    if (pos.table != NO_TABLE && !prepareTable(pos.table)) return false;
    if (!window_.contains(pos.offset) && !env_.load(pos.offset, window_)) return false;
    // ブロックの判定に必要な行が Window に収まらなければ、先頭から読み直す。
    if (window_.start != pos.offset) {
      const SourceLine line = lineAt(pos.offset);
      if (!line.complete || !lineAt(line.next).complete) {
        if (!env_.load(pos.offset, window_)) return false;
      }
    }
    blockLines_ = 0;
    skip_ = pos.skip;
    return layoutLine(pos, after);
  }

  bool layoutLine(const PagePos& pos, PagePos& after) {
    const SourceLine line = lineAt(pos.offset);
    after = PagePos{static_cast<uint32_t>(std::max(line.next, size_t{pos.offset} + 1)), NO_TABLE, 0, 0};
    if (!line.complete) after.state = PagePos::MID_LINE;
    const std::string_view trimmed = trim(line.text);
    const size_t columns = leadingColumns(line.text);
    const bool midLine = pos.state & PagePos::MID_LINE;

    if (pos.state & PagePos::IN_COMMENT) {
      if (line.text.find("-->") == std::string_view::npos) after.state |= PagePos::IN_COMMENT;
      return true;
    }
    if (pos.state & PagePos::IN_CODE) {
      const std::string_view fence = pos.state & PagePos::TILDE_FENCE ? "~~~" : "```";
      if (!midLine && trimmed.starts_with(fence) && trimmed.find_first_not_of(fence[0]) == std::string_view::npos) {
        return true;
      }
      after.state |= pos.state & (PagePos::IN_CODE | PagePos::TILDE_FENCE);
      std::string code;
      for (const char c : line.text) code.append(c == '\t' ? "    " : std::string_view(&c, 1));
      StyledText text;
      text.append(code, REGULAR);
      if (text.text.empty()) {
        emitEmpty();
      } else {
        emitText(text, INDENT_PX);
      }
      return true;
    }
    if (midLine) {
      emitParagraph(trimmed, 0, REGULAR);
      return true;
    }
    if (pos.table != NO_TABLE && isTableRow(line.text)) {
      emitTableRow(line.text);
      after.table = pos.table;
      return true;
    }
    if (trimmed.empty()) {
      emitEmpty();
      return true;
    }
    if (trimmed.starts_with("```") || trimmed.starts_with("~~~")) {
      // ```a``` のように1行で閉じているものは行内のコード
      if (trimmed[0] == '~' || trimmed.find('`', runLength(trimmed, 0)) == std::string_view::npos) {
        after.state |= PagePos::IN_CODE | (trimmed[0] == '~' ? PagePos::TILDE_FENCE : 0);
        return true;
      }
    }
    if (trimmed.starts_with("<!--")) {
      if (trimmed.find("-->", 4) == std::string_view::npos) after.state |= PagePos::IN_COMMENT;
      return true;
    }
    if (isThematicBreak(trimmed)) {
      if (nextLineVisible()) {
        Line rule;
        rule.rule = true;
        rule.ruleWidth = params_.viewportWidth - 1;
        out_->push_back(std::move(rule));
      }
      return true;
    }
    if (trimmed[0] == '[') {
      const size_t close = trimmed.find("]:");
      if (close != std::string_view::npos && close > 1 && trimmed.find(']') == close) {
        if (trimmed[1] != '^') return true;  // リンク先の定義は表示しない
        StyledText note;
        parseInline(trim(trimmed.substr(close + 2)), REGULAR, note);
        emitText(note, 0, "[" + std::string(trimmed.substr(2, close - 2)) + "]");
        return true;
      }
    }

    const SourceLine following = lineAt(line.next);
    if (isTableRow(line.text) && line.complete && following.complete) {
      std::vector<TableLayout::Align> aligns;
      if (parseSeparator(following.text, aligns) && aligns.size() == splitRow(line.text).size()) {
        const auto rowsBegin = static_cast<uint32_t>(following.next);
        if (!prepareTable(pos.offset)) return false;
        if (table_.grid) emitGridRow(table_.headers);
        after = PagePos{rowsBegin, pos.offset, 0, 0};
        return true;
      }
    }
    if (headingLevel(trimmed) == 0 && trimmed[0] != '>' && listMarkerLength(trimmed) == 0 && line.complete &&
        following.complete && isSetextUnderline(following.text)) {
      after.offset = static_cast<uint32_t>(following.next);
      emitParagraph(trimmed, 0, BOLD);
      return true;
    }
    layoutContent(trimmed, static_cast<int>(std::min<size_t>(columns, 24)) * SPACE_INDENT_PX);
    return true;
  }

  // 見出し・引用・リスト・段落。
  void layoutContent(std::string_view s, int indent) {
    bool quoted = false;
    while (!s.empty() && s[0] == '>') {
      s = trim(s.substr(1));
      indent += INDENT_PX;
      quoted = true;
    }
    indent = std::min(indent, params_.viewportWidth / 2);
    if (s.empty()) {
      if (quoted) emitEmpty();
      return;
    }
    if (const size_t level = headingLevel(s)) {
      emitParagraph(headingText(s, level), indent, BOLD);
      return;
    }
    if (const size_t n = listMarkerLength(s)) {
      const bool bullet = n == 1;
      StyledText text;
      parseInline(trim(s.substr(n)), REGULAR, text);
      emitText(text, indent, bullet ? "\xE2\x80\xA2" : std::string(s.substr(0, n)));
      return;
    }
    emitParagraph(s, indent, REGULAR);
  }

  void emitParagraph(const std::string_view s, const int indent, const uint8_t style) {
    StyledText text;
    parseInline(s, style, text);
    // <br> やタグだけの行は何も表示しない
    if (trim(text.text).empty()) return;
    emitText(text, indent);
  }
};

}  // namespace detail

// pos から始まる1ページを組む。out が nullptr なら次のページの位置だけを求める。
// window と table は呼び出しをまたいで使い回す（結果には影響しない）。
template <typename Env>
bool layoutPage(Window& window, TableLayout& table, const PagePos& pos, const Params& params, Env& env,
                std::vector<Line>* out, PagePos& next) {
  return detail::Paginator<Env>(window, table, params, env, out).run(pos, next);
}

}  // namespace Markdown
