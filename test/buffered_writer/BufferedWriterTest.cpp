#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "BufferedWriter.h"

namespace {
int failures = 0;
void check(bool ok, const char* what) {
  if (!ok) {
    std::printf("  FAIL: %s\n", what);
    ++failures;
  }
}
void checkEq(size_t got, size_t want, const char* what) {
  if (got != want) {
    std::printf("  FAIL: %s (got %zu, want %zu)\n", what, got, want);
    ++failures;
  }
}

// Recording flush sink: appends bytes, counts calls, can fail on a call.
struct Sink {
  std::vector<uint8_t> data;
  size_t calls = 0;
  size_t failOnCall = 0;  // 1-based; 0 = never fail
  size_t shortWriteOnCall = 0;  // 1-based; 0 = never short-write

  BufferedFileWriter::FlushFn fn() {
    return [this](const uint8_t* d, size_t len) -> size_t {
      ++calls;
      if (failOnCall == calls) {
        return 0;
      }
      if (shortWriteOnCall == calls && len > 0) {
        data.insert(data.end(), d, d + len - 1);
        return len - 1;
      }
      data.insert(data.end(), d, d + len);
      return len;
    };
  }
};

void checkData(const Sink& sink, const uint8_t* want, size_t wantLen, const char* what) {
  if (sink.data.size() != wantLen || std::memcmp(sink.data.data(), want, wantLen) != 0) {
    std::printf("  FAIL: %s (got %zu bytes, want %zu)\n", what, sink.data.size(), wantLen);
    ++failures;
  }
}
}  // namespace

int main() {
  // Unbuffered fallback: no buffer attached.
  {
    BufferedFileWriter w;
    Sink sink;
    const uint8_t in[] = {1, 2, 3, 4};
    check(w.write(in, sizeof(in), sink.fn()), "unbuffered write ok");
    checkEq(sink.calls, 1, "unbuffered flushes immediately");
    checkData(sink, in, sizeof(in), "unbuffered bytes preserved");
    checkEq(w.used, 0, "unbuffered used stays 0");
    check(w.flush(sink.fn()), "unbuffered flush no-op ok");
    checkEq(sink.calls, 1, "unbuffered flush no-op makes no call");
  }

  // Unbuffered fallback: zero capacity.
  {
    uint8_t backing[8];
    BufferedFileWriter w;
    w.attach(backing, 0);
    Sink sink;
    const uint8_t in[] = {9, 8};
    check(w.write(in, sizeof(in), sink.fn()), "zero-capacity write ok");
    checkEq(sink.calls, 1, "zero-capacity flushes immediately");
    checkData(sink, in, sizeof(in), "zero-capacity bytes preserved");
  }

  // Exact-fit coalescing: one chunk exactly filling the buffer flushes once.
  {
    uint8_t backing[16];
    BufferedFileWriter w;
    w.attach(backing, sizeof(backing));
    Sink sink;
    const uint8_t in[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    check(w.write(in, sizeof(in), sink.fn()), "exact-fit write ok");
    checkEq(sink.calls, 1, "exact-fit flushes once");
    checkEq(w.used, 0, "exact-fit used reset after flush");
    checkData(sink, in, sizeof(in), "exact-fit bytes preserved");
  }

  // Multi-chunk coalescing: small chunks accumulate, flush when full.
  {
    uint8_t backing[16];
    BufferedFileWriter w;
    w.attach(backing, sizeof(backing));
    Sink sink;
    const uint8_t a[] = {1, 2, 3};
    const uint8_t b[] = {4, 5, 6, 7};
    check(w.write(a, sizeof(a), sink.fn()), "chunk 1 ok");
    checkEq(w.used, 3, "chunk 1 buffered");
    checkEq(sink.calls, 0, "chunk 1 not flushed");
    check(w.write(b, sizeof(b), sink.fn()), "chunk 2 ok");
    checkEq(w.used, 7, "chunks coalesced");
    checkEq(sink.calls, 0, "coalesced chunks not flushed yet");
    const uint8_t c[] = {8, 9, 10, 11, 12, 13, 14, 15, 16, 17};
    check(w.write(c, sizeof(c), sink.fn()), "chunk 3 ok");
    checkEq(sink.calls, 1, "flush when buffer fills");
    // 7 buffered + first 9 of chunk 3 fill the 16-byte buffer and flush;
    // the 10th byte of chunk 3 is buffered for the next flush.
    checkEq(w.used, 1, "chunk 3 remainder buffered after fill flush");
    std::vector<uint8_t> want(a, a + sizeof(a));
    want.insert(want.end(), b, b + sizeof(b));
    want.insert(want.end(), c, c + 9);  // 7 buffered + 9 = 16 = capacity
    checkData(sink, want.data(), want.size(), "fill flush bytes in order");
    const uint8_t d[] = {17};
    check(w.write(d, sizeof(d), sink.fn()), "remainder chunk buffered");
    checkEq(w.used, 2, "remainder buffered after fill flush");
  }

  // Oversized chunk: existing buffer flushed first, remainder chunked.
  {
    uint8_t backing[8];
    BufferedFileWriter w;
    w.attach(backing, sizeof(backing));
    Sink sink;
    const uint8_t first[] = {1, 2};
    check(w.write(first, sizeof(first), sink.fn()), "pre-oversized ok");
    uint8_t big[20];
    for (size_t i = 0; i < sizeof(big); ++i) big[i] = static_cast<uint8_t>(100 + i);
    check(w.write(big, sizeof(big), sink.fn()), "oversized write ok");
    // 2 buffered + 8 (full) flushed as first call? Actually first 2 + 6 of
    // big fill the buffer, then remaining 14 go in 8+6 chunks: 2 flushes
    // so far, last 6 remain buffered.
    checkEq(sink.calls, 2, "oversized chunk flushes in capacity-sized chunks");
    checkEq(w.used, 6, "oversized remainder buffered");
    check(w.flush(sink.fn()), "final flush ok");
    checkEq(sink.calls, 3, "final flush call count");
    checkEq(w.used, 0, "used reset after final flush");
    std::vector<uint8_t> want(first, first + sizeof(first));
    want.insert(want.end(), big, big + sizeof(big));
    checkData(sink, want.data(), want.size(), "oversized bytes preserved in order");
  }

  // Final flush writes remaining bytes only once.
  {
    uint8_t backing[32];
    BufferedFileWriter w;
    w.attach(backing, sizeof(backing));
    Sink sink;
    const uint8_t in[] = {'h', 'e', 'l', 'l', 'o'};
    check(w.write(in, sizeof(in), sink.fn()), "final-flush write ok");
    checkEq(sink.calls, 0, "no flush before final");
    check(w.flush(sink.fn()), "final flush ok");
    checkEq(sink.calls, 1, "final flush one call");
    checkData(sink, in, sizeof(in), "final flush bytes preserved");
    check(w.flush(sink.fn()), "second flush ok");
    checkEq(sink.calls, 1, "second flush is no-op");
  }

  // Short-write error propagation (buffered path).
  {
    uint8_t backing[16];
    BufferedFileWriter w;
    w.attach(backing, sizeof(backing));
    Sink sink;
    sink.shortWriteOnCall = 1;
    const uint8_t in[] = {1, 2, 3, 4, 5};
    check(w.write(in, sizeof(in), sink.fn()), "short-write candidate buffered");
    checkEq(w.used, 5, "bytes buffered before short-write flush");
    check(!w.flush(sink.fn()), "short write on flush reports failure");
    checkEq(w.used, 0, "used reset after short-write flush failure");
    checkEq(sink.data.size(), 4, "short write recorded len-1 bytes");
  }

  // Short-write error propagation (unbuffered path).
  {
    BufferedFileWriter w;
    Sink sink;
    sink.shortWriteOnCall = 1;
    const uint8_t in[] = {5, 6};
    check(!w.write(in, sizeof(in), sink.fn()), "unbuffered short write reports failure");
  }

  // Flush sink failure propagation on final flush.
  {
    uint8_t backing[16];
    BufferedFileWriter w;
    w.attach(backing, sizeof(backing));
    Sink sink;
    sink.failOnCall = 1;
    const uint8_t in[] = {42};
    check(w.write(in, sizeof(in), sink.fn()), "write before failing flush ok");
    check(!w.flush(sink.fn()), "final flush failure propagates");
    checkEq(w.used, 0, "used reset after failing flush");
  }

  // Reset on abort drops buffered bytes without flushing.
  {
    uint8_t backing[16];
    BufferedFileWriter w;
    w.attach(backing, sizeof(backing));
    Sink sink;
    const uint8_t in[] = {1, 2, 3};
    check(w.write(in, sizeof(in), sink.fn()), "pre-abort write ok");
    checkEq(w.used, 3, "bytes buffered before abort");
    w.reset();
    checkEq(w.used, 0, "reset clears used");
    check(w.buf == nullptr && w.capacity == 0, "reset clears buffer/capacity");
    checkEq(sink.calls, 0, "reset does not flush");
    // After reset, writes fall back to unbuffered.
    check(w.write(in, sizeof(in), sink.fn()), "post-reset write unbuffered");
    checkEq(sink.calls, 1, "post-reset write flushes directly");
    checkData(sink, in, sizeof(in), "post-reset bytes preserved");
  }

  if (failures == 0) {
    std::printf("BufferedWriterTest: all checks passed\n");
    return 0;
  }
  std::printf("BufferedWriterTest: %d failures\n", failures);
  return 1;
}
