#include "ActivityManager.h"

#include <HalPowerManager.h>

#include "OpdsServerStore.h"
#include "OrientationHelper.h"
#include "SdCardFontGlobals.h"
#include "boot_sleep/BootActivity.h"
#include "boot_sleep/SleepActivity.h"
#include "browser/OpdsBookBrowserActivity.h"
#include "home/CrashActivity.h"
#include "home/FileBrowserActivity.h"
#include "home/HomeActivity.h"
#include "home/RecentBooksActivity.h"
#include "network/CrossPointWebServerActivity.h"
#include "reader/ReaderActivity.h"
#include "settings/OpdsServerListActivity.h"
#include "settings/SettingsActivity.h"
#include "util/ButtonNavigator.h"
#include "util/FullScreenMessageActivity.h"

void ActivityManager::begin() {
  // No render task: rendering is performed synchronously by loop() on
  // loopTask (reclaims the 8192 B ActivityManagerRender stack + TCB/mutex).
}

void ActivityManager::renderCurrent() {
  if (!currentActivity || isRendering) {
    return;
  }
  renderRequested = false;
  isRendering = true;
  {
    HalPowerManager::Lock powerLock;
    currentActivity->render(RenderLock{});
  }
  isRendering = false;
  ButtonNavigator::notifyRenderCompleted();
}

void ActivityManager::loop() {
  if (currentActivity) {
    // Note: do not hold a lock here, the loop() method must be responsible for acquire one if needed
    currentActivity->loop();
  }

  while (pendingAction != PendingAction::None) {
    if (pendingAction == PendingAction::Pop) {
      RenderLock lock;

      if (!currentActivity) {
        // Should never happen in practice
        LOG_ERR("ACT", "Pop set but currentActivity is null; ignoring pop request");
        pendingAction = PendingAction::None;
        continue;
      }

      ActivityResult pendingResult = std::move(currentActivity->result);

      // Destroy the current activity
      exitActivity(lock);
      pendingAction = PendingAction::None;

      if (stackActivities.empty()) {
        LOG_DBG("ACT", "No more activities on stack, going home");
        lock.unlock();  // goHome may acquire its own lock
        goHome();
        continue;  // Will launch goHome immediately

      } else {
        currentActivity = std::move(stackActivities.back());
        stackActivities.pop_back();
        LOG_DBG("ACT", "Popped from activity stack, new size = %zu", stackActivities.size());

        // 前面に戻るアクティビティの画面・入力の向きを適用する。各アクティビティは
        // supportsLandscape() で「設定どおりの横向きを使う」か「Portrait/Inverted に留まる」かを
        // 決めるので、Portrait の UI サブアクティビティから横向きのリーダーへ戻るときも
        // ここで正しく回転する。
        OrientationHelper::applyOrientation(renderer, mappedInput, currentActivity.get());
        // Handle result if necessary
        if (currentActivity->resultHandler) {
          LOG_DBG("ACT", "Handling result for popped activity");

          // Move it here to avoid the case where handler calling another startActivityForResult()
          auto handler = std::move(currentActivity->resultHandler);
          currentActivity->resultHandler = nullptr;
          lock.unlock();  // Handler may acquire its own lock
          handler(pendingResult);
        }

        // Request an update to ensure the popped activity gets re-rendered
        if (pendingAction == PendingAction::None) {
          requestUpdate();
        }

        // Handler may request another pending action, we will handle it in the next loop iteration
        continue;
      }

    } else if (pendingActivity) {
      // Current activity has requested a new activity to be launched
      RenderLock lock;

      if (pendingAction == PendingAction::Replace) {
        // Destroy the current activity
        exitActivity(lock);
        // Clear the stack
        while (!stackActivities.empty()) {
          stackActivities.back()->onExit();
          stackActivities.pop_back();
        }
      } else if (pendingAction == PendingAction::Push) {
        // Move current activity to stack
        stackActivities.push_back(std::move(currentActivity));
        LOG_DBG("ACT", "Pushed to activity stack, new size = %zu", stackActivities.size());
      }
      pendingAction = PendingAction::None;
      currentActivity = std::move(pendingActivity);

      // onEnter と初回描画が正しい向きを見るように、onEnter の前に画面・入力の向きを適用する。
      // 横向きのリーダーから push された UI サブアクティビティは Portrait/Inverted になり、
      // pop で戻るときに上の経路でリーダーの向きに戻る。
      // RenderLock を保持したまま行う（適用は enum の代入だけでロックを取らない）。
      // unlock 後に行うと、残っていた描画通知でレンダータスクが旧向きのまま 1 フレーム描き得る。
      OrientationHelper::applyOrientation(renderer, mappedInput, currentActivity.get());

      lock.unlock();  // onEnter may acquire its own lock
      currentActivity->onEnter();

      // onEnter may request another pending action, we will handle it in the next loop iteration
      continue;
    }
  }

  if (renderRequested && currentActivity) {
    renderCurrent();
  }
}

void ActivityManager::exitActivity(const RenderLock& lock) {
  // Note: lock must be held by the caller
  if (currentActivity) {
    currentActivity->onExit();
    currentActivity.reset();
  }
}

void ActivityManager::replaceActivity(std::unique_ptr<Activity>&& newActivity) {
  // Note: no lock here, this is usually called by loop() and we may run into deadlock
  if (currentActivity) {
    // Defer launch if we're currently in an activity, to avoid deleting the current activity
    // leading to the "delete this" problem
    pendingActivity = std::move(newActivity);
    pendingAction = PendingAction::Replace;
  } else {
    // No current activity, safe to launch immediately
    currentActivity = std::move(newActivity);
    // 起動直後（Boot）も含め、初回描画の前に向きを適用する
    OrientationHelper::applyOrientation(renderer, mappedInput, currentActivity.get());
    currentActivity->onEnter();
  }
}

void ActivityManager::goToFileTransfer() {
  replaceActivity(std::make_unique<CrossPointWebServerActivity>(renderer, mappedInput));
}

void ActivityManager::goToSettings() { replaceActivity(std::make_unique<SettingsActivity>(renderer, mappedInput)); }

void ActivityManager::goToFileBrowser(std::string path) {
  replaceActivity(std::make_unique<FileBrowserActivity>(renderer, mappedInput, std::move(path)));
}

void ActivityManager::goToRecentBooks() {
  replaceActivity(std::make_unique<RecentBooksActivity>(renderer, mappedInput));
}

void ActivityManager::goToBrowser() {
  const auto& servers = OPDS_STORE.getServers();
  // Skip the server picker when there's only one server configured
  if (servers.size() == 1) {
    replaceActivity(std::make_unique<OpdsBookBrowserActivity>(renderer, mappedInput, servers[0]));
  } else {
    replaceActivity(std::make_unique<OpdsServerListActivity>(renderer, mappedInput, true));
  }
}

void ActivityManager::goToReader(std::string path) {
  ensureSdFontLoaded();
  replaceActivity(std::make_unique<ReaderActivity>(renderer, mappedInput, std::move(path)));
}

void ActivityManager::goToSleep() {
  replaceActivity(std::make_unique<SleepActivity>(renderer, mappedInput));
  loop();  // Important: sleep screen must be rendered immediately, the caller will go to sleep right after this returns
}

void ActivityManager::goToBoot() { replaceActivity(std::make_unique<BootActivity>(renderer, mappedInput)); }

void ActivityManager::goToFullScreenMessage(std::string message, EpdFontFamily::Style style) {
  replaceActivity(std::make_unique<FullScreenMessageActivity>(renderer, mappedInput, std::move(message), style));
}

void ActivityManager::goToCrashReport() { replaceActivity(std::make_unique<CrashActivity>(renderer, mappedInput)); }

void ActivityManager::goHome() { replaceActivity(std::make_unique<HomeActivity>(renderer, mappedInput)); }

void ActivityManager::pushActivity(std::unique_ptr<Activity>&& activity) {
  if (pendingActivity) {
    // Should never happen in practice
    LOG_ERR("ACT", "pendingActivity while pushActivity is not expected");
    pendingActivity.reset();
  }
  pendingActivity = std::move(activity);
  pendingAction = PendingAction::Push;
}

void ActivityManager::popActivity() {
  if (pendingActivity) {
    // Should never happen in practice
    LOG_ERR("ACT", "pendingActivity while popActivity is not expected");
    pendingActivity.reset();
  }
  pendingAction = PendingAction::Pop;
}

bool ActivityManager::preventAutoSleep() const { return currentActivity && currentActivity->preventAutoSleep(); }

bool ActivityManager::isReaderActivity() const { return currentActivity && currentActivity->isReaderActivity(); }

bool ActivityManager::skipLoopDelay() const { return currentActivity && currentActivity->skipLoopDelay(); }

void ActivityManager::requestUpdate(bool /*immediate*/) {
  renderRequested = true;
}

void ActivityManager::requestUpdateAndWait() {
  if (!currentActivity || isRendering) {
    return;
  }
  renderCurrent();
}

// RenderLock
// Single-task no-op RAII guard: only tracks how many locks are currently
// held so peek() and nested RenderLock constructions remain meaningful.
// No FreeRTOS semaphore is allocated or taken.

namespace {
int renderLockDepth = 0;
}  // namespace

RenderLock::RenderLock() { ++renderLockDepth; isLocked = true; }

RenderLock::RenderLock([[maybe_unused]] Activity&) { ++renderLockDepth; isLocked = true; }

RenderLock::RenderLock(RenderLock&& other) noexcept : isLocked(other.isLocked) { other.isLocked = false; }

RenderLock& RenderLock::operator=(RenderLock&& other) noexcept {
  if (this != &other) {
    if (isLocked) {
      --renderLockDepth;
    }
    isLocked = other.isLocked;
    other.isLocked = false;
  }
  return *this;
}

RenderLock::~RenderLock() {
  if (isLocked) {
    --renderLockDepth;
    isLocked = false;
  }
}

void RenderLock::unlock() {
  if (isLocked) {
    --renderLockDepth;
    isLocked = false;
  }
}

/**
 * Checks if any RenderLock is currently held.
 *
 * @return true if a RenderLock is held, otherwise false.
 */
bool RenderLock::peek() { return renderLockDepth > 0; }
