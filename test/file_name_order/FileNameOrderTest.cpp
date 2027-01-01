// FileNameOrder ホストテスト。
//   bash test/run_file_name_order_test.sh

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "FileNameOrder.h"

int main() {
  int failures = 0;
  const auto check = [&](const bool ok, const std::string& what) {
    if (!ok) {
      failures++;
      std::printf("  FAIL: %s\n", what.c_str());
    }
  };

  // この順に並ぶこと。全部の組を両方向で比べるので、順序の矛盾も見つかる。
  const std::vector<std::string> sorted = {
      "appendix-02.md", "ch02-01.md",      "CH02-02.md", "ch2.md",     "ch10.md",     "vol 01.epub",
      "vol 1.epub",     "vol 2 extra.txt", "vol 2.txt",  "第1巻.epub", "第02巻.epub", "第10巻.epub",
  };
  for (size_t i = 0; i < sorted.size(); i++) {
    for (size_t k = 0; k < sorted.size(); k++) {
      check(FsHelpers::fileNameLess(sorted[i], sorted[k]) == (i < k), sorted[i] + " < " + sorted[k]);
    }
  }
  check(FsHelpers::fileNameLess("a", "ab") && !FsHelpers::fileNameLess("ab", "a"), "prefix");

  std::printf("%d failures\n", failures);
  return failures ? 1 : 0;
}
