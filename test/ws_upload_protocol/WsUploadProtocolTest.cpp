#include <cstdio>
#include <string>

#include "../../src/network/WsUploadProtocol.h"

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
  if (!ok) { std::printf("  FAIL: %s\n", what.c_str()); ++failures; }
}
void checkEq(size_t got, size_t want, const std::string& what) {
  if (got != want) { std::printf("  FAIL: %s (got %zu, want %zu)\n", what.c_str(), got, want); ++failures; }
}
void checkStr(const std::string& got, const std::string& want, const std::string& what) {
  if (got != want) { std::printf("  FAIL: %s (got '%s', want '%s')\n", what.c_str(), got.c_str(), want.c_str()); ++failures; }
}
using WsUploadProtocol::parseStart;
}  // namespace

int main() {
  { auto r = parseStart("START:book.epub:12345:/books"); check(r.valid, "valid START"); checkStr(r.filename, "book.epub", "filename"); checkEq(r.size, 12345, "size"); checkStr(r.path, "/books", "path"); }
  { auto r = parseStart("START:a.bin:+42:/"); check(r.valid && r.size == 42, "'+' size"); checkStr(r.path, "/", "root path"); }
  { auto r = parseStart("START:empty.txt:0:/docs"); check(r.valid && r.size == 0, "zero-byte"); checkStr(r.path, "/docs", "zero-byte path"); }
  for (const char* bad : {"START:f.bin:-1:/", "START:f.bin:12x:/", "START:f.bin::/", "START:f.bin:+:/", "START:f.bin: :/", "START:f.bin:99999999999999999999999999999:/"}) {
    check(!parseStart(bad).valid, std::string("invalid size: ") + bad);
  }
  for (const char* bad : {"START:f.bin:10", "START:f.bin", "START:", "f.bin:10:/", "START::10:/", "START:f.bin:10:/extra:colon"}) {
    // last one is actually valid (path may contain colons) - handled below
    if (std::string(bad) == "START:f.bin:10:/extra:colon") continue;
    check(!parseStart(bad).valid, std::string("missing colons / empty: ") + bad);
  }
  { auto r = parseStart("START:f.bin:10:/extra:colon"); check(r.valid, "path with colon valid"); checkStr(r.path, "/extra:colon", "path with colon preserved"); }
  { auto r = parseStart("START:f.bin:10:docs/sub"); checkStr(r.path, "/docs/sub", "relative path made absolute"); }
  { auto r = parseStart("START:f.bin:10:/docs/sub/"); checkStr(r.path, "/docs/sub", "trailing slash stripped"); }
  { auto r = parseStart("START:f.bin:10:"); check(r.valid, "empty path valid"); checkStr(r.path, "/", "empty path -> /"); }
  { auto r = parseStart("START:f.bin:10:/a/../b/./c//"); checkStr(r.path, "/b/c", "dot/dotdot/empty segments normalised"); }
  { auto r = parseStart("START:f.bin:10:/../.."); checkStr(r.path, "/", "leading .. clamped to root"); }
  { auto r = parseStart("START:f.bin:+0:/x"); check(r.valid && r.size == 0, "'+0' zero-byte"); }
  if (failures) { std::printf("%d failure(s)\n", failures); return 1; }
  std::printf("WsUploadProtocolTest: all passed\n");
  return 0;
}
