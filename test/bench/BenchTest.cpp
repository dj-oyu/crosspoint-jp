#include <Bench.h>

#include <cassert>
#include <string>
#include <vector>

static int failures = 0;

#define CHECK(cond)                                                                                                    \
  do {                                                                                                                 \
    if (!(cond)) {                                                                                                     \
      ++failures;                                                                                                      \
      std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);                                                      \
    }                                                                                                                  \
  } while (0)

int main() {
  CHECK(bench::freeHeapBytes() == 0);  // host build: no heap to report

  const auto t0 = bench::nowUs();
  const auto t1 = bench::nowUs();
  CHECK(t1 >= t0);

  const std::string formatted = bench::formatElapsed("convert", 1234, 100, 90);
  CHECK(formatted == "[BENCH] convert: 1234 us, freeHeap=100->90");
  CHECK(bench::formatElapsed(nullptr, 0, 0, 0).rfind("[BENCH] ?: 0 us", 0) == 0);

  std::vector<std::string> captured;
  bench::setSink([&](const char* line) { captured.emplace_back(line); });

  bench::logElapsed("one-shot", 42, 10, 9);
  CHECK(captured.size() == 1);
  CHECK(captured[0] == "[BENCH] one-shot: 42 us, freeHeap=10->9");

  {
    bench::Timer timer("scoped");
    CHECK(timer.elapsedUs() >= 0);
    CHECK(timer.elapsedMs() <= timer.elapsedUs() / 1000);
  }
  CHECK(captured.size() == 2);
  CHECK(captured[1].rfind("[BENCH] scoped: ", 0) == 0);
  CHECK(captured[1].find(" us, freeHeap=") != std::string::npos);

  bench::setSink(nullptr);
  if (failures != 0) {
    std::printf("BenchTest: %d failures\n", failures);
    return 1;
  }
  std::printf("BenchTest: all checks passed\n");
  return 0;
}
