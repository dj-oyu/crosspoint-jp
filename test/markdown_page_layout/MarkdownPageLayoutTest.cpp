// MarkdownPageLayout ホストテスト。
//   bash test/run_markdown_page_layout_test.sh

#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "FakeEnv.h"
#include "MarkdownPageLayout.h"

namespace {

using Markdown::PagePos;
using Lines = std::vector<TxtPageLayout::Line>;

int failures = 0;
int checks = 0;

void check(const bool ok, const std::string& what) {
  checks++;
  if (!ok && failures++ < 20) std::printf("  FAIL: %s\n", what.c_str());
}

void checkEq(const std::string& got, const std::string& want, const std::string& what) {
  check(got == want, what + ":\n    got  [" + got + "]\n    want [" + want + "]");
}

// 太字 <b>、斜体 <i>、取り消し線 <s>。
std::string inlineOf(const std::string& source) {
  Markdown::StyledText text;
  Markdown::parseInline(source, 0, text);
  std::string out;
  size_t begin = 0;
  for (const auto& span : text.spans) {
    std::string tag;
    if (span.style & Markdown::BOLD) tag += 'b';
    if (span.style & Markdown::ITALIC) tag += 'i';
    if (span.style & Markdown::STRIKE) tag += 's';
    const std::string piece = text.text.substr(begin, span.end - begin);
    out += tag.empty() ? piece : "<" + tag + ">" + piece + "</>";
    begin = span.end;
  }
  return out;
}

std::string lineOf(const TxtPageLayout::Line& line) {
  std::string out;
  if (line.rule) out += "----";
  if (line.top) out += "^";
  for (const auto& run : line.runs) out += std::to_string(run.x) + (run.style & 1 ? "*" : ":") + run.text + " ";
  if (line.bottom) out += "_";
  for (const int x : line.verticals) out += "|" + std::to_string(x);
  return out;
}

// 記号なしで文字だけを並べる。
std::string plainOf(const std::string& doc, const int width = 2000) {
  FakeEnv env(doc, 8192);
  TxtPageLayout::Window window;
  Markdown::TableLayout table;
  Lines lines;
  PagePos next;
  Markdown::layoutPage(window, table, PagePos{}, {doc.size(), 100000, width}, env, &lines, next);
  check(env.missing == 0, "unprepared glyphs in: " + doc);
  std::string out;
  for (const auto& line : lines) {
    if (line.rule) out += "----";
    for (size_t i = 0; i < line.runs.size(); i++) {
      if (i > 0 && line.runs[i].x > line.runs[i - 1].x + line.runs[i - 1].width) out += " ";
      out += (line.runs[i].style & 1 ? "*" : "") + line.runs[i].text;
    }
    out += "/";
  }
  return out;
}

void testInline() {
  checkEq(inlineOf("**太字**と__太字__"), "<b>太字</>と<b>太字</>", "bold");
  checkEq(inlineOf("これは **太字** です"), "これは <b>太字</> です", "bold with spaces");
  checkEq(inlineOf("*斜体* と _斜体_"), "<i>斜体</> と <i>斜体</>", "italic");
  checkEq(inlineOf("***両方***"), "<bi>両方</>", "bold italic");
  checkEq(inlineOf("*外 **内** 外*"), "<i>外 </><bi>内</><i> 外</>", "nested");
  checkEq(inlineOf("~~取消~~ ~そのまま~"), "<s>取消</> ~そのまま~", "strike");
  checkEq(inlineOf("2 * 3 * 4 と snake_case_name"), "2 * 3 * 4 と snake_case_name", "not emphasis");
  checkEq(inlineOf("閉じない **記号"), "閉じない **記号", "unclosed");
  checkEq(inlineOf("`a * b * c` と ``x`y``"), "a * b * c と x`y", "code");
  checkEq(inlineOf("`Vec<T>` と `&lt;`"), "Vec<T> と &lt;", "code keeps html");
  checkEq(inlineOf("[名前](http://e.x/a_(b)) [名前][ref] [名前][]"), "名前 名前 名前", "links");
  checkEq(inlineOf("[`Option<T>`][opt] と配列[i]"), "Option<T> と配列[i]", "reference link");
  checkEq(inlineOf("![代替](a.png)"), "[代替]", "image");
  checkEq(inlineOf("<http://e.x> <b>x</b> a<br>b"), "http://e.x x a b", "html");
  checkEq(inlineOf("a < b && c > d"), "a < b && c > d", "not html");
  checkEq(inlineOf("&lt;T&gt; &amp; &#39; &#x3042; &none;"), "<T> & ' あ &none;", "entities");
  checkEq(inlineOf("\\*字\\* \\\\ \\a"), "*字* \\ \\a", "escapes");
  checkEq(inlineOf("本文[^1]"), "本文[1]", "footnote");
}

void testBlocks() {
  checkEq(plainOf("# 大\n### 小 ###\n#だめ\n"), "*大/*小/#だめ/", "headings");
  checkEq(plainOf("見出し\n====\n次\n---\n"), "*見出し/*次/", "setext");
  checkEq(plainOf("a\n\n---\n* * *\n"), "a//----/----/", "rules");
  checkEq(plainOf("- 一\n  - 二\n1. 三\n10) 四\n-だめ\n"), "• 一/• 二/1. 三/10) 四/-だめ/", "lists");
  checkEq(plainOf("> 引用\n> > 二重\n>\n> - 項目\n"), "引用/二重//• 項目/", "quotes");
  checkEq(plainOf("```rust\n# **a**\n\n  b\n```\n**c**\n"), "# **a**//  b/*c/", "fence");
  checkEq(plainOf("~~~\n```\n~~~\nx\n"), "```/x/", "tilde fence");
  checkEq(plainOf("a\n<!-- x\n見えない\n-->\nb\n<!-- y -->\n"), "a/b/", "comments");
  checkEq(plainOf("[r]: http://e.x\n[^1]: 注\n<span class=\"f\">f.rs</span>\n<a id=\"x\"></a>\n"), "[1] 注/f.rs/",
          "definitions and tags");
  // 折り返した行は記号の右にそろう
  const std::string item = "- " + std::string("ああああああああああ");
  FakeEnv env(item, 8192);
  TxtPageLayout::Window window;
  Markdown::TableLayout table;
  Lines lines;
  PagePos next;
  Markdown::layoutPage(window, table, PagePos{}, {item.size(), 10, 160}, env, &lines, next);
  check(lines.size() == 2 && lines[1].runs[0].x == lines[0].runs[1].x && lines[1].runs[0].x > 0, "hanging indent");
}

void testTables() {
  const std::string doc = "| 名 | 値 |\n|---|--:|\n| a | `x\\|y` |\n| **b** |\n本文\n";
  checkEq(plainOf(doc), "*名 *値/a x|y/*b/本文/", "grid text");
  FakeEnv env(doc, 8192);
  TxtPageLayout::Window window;
  Markdown::TableLayout table;
  Lines lines;
  PagePos next;
  Markdown::layoutPage(window, table, PagePos{}, {doc.size(), 100, 400}, env, &lines, next);
  check(table.grid && lines.size() == 4 && lines[0].verticals.size() == 3 && lines[0].top && lines[0].bottom, "grid");
  check(lines[0].runs[1].x + lines[0].runs[1].width == lines[1].runs[1].x + lines[1].runs[1].width, "right aligned");
  check(lines[3].verticals.empty(), "text after the table");

  const std::string wide =
      "| Operator | Example | Explanation | Overloadable? |\n|---|---|---|---|\n"
      "| `!` | `ident!(...)` | Macro expansion | |\n| `!=` | `var != expr` | Nonequality | `PartialEq` |\n";
  checkEq(plainOf(wide, 300),
          "*Operator: !/*Example: ident!(...)/*Explanation: Macro/expansion/*Operator: !=/*Example: var != expr/"
          "*Explanation:/Nonequality/*Overloadable?:/PartialEq/",
          "list form");
  checkEq(plainOf("a | b\nただの文\n"), "a | b/ただの文/", "not a table");
}

std::string randomDoc(std::mt19937& rng) {
  static const char* const kWords[] = {"日本語",
                                       "所有権",
                                       "。",
                                       "text",
                                       "word ",
                                       " ",
                                       "#",
                                       "**太字**",
                                       "*斜*",
                                       "`code`",
                                       "[link](http://x.y/z)",
                                       "**",
                                       "é",
                                       "😀",
                                       "longunbrokenidentifier",
                                       "&lt;",
                                       "<b>",
                                       "|",
                                       "\\|",
                                       "~~消~~",
                                       "_"};
  static const char* const kStarts[] = {"",      "",   "",        "# ",    "- ",           "  * ",
                                        "12. ",  "> ", "```\n",   "~~~\n", "<!-- c -->\n", "<!-- open\n",
                                        "-->\n", "\n", "\t#[x] ", "---\n", "===\n",        "[r]: "};
  std::string doc;
  const auto words = [&](const int count) {
    for (int k = 0; k < count; k++) doc += kWords[rng() % std::size(kWords)];
  };
  const int blocks = std::uniform_int_distribution<>(1, 60)(rng);
  for (int i = 0; i < blocks; i++) {
    if (rng() % 8 == 0) {
      const int columns = 1 + static_cast<int>(rng() % 5);
      const int rows = rng() % 10 == 0 ? 150 : static_cast<int>(rng() % 12);
      for (int r = -2; r < rows; r++) {
        doc += "|";
        for (int c = 0; c < columns; c++) {
          if (r == -1) {
            doc += rng() % 2 ? "---|" : ":-:|";
          } else {
            static const char* const kCells[] = {
                "", "値", "`a\\|b`", "**太**い", "long words in a cell", "日本語の長いセル"};
            doc += std::string(" ") + kCells[rng() % std::size(kCells)] + " |";
          }
        }
        doc += "\n";
      }
    } else {
      doc += kStarts[rng() % std::size(kStarts)];
      words(rng() % 12 == 0 ? static_cast<int>(rng() % 400) : static_cast<int>(rng() % 25));
      doc += rng() % 5 == 0 ? "\r\n" : "\n";
    }
  }
  if (rng() % 2) doc.pop_back();
  return doc;
}

// ページに分けてつなげた結果が、分けずに組んだ結果と一致する（抜けも重複も無い）こと。
// 目次を作るとき（使い回し・位置だけ）と描くとき（そのページだけ）の位置が一致すること。
void testPagesJoinSeamlessly() {
  std::mt19937 rng(2024);
  int pages = 0;
  for (int i = 0; i < 300; i++) {
    const std::string doc = randomDoc(rng);
    const std::string name = "doc " + std::to_string(i);
    const size_t chunk = i % 2 ? 8192 : 300 + rng() % 2000;
    const int width = static_cast<int>(60 + rng() % 450);
    const TxtPageLayout::Params whole{doc.size(), 1 << 30, width};
    const TxtPageLayout::Params paged{doc.size(), static_cast<int>(1 + rng() % 26), width};

    FakeEnv env(doc, chunk);
    std::vector<std::string> want;
    {
      TxtPageLayout::Window window;
      Markdown::TableLayout table;
      Lines lines;
      PagePos next;
      Markdown::layoutPage(window, table, PagePos{}, whole, env, &lines, next);
      check(next.offset == doc.size(), name + ": reaches the end");
      for (const auto& line : lines) {
        want.push_back(lineOf(line));
        for (const auto& run : line.runs) {
          check(run.x + run.width <= width || run.text.size() <= 4, name + ": line too wide: " + lineOf(line));
        }
      }
    }

    std::vector<std::string> got;
    TxtPageLayout::Window indexWindow;
    Markdown::TableLayout indexTable;
    FakeEnv indexEnv(doc, chunk);
    PagePos pos;
    while (pos.offset < doc.size() && got.size() <= want.size()) {
      PagePos indexed;
      Markdown::layoutPage(indexWindow, indexTable, pos, paged, indexEnv, nullptr, indexed);

      TxtPageLayout::Window window;
      Markdown::TableLayout table;
      Lines lines;
      PagePos next;
      Markdown::layoutPage(window, table, pos, paged, env, &lines, next);
      check(indexed == next, name + ": index and render agree");
      check(next.offset >= doc.size() || static_cast<int>(lines.size()) == paged.linesPerPage, name + ": full page");
      for (const auto& line : lines) got.push_back(lineOf(line));
      if (next == pos) {
        check(false, name + ": no progress");
        break;
      }
      pos = next;
      pages++;
    }
    check(got == want, name + ": joined pages");
    check(env.missing == 0 && indexEnv.missing == 0, name + ": measured unprepared glyphs");
  }
  std::printf("  %d pages\n", pages);
}

}  // namespace

int main() {
  testInline();
  testBlocks();
  testTables();
  testPagesJoinSeamlessly();
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
