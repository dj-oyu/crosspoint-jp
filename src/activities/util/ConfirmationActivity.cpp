#include "ConfirmationActivity.h"

#include <I18n.h>

#include "../../components/UITheme.h"
#include "../ActivityResult.h"
#include "HalDisplay.h"

namespace {
constexpr size_t MAX_HEADING_LINES = 3;

// 空白の無い日本語の題名でも末尾（巻数など）まで見えるよう、文字単位で折り返す。
std::vector<std::string> wrapHeading(const GfxRenderer& renderer, const int fontId, const std::string& text,
                                     const int maxWidth) {
  std::vector<std::string> lines;
  size_t begin = 0;
  while (begin < text.size()) {
    if (lines.size() + 1 == MAX_HEADING_LINES) {
      lines.push_back(renderer.truncatedText(fontId, text.c_str() + begin, maxWidth, EpdFontFamily::BOLD));
      break;
    }
    size_t end = begin;
    while (end < text.size()) {
      size_t next = end + 1;
      while (next < text.size() && (static_cast<unsigned char>(text[next]) & 0xC0) == 0x80) next++;
      const std::string line = text.substr(begin, next - begin);
      if (end > begin && renderer.getTextWidth(fontId, line.c_str(), EpdFontFamily::BOLD) > maxWidth) break;
      end = next;
    }
    lines.push_back(text.substr(begin, end - begin));
    begin = end;
  }
  return lines;
}
}  // namespace

ConfirmationActivity::ConfirmationActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                           const std::string& heading, const std::string& body,
                                           const std::string& neverLabel, const std::string& confirmLabel,
                                           const std::string& backLabel, const std::string& confirmMiddleLabel)
    : Activity("Confirmation", renderer, mappedInput),
      heading(heading),
      body(body),
      neverLabel(neverLabel),
      confirmLabel(confirmLabel),
      backLabel(backLabel),
      confirmMiddleLabel(confirmMiddleLabel) {}

void ConfirmationActivity::onEnter() {
  Activity::onEnter();

  lineHeight = renderer.getLineHeight(fontId);
  // ボタンヒントの領域を除いた矩形に収める（横向きではヒントが短辺側に来る）
  const Rect area = UITheme::getContentArea(renderer);
  const int maxWidth = area.width - (margin * 2);

  headingLines = wrapHeading(renderer, fontId, heading, maxWidth);
  if (!body.empty()) {
    safeBody = renderer.truncatedText(fontId, body.c_str(), maxWidth, EpdFontFamily::REGULAR);
  }

  int totalHeight = 0;
  totalHeight += static_cast<int>(headingLines.size()) * lineHeight;
  if (!safeBody.empty()) totalHeight += lineHeight;
  if (!headingLines.empty() && !safeBody.empty()) totalHeight += spacing;

  startY = area.y + (area.height - totalHeight) / 2;

  requestUpdate(true);
}

void ConfirmationActivity::render(RenderLock&& lock) {
  renderer.clearScreen();

  int currentY = startY;
  LOG_DBG("CONF", "currentY: %d", currentY);
  // ヒント領域を除いた幅で中央揃えする
  const Rect area = UITheme::getContentArea(renderer);
  auto drawCentered = [&](const int y, const char* text, const EpdFontFamily::Style style) {
    const int x = area.x + (area.width - renderer.getTextWidth(fontId, text, style)) / 2;
    renderer.drawText(fontId, x, y, text, true, style);
  };
  // Draw Heading
  for (const auto& line : headingLines) {
    drawCentered(currentY, line.c_str(), EpdFontFamily::BOLD);
    currentY += lineHeight;
  }
  if (!headingLines.empty()) currentY += spacing;

  // Draw Body
  if (!safeBody.empty()) {
    drawCentered(currentY, safeBody.c_str(), EpdFontFamily::REGULAR);
  }

  // Draw UI Elements
  const char* confirmText = confirmLabel.empty() ? I18N.get(StrId::STR_CONFIRM) : confirmLabel.c_str();
  const char* backText =
      backLabel.empty() ? (neverLabel.empty() ? "" : I18N.get(StrId::STR_CLOSE_BOOK)) : backLabel.c_str();
  const char* middleText = confirmMiddleLabel.empty() ? "" : confirmMiddleLabel.c_str();
  const auto labels = neverLabel.empty()
                          ? mappedInput.mapLabels(backText, middleText, I18N.get(StrId::STR_CANCEL), confirmText)
                          : mappedInput.mapLabels(backText, middleText, neverLabel.c_str(), confirmText);
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  renderer.displayBuffer(HalDisplay::RefreshMode::FAST_REFRESH);
}

void ConfirmationActivity::loop() {
  // この画面を開いたボタンを離しただけで決定しないよう、ここで押されるまで待つ
  if (!armed) {
    armed = mappedInput.wasAnyPressed();
    if (!armed) return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Right)) {
    ActivityResult res;
    res.isCancelled = false;
    setResult(std::move(res));
    finish();
    return;
  }

  if (!confirmMiddleLabel.empty() && mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    ActivityResult res;
    res.isCancelled = true;
    res.data = MenuResult{RESULT_MIDDLE};
    setResult(std::move(res));
    finish();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Left)) {
    if (!neverLabel.empty()) {
      // "Never" option (don't ask again)
      ActivityResult res;
      res.isCancelled = true;
      res.data = MenuResult{RESULT_NEVER};
      setResult(std::move(res));
    } else {
      // Standard cancel
      ActivityResult res;
      res.isCancelled = true;
      setResult(std::move(res));
    }
    finish();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    // Close / cancel
    ActivityResult res;
    res.isCancelled = true;
    setResult(std::move(res));
    finish();
    return;
  }
}