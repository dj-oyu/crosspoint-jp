#pragma once
#include <functional>
#include <string>
#include <vector>

#include "../../fontIds.h"
#include "../Activity.h"

class ConfirmationActivity : public Activity {
 private:
  // Input data
  std::string heading;
  std::string body;

  const int margin = 20;
  const int spacing = 30;
  const int fontId = UI_10_FONT_ID;

  std::vector<std::string> headingLines;
  std::string safeBody;
  std::string neverLabel;
  std::string confirmLabel;
  std::string backLabel;
  std::string confirmMiddleLabel;
  bool armed = false;  // この画面になってからボタンが押されたか
  int startY = 0;
  int lineHeight = 0;

 public:
  // resultCode in ActivityResult::data: 0=confirm, 1=cancel, 2=never, 3=middle
  static constexpr int RESULT_NEVER = 2;
  static constexpr int RESULT_MIDDLE = 3;

  ConfirmationActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const std::string& heading,
                       const std::string& body, const std::string& neverLabel = "",
                       const std::string& confirmLabel = "", const std::string& backLabel = "",
                       const std::string& confirmMiddleLabel = "");

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;
};