// MarkdownLine ホストテスト。
//   bash test/run_markdown_line_test.sh
//
// lib/Txt/MarkdownLine.h の純粋な変換ロジックを検証する。

#include <cstdio>
#include <string>

#include "MarkdownLine.h"

namespace {

int failures = 0;
int checks = 0;

void check(const bool ok, const std::string& what) {
  checks++;
  if (!ok) {
    std::printf("  FAIL: %s\n", what.c_str());
    failures++;
  }
}

void checkEq(const std::string& got, const std::string& want, const char* what) {
  checks++;
  if (got != want) {
    std::printf("  FAIL: %s: got [%s] want [%s]\n", what, got.c_str(), want.c_str());
    failures++;
  }
}

void expect(MarkdownLine::Processor& p, const std::string& raw, const std::string& wantText,
            MarkdownLine::Style wantStyle, int wantIndent, bool wantSkip, const char* what) {
  auto got = p.process(raw);
  checkEq(got.text, wantText, what);
  check(got.style == wantStyle, std::string(what) + " style");
  check(got.indentPx == wantIndent, std::string(what) + " indent");
  check(got.skip == wantSkip, std::string(what) + " skip");
}

}  // namespace

int main() {
  using namespace MarkdownLine;

  // Extension detection (case-insensitive).
  check(isMarkdownPath("book.md"), ".md");
  check(isMarkdownPath("BOOK.MD"), ".MD");
  check(isMarkdownPath("/sd/book.markdown"), ".markdown");
  check(isMarkdownPath("dir/Book.MarkDown"), ".MarkDown");
  check(!isMarkdownPath("book.txt"), ".txt not markdown");
  check(!isMarkdownPath("book.md.bak"), ".md.bak not markdown");
  check(!isMarkdownPath("noext"), "no extension");

  {
    Processor p;
    // Headings
    expect(p, "# Title", "Title", Style::Bold, 0, false, "h1");
    expect(p, "## Section **bold**", "Section bold", Style::Bold, 0, false, "h2 inline");
    expect(p, "### Deep", "Deep", Style::Bold, 0, false, "h3");
    expect(p, "#NoSpace", "#NoSpace", Style::Regular, 0, false, "no space not heading");
    expect(p, "#", "", Style::Bold, 0, false, "bare hash");
  }
  {
    Processor p;
    // HTML comments: single-line and multi-line
    expect(p, "<!-- single -->", "", Style::Regular, 0, true, "single-line comment");
    expect(p, "<!-- start", "", Style::Regular, 0, true, "comment open");
    expect(p, "hidden **text**", "", Style::Regular, 0, true, "comment interior");
    expect(p, "still hidden -->", "", Style::Regular, 0, true, "comment close");
    expect(p, "Visible", "Visible", Style::Regular, 0, false, "after comment");
    expect(p, "  <!-- indented -->", "", Style::Regular, 0, true, "indented comment");
  }
  {
    Processor p;
    // Fenced code blocks (``` and ~~~), interior kept verbatim + indent.
    expect(p, "```cpp", "", Style::Regular, 0, true, "fence open");
    expect(p, "# not a heading", "# not a heading", Style::Regular, 16, false, "code interior");
    expect(p, "**not bold** [x](y)", "**not bold** [x](y)", Style::Regular, 16, false, "code no inline");
    expect(p, "```", "", Style::Regular, 0, true, "fence close");
    expect(p, "# After", "After", Style::Bold, 0, false, "after code");
    expect(p, "~~~", "", Style::Regular, 0, true, "tilde fence open");
    expect(p, "code", "code", Style::Regular, 16, false, "tilde interior");
    expect(p, "~~~", "", Style::Regular, 0, true, "tilde fence close");
  }
  {
    Processor p;
    // Blockquotes
    expect(p, "> quoted **text**", "quoted text", Style::Regular, 16, false, "blockquote");
    expect(p, ">no space", "no space", Style::Regular, 16, false, "blockquote no space");
    expect(p, "plain", "plain", Style::Regular, 0, false, "plain");
  }
  {
    Processor p;
    // Unordered lists, preserving leading indentation.
    expect(p, "- item one", "\xE2\x80\xA2 item one", Style::Regular, 0, false, "dash list");
    expect(p, "* item two", "\xE2\x80\xA2 item two", Style::Regular, 0, false, "star list");
    expect(p, "+ item three", "\xE2\x80\xA2 item three", Style::Regular, 0, false, "plus list");
    expect(p, "  - nested item", "  \xE2\x80\xA2 nested item", Style::Regular, 0, false, "nested list");
    expect(p, "- **bold** and `code`", "\xE2\x80\xA2 bold and code", Style::Regular, 0, false, "list inline");
    expect(p, "-not a list", "-not a list", Style::Regular, 0, false, "dash no space");
    expect(p, "1. numbered stays", "1. numbered stays", Style::Regular, 0, false, "ordered untouched");
  }
  {
    Processor p;
    // Inline formatting.
    expect(p, "See [the docs](https://example.com) now", "See the docs now", Style::Regular, 0, false, "link");
    expect(p, "**bold** and __strong__", "bold and strong", Style::Regular, 0, false, "bold forms");
    expect(p, "Use `code` here", "Use code here", Style::Regular, 0, false, "inline code");
    expect(p, "[**label**](http://x)", "label", Style::Regular, 0, false, "bold label");
    expect(p, "Japanese **太字** and `コード`", "Japanese 太字 and コード", Style::Regular, 0, false, "japanese inline");
    expect(p, "日本語の本文です。", "日本語の本文です。", Style::Regular, 0, false, "japanese plain");
    expect(p, "unmatched ** star", "unmatched ** star", Style::Regular, 0, false, "unmatched bold kept");
    expect(p, "a [broken](link", "a [broken](link", Style::Regular, 0, false, "broken link kept");
    expect(p, "", "", Style::Regular, 0, false, "empty line");
  }

  std::printf("%d checks, %d failures\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
