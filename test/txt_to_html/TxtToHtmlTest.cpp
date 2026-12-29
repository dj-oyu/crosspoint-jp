// TxtToHtml ホストテスト。
//   bash test/run_txt_to_html_test.sh
//
// 上流 crosspoint-reader 2.1.0 の TxtToHtmlTest を移植し、日本語 Markdown
// (日本語 Rust 入門書 src/*.md 相当) のテストを追加した。gtest は使わず
// シンプルなチェック関数で検証する。

#include <cstdio>
#include <string>
#include <string_view>

#include "Print.h"
#include "TxtToHtml.h"

namespace {

int failures = 0;
int checks = 0;

void checkEq(const std::string& got, const std::string& want, const char* what) {
  ++checks;
  if (got != want) {
    ++failures;
    std::printf("FAIL %s\n  got:  %s\n  want: %s\n", what, got.c_str(), want.c_str());
  }
}

void checkTrue(bool ok, const char* what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::printf("FAIL %s\n", what);
  }
}

class StringPrint : public Print {
 public:
  std::string str;
  size_t write(uint8_t b) override {
    str.push_back(static_cast<char>(b));
    return 1;
  }
  size_t write(const uint8_t* buffer, size_t size) override {
    str.append(reinterpret_cast<const char*>(buffer), size);
    return size;
  }
};

const std::string kHeader =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<!-- TXT_CACHE_VERSION: 2 -->\n"
    "<!DOCTYPE html>\n<html>\n<head><title>test</title></head>\n<body>\n";
const std::string kMdHeader =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<!-- MD_CACHE_VERSION: 2 -->\n"
    "<!DOCTYPE html>\n<html>\n<head><title>test</title></head>\n<body>\n";
const std::string kFooter = "\n</body>\n</html>\n";

std::string convert(std::string_view content, std::string_view filename = "test.txt") {
  StringPrint out;
  checkTrue(TxtToHtml::stream(filename, content, out), "stream returns true");
  return out.str;
}

std::string mdConvert(std::string_view content) { return convert(content, "test.md"); }

// --- Plain TXT (upstream behaviour) ---------------------------------------

void testLeadingSpaces() {
  checkEq(convert("  two spaces"), kHeader + "&#160;&#160;two spaces<br />" + kFooter, "leading spaces");
  checkEq(convert("    four spaces"), kHeader + "&#160;&#160;&#160;&#160;four spaces<br />" + kFooter,
          "four leading spaces");
  checkEq(convert("Line 1\n   three spaces"), kHeader + "Line 1<br />&#160;&#160;&#160;three spaces<br />" + kFooter,
          "leading spaces after newline");
}

void testMidLineSpaces() {
  checkEq(convert("One space"), kHeader + "One space<br />" + kFooter, "one space");
  checkEq(convert("Two  spaces"), kHeader + "Two&#160; spaces<br />" + kFooter, "two spaces");
  checkEq(convert("Three   spaces"), kHeader + "Three&#160;&#160; spaces<br />" + kFooter, "three spaces");
}

void testCacheVersionTags() {
  checkEq(convert("text", "test.MD"),
          "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!-- MD_CACHE_VERSION: 2 -->\n"
          "<!DOCTYPE html>\n<html>\n<head><title>test</title></head>\n<body>\ntext\n" +
              kFooter,
          "MD cache version tag");
  checkTrue(convert("text").find(TxtToHtml::cacheVersionTag("test.txt")) != std::string::npos, "TXT tag present");
  checkTrue(convert("text", "test.md").find(TxtToHtml::cacheVersionTag("test.md")) != std::string::npos,
            "MD tag present");
}

void testRepairsEncodingForExpat() {
  const std::string fffd = "\xEF\xBF\xBD";
  // One U+FFFD per bad byte, as upstream did (e.g. \xE2\x82 followed by a
  // space becomes two replacement characters).
  checkEq(convert("caf\xE9 \x80 \xE2\x82 x \xC0\xAF \xED\xA0\x80 \xEF\xBF\xBF \xE2\x82\xAC"),
          kHeader + "caf" + fffd + " " + fffd + " " + fffd + fffd + " x " + fffd + fffd + " " + fffd + fffd + fffd +
              " " + fffd + fffd + fffd + " \xE2\x82\xAC<br />" + kFooter,
          "invalid UTF-8 repaired");
  checkEq(convert("end \xE2\x82"), kHeader + "end " + fffd + fffd + "<br />" + kFooter,
          "truncated sequence at EOF");
  // Valid Japanese text is preserved verbatim.
  checkEq(convert("日本語のテキスト"), kHeader + "日本語のテキスト<br />" + kFooter, "Japanese preserved");
}

void testKeepsSequencesSplitAcrossReads() {
  std::string content(8191, 'a');
  content += "\xE2\x82\xAC";
  const std::string html = convert(content);
  checkTrue(html.find("a\xE2\x82\xAC<br />" + kFooter) != std::string::npos, "euro sign split across 8KB reads kept");
  checkTrue(html.find("\xEF\xBF\xBD") == std::string::npos, "no replacement char for split sequence");
}

// --- Markdown ---------------------------------------------------------------

void testHeadings() {
  checkEq(mdConvert("# 概要"), kMdHeader + "<h1>概要</h1>\n" + kFooter, "h1 Japanese");
  checkEq(mdConvert("## インストール\n### 詳細\n###### 深い見出し"),
          kMdHeader + "<h2>インストール</h2>\n<h3>詳細</h3>\n<h6>深い見出し</h6>\n" + kFooter, "h2/h3/h6");
  checkEq(mdConvert("#not a heading"), kMdHeader + "#not a heading\n" + kFooter, "# without space is text");
  checkEq(mdConvert("# タイトル <b> &"), kMdHeader + "<h1>タイトル &lt;b&gt; &amp;</h1>\n" + kFooter,
          "heading escapes HTML");
}

void testFencedCodeBlocks() {
  checkEq(mdConvert("```rust\nfn main() {\n    println!(\"<hello> & goodbye\");\n}\n```"),
          kMdHeader + "<pre><code>fn main() {\n    println!(\"&lt;hello&gt; &amp; goodbye\");\n}\n</code></pre>\n" +
                          kFooter,
          "rust fenced code block escaped, line breaks preserved");
  checkEq(mdConvert("```\nlet x = 1 < 2 && 3 > 0;\n```"),
          kMdHeader + "<pre><code>let x = 1 &lt; 2 &amp;&amp; 3 &gt; 0;\n</code></pre>\n" + kFooter,
          "plain fence escapes < > &");
  // Markdown inside a fence is not interpreted.
  checkEq(mdConvert("```markdown\n# not a heading\n- not a list\n```"),
          kMdHeader + "<pre><code># not a heading\n- not a list\n</code></pre>\n" + kFooter,
          "markdown not interpreted inside fence");
  // Japanese code comments / identifiers survive verbatim.
  checkEq(mdConvert("```rust\n// 日本語のコメント\nfn 関数() {}\n```"),
          kMdHeader + "<pre><code>// 日本語のコメント\nfn 関数() {}\n</code></pre>\n" + kFooter,
          "Japanese preserved in code fence");
  // An unterminated fence is flushed at EOF.
  checkEq(mdConvert("```rust\nlet x = 1;"), kMdHeader + "<pre><code>let x = 1;\n</code></pre>\n" + kFooter,
          "unterminated fence flushed");
}

void testInlineCodeAndEmphasis() {
  checkEq(mdConvert("`println!` を使う"), kMdHeader + "<code>println!</code> を使う\n" + kFooter, "inline code");
  checkEq(mdConvert("`<b>` はタグです"), kMdHeader + "<code>&lt;b&gt;</code> はタグです\n" + kFooter,
          "inline code escapes HTML");
  checkEq(mdConvert("これは **太字** と *斜体* です"), kMdHeader + "これは <strong>太字</strong> と <em>斜体</em> です\n" + kFooter,
          "bold and italic");
  checkEq(mdConvert("__太字__ と _斜体_"), kMdHeader + "<strong>太字</strong> と <em>斜体</em>\n" + kFooter,
          "underscore bold/italic");
  checkEq(mdConvert("snake_case はそのまま"), kMdHeader + "snake_case はそのまま\n" + kFooter,
          "snake_case is not italicised");
}

void testLists() {
  checkEq(mdConvert("- リスト項目1\n- リスト項目2"),
          kMdHeader + "<ul>\n<li>リスト項目1</li>\n<li>リスト項目2</li>\n</ul>\n" + kFooter, "unordered list");
  checkEq(mdConvert("* 星印リスト\n* 2番目"),
          kMdHeader + "<ul>\n<li>星印リスト</li>\n<li>2番目</li>\n</ul>\n" + kFooter, "star list");
  checkEq(mdConvert("1. まず **インストール**\n2. 次に実行\n3. 確認する"),
          kMdHeader + "<ol>\n<li>まず <strong>インストール</strong></li>\n<li>次に実行</li>\n<li>確認する</li>\n</ol>\n" +
                          kFooter,
          "ordered list with inline formatting");
  checkEq(mdConvert("- 項目\n\n段落"),
          kMdHeader + "<ul>\n<li>項目</li>\n</ul>\n段落\n" + kFooter, "list closes on blank line");
}

void testBlockquotes() {
  checkEq(mdConvert("> 引用文です"), kMdHeader + "<blockquote>引用文です</blockquote>\n" + kFooter, "blockquote");
  checkEq(mdConvert("> **重要な** 注意"), kMdHeader + "<blockquote><strong>重要な</strong> 注意</blockquote>\n" + kFooter,
          "blockquote with inline formatting");
}

void testLinksAndEscaping() {
  checkEq(mdConvert("[Rust公式サイト](https://www.rust-lang.org/) を参照"),
          kMdHeader + "Rust公式サイト を参照\n" + kFooter, "link keeps visible text only");
  checkEq(mdConvert("a < b & c > d"), kMdHeader + "a &lt; b &amp; c &gt; d\n" + kFooter, "paragraph escapes < > &");
  checkEq(mdConvert("日本語の段落です"), kMdHeader + "日本語の段落です\n" + kFooter, "Japanese paragraph preserved");
}

void testMixedRustBookPage() {
  const std::string input =
      "# 第1章 はじめに\n"
      "\n"
      "この本では **Rust** を学びます。`cargo` をインストールしてください。\n"
      "\n"
      "```rust\n"
      "fn main() {\n"
      "    println!(\"こんにちは、世界!\");\n"
      "}\n"
      "```\n"
      "\n"
      "- [公式サイト](https://www.rust-lang.org/) を見る\n"
      "- コードを書く\n";
  const std::string want = kMdHeader +
                           "<h1>第1章 はじめに</h1>\n"
                           "この本では <strong>Rust</strong> を学びます。<code>cargo</code> をインストールしてください。\n"
                           "<pre><code>fn main() {\n"
                           "    println!(\"こんにちは、世界!\");\n"
                           "}\n"
                           "</code></pre>\n"
                           "<ul>\n"
                           "<li>公式サイト を見る</li>\n"
                           "<li>コードを書く</li>\n"
                           "</ul>\n" +
                           kFooter;
  checkEq(mdConvert(input), want, "mixed Japanese Rust Book page");
}

}  // namespace

int main() {
  testLeadingSpaces();
  testMidLineSpaces();
  testCacheVersionTags();
  testRepairsEncodingForExpat();
  testKeepsSequencesSplitAcrossReads();
  testHeadings();
  testFencedCodeBlocks();
  testInlineCodeAndEmphasis();
  testLists();
  testBlockquotes();
  testLinksAndEscaping();
  testMixedRustBookPage();

  if (failures == 0) {
    std::printf("TxtToHtmlTest: all %d checks passed\n", checks);
    return 0;
  }
  std::printf("TxtToHtmlTest: %d of %d checks failed\n", failures, checks);
  return 1;
}
