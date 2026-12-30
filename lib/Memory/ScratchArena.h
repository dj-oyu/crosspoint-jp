#pragma once

// ScratchArena: single-block bump allocator for mutually exclusive hot paths
// (framebuffer stash, TXT page loading, web settings JSON). Pure C++20,
// no Arduino / ESP-IDF dependencies so it is host-testable.
//
// The arena is allocated once at boot (see globalScratchArena().init() in
// src/main.cpp) and reused via mark()/rewind() / Scope. Allocations are
// never individually freed; the whole arena is rewound when the phase ends.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

class ScratchArena {
 public:
  ScratchArena() = default;
  ~ScratchArena() { release(); }
  ScratchArena(const ScratchArena&) = delete;
  ScratchArena& operator=(const ScratchArena&) = delete;
  ScratchArena(ScratchArena&&) = delete;
  ScratchArena& operator=(ScratchArena&&) = delete;

  // Allocate a fresh owning block of `capacity` bytes via malloc.
  // Releases any previously owned block first. Returns false if malloc fails.
  bool init(size_t capacity) {
    if (owning_) {
      std::free(buffer_);
    }
    owning_ = true;
    buffer_ = static_cast<uint8_t*>(std::malloc(capacity == 0 ? 1 : capacity));
    capacity_ = buffer_ ? capacity : 0;
    offset_ = 0;
    peak_ = 0;
    return buffer_ != nullptr;
  }

  // Borrow an existing buffer (non-owning; Tier 4 framebuffer-lending).
  // Releases any previously owned block. Returns false if buf is null.
  bool attach(uint8_t* buf, size_t capacity) {
    if (owning_ && buffer_ != buf) {
      std::free(buffer_);
    }
    owning_ = false;
    buffer_ = buf;
    capacity_ = (buf != nullptr) ? capacity : 0;
    offset_ = 0;
    peak_ = 0;
    return buf != nullptr;
  }

  // Free the owned block (no-op for attached buffers) and reset state.
  void release() {
    if (owning_) {
      std::free(buffer_);
    }
    owning_ = false;
    buffer_ = nullptr;
    capacity_ = 0;
    offset_ = 0;
    peak_ = 0;
  }

  // Bump-allocate `bytes` with power-of-two `align`. Returns nullptr on
  // overflow / uninitialized / zero bytes without modifying offset_.
  void* alloc(size_t bytes, size_t align = alignof(std::max_align_t)) {
    if (!buffer_ || bytes == 0) {
      return nullptr;
    }
    if (align == 0 || (align & (align - 1)) != 0) {
      return nullptr;
    }
    const uintptr_t baseAddr = reinterpret_cast<uintptr_t>(buffer_);
    const uintptr_t curAddr = baseAddr + offset_;
    const uintptr_t alignMask = static_cast<uintptr_t>(align - 1);
    // Guard against address alignment rounding overflow.
    if (curAddr > std::numeric_limits<uintptr_t>::max() - alignMask) {
      return nullptr;
    }
    const uintptr_t alignedAddr = (curAddr + alignMask) & ~alignMask;
    const size_t alignedOffset = static_cast<size_t>(alignedAddr - baseAddr);
    if (alignedOffset > capacity_ || bytes > capacity_ - alignedOffset) {
      return nullptr;
    }
    void* ptr = buffer_ + alignedOffset;
    offset_ = alignedOffset + bytes;
    if (offset_ > peak_) {
      peak_ = offset_;
    }
    return ptr;
  }

  template <typename T>
  T* allocArray(size_t count) {
    if (count > std::numeric_limits<size_t>::max() / sizeof(T)) {
      return nullptr;
    }
    return static_cast<T*>(alloc(count * sizeof(T), alignof(T)));
  }

  size_t mark() const { return offset_; }

  void rewind(size_t mark) {
    if (mark <= offset_) {
      offset_ = mark;
    }
  }

  bool contains(const void* ptr) const noexcept {
    if (!buffer_ || !ptr) {
      return false;
    }
    const uintptr_t p = reinterpret_cast<uintptr_t>(ptr);
    const uintptr_t start = reinterpret_cast<uintptr_t>(buffer_);
    return p >= start && p < start + capacity_;
  }

  void reset() { offset_ = 0; }

  size_t capacity() const { return capacity_; }
  size_t used() const { return offset_; }
  size_t peak() const { return peak_; }
  size_t remaining() const { return capacity_ - offset_; }
  bool isInitialized() const { return buffer_ != nullptr && capacity_ > 0; }
  uint8_t* data() const { return buffer_; }

  // RAII: captures mark() on construction, rewinds to it on destruction.
  class Scope {
   public:
    explicit Scope(ScratchArena& arena) : arena_(&arena), mark_(arena.mark()) {}
    ~Scope() {
      if (arena_) {
        arena_->rewind(mark_);
      }
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    Scope(Scope&& other) noexcept : arena_(other.arena_), mark_(other.mark_) { other.arena_ = nullptr; }
    Scope& operator=(Scope&& other) noexcept {
      if (this != &other) {
        if (arena_) {
          arena_->rewind(mark_);
        }
        arena_ = other.arena_;
        mark_ = other.mark_;
        other.arena_ = nullptr;
      }
      return *this;
    }

   private:
    ScratchArena* arena_ = nullptr;
    size_t mark_ = 0;
  };

 private:
  uint8_t* buffer_ = nullptr;
  size_t capacity_ = 0;
  size_t offset_ = 0;
  size_t peak_ = 0;
  bool owning_ = false;
};

inline ScratchArena& globalScratchArena() {
  static ScratchArena arena;
  return arena;
}

template <typename T>
class ArenaAllocator {
 public:
  using value_type = T;
  template <typename U>
  struct rebind {
    using other = ArenaAllocator<U>;
  };

  explicit ArenaAllocator(ScratchArena* arena = nullptr) : arena_(arena) {}
  template <typename U>
  ArenaAllocator(const ArenaAllocator<U>& other) : arena_(other.arena()) {}

  T* allocate(size_t n) {
    if (arena_) {
      if (T* p = static_cast<T*>(arena_->alloc(n * sizeof(T), alignof(T)))) {
        return p;
      }
    }
    // Uninitialized / full arena: fall back to malloc so std::vector etc.
    // never receive a null pointer from allocate().
    return static_cast<T*>(std::malloc(n * sizeof(T)));
  }
  void deallocate(T* p, size_t) noexcept {
    if (p && (!arena_ || !arena_->contains(p))) {
      std::free(p);
    }
  }

  template <typename U>
  bool operator==(const ArenaAllocator<U>& other) const noexcept {
    return arena_ == other.arena();
  }
  template <typename U>
  bool operator!=(const ArenaAllocator<U>& other) const noexcept {
    return arena_ != other.arena();
  }

  size_t max_size() const noexcept {
    return arena_ ? std::numeric_limits<size_t>::max() / sizeof(T) : 0;
  }

  template <typename U>
  friend class ArenaAllocator;
  ScratchArena* arena() const noexcept { return arena_; }

 private:
  ScratchArena* arena_ = nullptr;
};
