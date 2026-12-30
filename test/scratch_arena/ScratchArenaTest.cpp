#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "Memory/ScratchArena.h"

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
}  // namespace

int main() {
  // Uninitialized arena.
  {
    ScratchArena arena;
    check(!arena.isInitialized(), "uninitialized isInitialized false");
    checkEq(arena.capacity(), 0, "uninitialized capacity 0");
    check(arena.alloc(16) == nullptr, "uninitialized alloc returns nullptr");
    checkEq(arena.used(), 0, "uninitialized alloc leaves offset 0");
    check(arena.data() == nullptr, "uninitialized data null");
  }

  // init / alignment / OOM / peak.
  {
    ScratchArena arena;
    check(arena.init(256), "init succeeds");
    check(arena.isInitialized(), "initialized");
    checkEq(arena.capacity(), 256, "capacity 256");
    checkEq(arena.used(), 0, "used 0 after init");
    checkEq(arena.remaining(), 256, "remaining 256 after init");

    uint8_t* p1 = static_cast<uint8_t*>(arena.alloc(1, 1));
    check(p1 != nullptr, "alloc(1, align 1)");
    uint8_t* p4 = static_cast<uint8_t*>(arena.alloc(1, 4));
    check(p4 != nullptr && reinterpret_cast<uintptr_t>(p4) % 4 == 0, "align 4");
    uint8_t* p8 = static_cast<uint8_t*>(arena.alloc(1, 8));
    check(p8 != nullptr && reinterpret_cast<uintptr_t>(p8) % 8 == 0, "align 8");
    uint8_t* p16 = static_cast<uint8_t*>(arena.alloc(1, 16));
    check(p16 != nullptr && reinterpret_cast<uintptr_t>(p16) % 16 == 0, "align 16");
    check(p1 != p4 && p4 != p8 && p8 != p16, "allocations are distinct");

    const size_t before = arena.used();
    const size_t peakBefore = arena.peak();
    check(arena.alloc(arena.remaining() + 1) == nullptr, "oversized alloc returns nullptr");
    checkEq(arena.used(), before, "OOM leaves offset unchanged");
    checkEq(arena.peak(), peakBefore, "OOM leaves peak unchanged");
    check(arena.alloc(0) == nullptr, "zero alloc returns nullptr");
    checkEq(arena.used(), before, "zero alloc leaves offset unchanged");

    // Exact-fit allocation then next alloc fails cleanly.
    check(arena.alloc(arena.remaining(), 1) != nullptr, "exact-fit alloc succeeds");
    checkEq(arena.remaining(), 0, "remaining 0 after exact fit");
    check(arena.alloc(1) == nullptr, "alloc on full arena returns nullptr");

    arena.reset();
    checkEq(arena.used(), 0, "reset zeroes used");
    check(arena.peak() >= before, "peak is retained across reset");
    checkEq(arena.remaining(), 256, "remaining restored after reset");
  }

  // Nested Scope rewind.
  {
    ScratchArena arena;
    check(arena.init(1024), "init for scope test");
    arena.alloc(64, 1);
    const size_t base = arena.mark();
    {
      ScratchArena::Scope outer(arena);
      arena.alloc(100, 1);
      checkEq(arena.used(), base + 100, "outer scope alloc bumps");
      {
        ScratchArena::Scope inner(arena);
        arena.alloc(50, 1);
        checkEq(arena.used(), base + 150, "inner scope alloc bumps");
      }
      checkEq(arena.used(), base + 100, "inner scope rewinds on destruction");
    }
    checkEq(arena.used(), base, "outer scope rewinds on destruction");
    check(arena.peak() >= base + 150, "peak records deepest use");
  }

  // allocArray + ArenaAllocator with std::vector.
  {
    ScratchArena arena;
    check(arena.init(4096), "init for allocArray test");
    int* arr = arena.allocArray<int>(10);
    check(arr != nullptr, "allocArray<int>(10)");
    if (arr) {
      for (int i = 0; i < 10; ++i) arr[i] = i * 3;
      check(arr[9] == 27, "allocArray contents writable");
    }
    check(arena.allocArray<int>(std::numeric_limits<size_t>::max() / 2) == nullptr,
          "allocArray overflow returns nullptr");
    check(arena.allocArray<char>(arena.remaining() + 1) == nullptr, "allocArray OOM returns nullptr");

    arena.reset();
    std::vector<size_t, ArenaAllocator<size_t>> v{ArenaAllocator<size_t>(&arena)};
    v.reserve(16);
    for (size_t i = 0; i < 16; ++i) v.push_back(i * 2);
    check(v.size() == 16 && v[15] == 30, "vector with ArenaAllocator contents");
    check(arena.used() > 0, "vector growth consumed arena");
    const size_t usedAfterVector = arena.used();
    std::vector<size_t, ArenaAllocator<size_t>> v2{ArenaAllocator<size_t>(&arena)};
    check(v2.get_allocator() == v.get_allocator(), "ArenaAllocator equality by arena pointer");
    check(v2.get_allocator() != ArenaAllocator<size_t>(nullptr), "ArenaAllocator inequality");
    (void)usedAfterVector;
  }

  // attach (non-owning) and release.
  {
    ScratchArena arena;
    static uint8_t backing[512];
    std::memset(backing, 0xAB, sizeof(backing));
    check(arena.attach(backing, sizeof(backing)), "attach succeeds");
    check(arena.isInitialized(), "attached isInitialized");
    check(arena.data() == backing, "attached data is the borrowed buffer");
    check(arena.alloc(32) != nullptr, "attached alloc");
    checkEq(arena.capacity(), 512, "attached capacity");
    arena.reset();
    checkEq(arena.used(), 0, "attached reset");
    arena.release();
    check(!arena.isInitialized() && arena.data() == nullptr, "release clears attached state");
    check(backing[0] == 0xAB, "release does not free attached buffer");
    // Re-init after release still works.
    check(arena.init(64), "init after release");
    arena.release();
    check(!arena.isInitialized(), "release after init");
  }

  // globalScratchArena singleton.
  {
    ScratchArena& a = globalScratchArena();
    ScratchArena& b = globalScratchArena();
    check(&a == &b, "globalScratchArena returns same instance");
    check(a.init(128), "global init");
    check(a.allocArray<char>(16) != nullptr, "global allocArray");
    {
      ScratchArena::Scope scope(a);
      a.alloc(32);
    }
    checkEq(a.used(), 16, "global Scope rewinds");
    a.release();
  }

  if (failures == 0) {
    std::printf("ScratchArenaTest: all checks passed\n");
    return 0;
  }
  std::printf("ScratchArenaTest: %d failures\n", failures);
  return 1;
}
