#pragma once

class Activity;  // forward declaration

// Single-task RAII guard for the duration of a scope. No FreeRTOS semaphore:
// rendering runs on loopTask only, so this only tracks nesting depth (peek()).
class RenderLock {
  bool isLocked = false;

 public:
  explicit RenderLock();
  explicit RenderLock(Activity&);  // unused for now, but keep for compatibility
  RenderLock(const RenderLock&) = delete;
  RenderLock& operator=(const RenderLock&) = delete;
  RenderLock(RenderLock&& other) noexcept;
  RenderLock& operator=(RenderLock&& other) noexcept;
  ~RenderLock();
  void unlock();
  static bool peek();
};
