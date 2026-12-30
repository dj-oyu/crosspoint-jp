#pragma once

// BufferedFileWriter: coalesces small writes into larger flushes through a
// non-owning, caller-provided buffer. Pure C++20, no Arduino / SdFat
// dependencies, so it is host-testable. The flush sink returns the number
// of bytes written; a short write (return != len) or any return < len is
// treated as failure, matching FsFile::write / Print::write semantics.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>

class BufferedFileWriter {
 public:
  using FlushFn = std::function<size_t(const uint8_t* data, size_t len)>;

  uint8_t* buf = nullptr;
  size_t capacity = 0;
  size_t used = 0;

  // Bind a caller-owned buffer. Does not flush; any previously buffered
  // bytes are dropped (used = 0).
  void attach(uint8_t* buffer, size_t cap) {
    buf = buffer;
    capacity = (buffer != nullptr) ? cap : 0;
    used = 0;
  }

  template <typename Fn>
  bool write(const uint8_t* data, size_t len, Fn&& flush) {
    if (len == 0 || !data) {
      return true;
    }
    if (!buf || capacity == 0) {
      return flushDirect(flush, data, len);
    }
    while (len > 0) {
      const size_t space = capacity - used;
      if (space == 0) {
        if (!flushBuffered(flush)) {
          return false;
        }
        continue;
      }
      if (len <= space) {
        // Fits in the remaining space: copy and flush only if the
        // buffer is now exactly full.
        std::memcpy(buf + used, data, len);
        used += len;
        data = nullptr;
        len = 0;
        if (used == capacity) {
          return flushBuffered(flush);
        }
        return true;
      }
      // Chunk does not fit: fill the buffer, flush it, then loop to
      // handle the remainder (oversized chunks are flushed in
      // capacity-sized chunks).
      std::memcpy(buf + used, data, space);
      used += space;
      data += space;
      len -= space;
      if (!flushBuffered(flush)) {
        return false;
      }
    }
    return true;
  }

  // Write any remaining buffered bytes and reset used to 0.
  template <typename Fn>
  bool flush(Fn&& flushFn) {
    return flushBuffered(flushFn);
  }

  // Drop buffered state without flushing (abort / error cleanup).
  void reset() {
    used = 0;
    buf = nullptr;
    capacity = 0;
  }

 private:
  template <typename Fn>
  bool flushDirect(Fn& flushFn, const uint8_t* data, size_t len) {
    return flushFn(data, len) == len;
  }

  template <typename Fn>
  bool flushBuffered(Fn& flushFn) {
    if (used == 0) {
      return true;
    }
    const size_t n = used;
    const bool ok = flushFn(buf, n) == n;
    used = 0;
    return ok;
  }
};
