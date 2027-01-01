// TxtPageLayout ホストテスト。
//   bash test/run_txt_page_layout_test.sh
//
// Window を使い回したページ分割が、毎ページ読み直した場合と一致することを検証する。

#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "FakeEnv.h"
#include "TxtPageLayout.h"

namespace {

using Lines = std::vector<TxtPageLayout::Line>;

int failures = 0;
int checks = 0;

void check(const bool ok, const std::string& what) {
  checks++;
  if (!ok && failures++ < 20) std::printf("  FAIL: %s\n", what.c_str());
}

struct Result {
  std::vector<size_t> ends;
  std::vector<std::vector<std::string>> pages;
  int loads = 0;
  int missing = 0;
};

Result paginate(const std::string& file, const TxtPageLayout::Params& params, const size_t chunk, const bool reuse) {
  Result result;
  FakeEnv env(file, chunk);
  TxtPageLayout::Window window;
  size_t offset = 0;
  while (offset < file.size()) {
    if (!reuse) window = {};
    Lines lines;
    size_t next = offset;
    if (!TxtPageLayout::layoutPage(window, offset, params, env, &lines, next) || next <= offset) break;
    // 位置だけを求めても同じ結果になること
    size_t indexed = offset;
    TxtPageLayout::layoutPage(window, offset, params, env, nullptr, indexed);
    check(indexed == next, "index only");
    offset = next;
    result.ends.push_back(next);
    result.pages.emplace_back();
    for (const auto& line : lines) result.pages.back().push_back(line.runs.empty() ? "" : line.runs[0].text);
  }
  result.loads = env.loads;
  result.missing = env.missing;
  return result;
}

std::string randomDoc(std::mt19937& rng) {
  static const char* const kWords[] = {
      "日本語", "所有権", "。", "、", "text", "word ", " ", "#", "é", "😀", "longunbrokenidentifier"};
  std::string doc;
  const int lines = std::uniform_int_distribution<>(1, 120)(rng);
  for (int i = 0; i < lines; i++) {
    const int words = rng() % 12 == 0 ? static_cast<int>(rng() % 400) : static_cast<int>(rng() % 25);
    for (int k = 0; k < words; k++) doc += kWords[rng() % std::size(kWords)];
    doc += rng() % 5 == 0 ? "\r\n" : "\n";
  }
  if (rng() % 2) doc.pop_back();
  return doc;
}

void testReuseMatchesReload() {
  std::mt19937 rng(12345);
  int reused = 0;
  int reloaded = 0;
  for (int i = 0; i < 300; i++) {
    const std::string doc = randomDoc(rng);
    const TxtPageLayout::Params params{doc.size(), static_cast<int>(1 + rng() % 26),
                                       static_cast<int>(20 + rng() % 450)};
    const size_t chunk = i % 2 ? 8192 : 64 + rng() % 2000;
    const Result want = paginate(doc, params, chunk, false);
    const Result got = paginate(doc, params, chunk, true);
    const std::string name = "doc " + std::to_string(i);
    check(got.ends == want.ends, name + ": page offsets");
    check(got.pages == want.pages, name + ": page contents");
    check(got.missing == 0 && want.missing == 0, name + ": measured unprepared glyphs");
    reused += got.loads;
    reloaded += want.loads;
  }
  check(reused * 2 < reloaded, "window reuse should cut loads");
  std::printf("  loads: %d -> %d\n", reloaded, reused);
}

void testBinarySearch() {
  std::mt19937 rng(7);
  for (int i = 0; i < 2000; i++) {
    std::string line = randomDoc(rng);
    line = line.substr(0, line.find('\n'));
    FakeEnv env(line, 1);
    env.prepare(line, 1);
    const int width = static_cast<int>(rng() % 500);
    const size_t want = env.fit(line, 0, width);
    const std::string before = line;
    const size_t got =
        TxtPageLayout::fitByBinarySearch(line, width, [&](const char* text) { return env.measure(text, 0); });
    check(got == want, "binary search " + std::to_string(i));
    check(line == before, "binary search restores the line");
  }
}

}  // namespace

int main() {
  testReuseMatchesReload();
  testBinarySearch();
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
