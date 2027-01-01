#include "MappedInputManager.h"

#include "CrossPointSettings.h"

namespace {
using ButtonIndex = uint8_t;

// 側面ボタンの物理的な並び。`first` が並びの先頭（画面上で前・手前方向）、
// `second` が末尾（次方向）。ADC のチャンネル名と物理位置は一致しないので、
// 生の HalGPIO::BTN_UP / BTN_DOWN をこの構造体の外で直接使ってはならない。
//
//   X4: 右端に縦2つ。first = 物理上 = BTN_DOWN(5)、second = 物理下 = BTN_UP(4)。
//   X3: 左右の端に1つずつ。first = 左 = BTN_UP(4)、second = 右 = BTN_DOWN(5)。
//
// X3 側は実機で検証済み。X4 側は cjk-fork の b2c06f4c（on-device 検証と記載）と
// Issue #104 の報告症状（NEXT_PREV 設定で物理上=次ページ）が一致する。
struct SidePair {
  ButtonIndex first;
  ButtonIndex second;
};
constexpr SidePair kSideX4{HalGPIO::BTN_DOWN, HalGPIO::BTN_UP};
constexpr SidePair kSideX3{HalGPIO::BTN_UP, HalGPIO::BTN_DOWN};

// Mirror a front button hardware index (0<->3, 1<->2) for inverted orientation.
// Physical buttons reverse left-to-right when the device is held upside down.
constexpr ButtonIndex mirrorFront(ButtonIndex idx) { return 3 - idx; }
}  // namespace

uint8_t MappedInputManager::hardwareIndexFor(const Button button) const {
  const auto sideLayout = static_cast<CrossPointSettings::SIDE_BUTTON_LAYOUT>(SETTINGS.sideButtonLayout);
  const bool isX3 = gpio.deviceIsX3();
  const SidePair& sideHw = isX3 ? kSideX3 : kSideX4;
  const bool inverted = effectiveOrientation == Orientation::PortraitInverted;
  const bool landscapeCW = effectiveOrientation == Orientation::LandscapeClockwise;
  const bool landscapeCCW = effectiveOrientation == Orientation::LandscapeCounterClockwise;

  const ButtonIndex sideFirst = inverted ? sideHw.second : sideHw.first;
  const ButtonIndex sideSecond = inverted ? sideHw.first : sideHw.second;
  const ButtonIndex sideIncrease = isX3 ? sideSecond : sideFirst;
  const ButtonIndex sideDecrease = isX3 ? sideFirst : sideSecond;

  const bool prevNext = sideLayout == CrossPointSettings::PREV_NEXT;
  const ButtonIndex pageBackHw = prevNext ? sideHw.first : sideHw.second;
  const ButtonIndex pageForwardHw = prevNext ? sideHw.second : sideHw.first;

  switch (button) {
    case Button::Back: return inverted ? mirrorFront(SETTINGS.frontButtonBack) : SETTINGS.frontButtonBack;
    case Button::Confirm: return inverted ? mirrorFront(SETTINGS.frontButtonConfirm) : SETTINGS.frontButtonConfirm;
    case Button::Left:
      if (inverted) return mirrorFront(SETTINGS.frontButtonLeft);
      if (landscapeCCW) return SETTINGS.frontButtonRight;
      return SETTINGS.frontButtonLeft;
    case Button::Right:
      if (inverted) return mirrorFront(SETTINGS.frontButtonRight);
      if (landscapeCCW) return SETTINGS.frontButtonLeft;
      return SETTINGS.frontButtonRight;
    case Button::Up: return sideFirst;
    case Button::Down: return sideSecond;
    case Button::ValueIncrease: return sideIncrease;
    case Button::ValueDecrease: return sideDecrease;
    case Button::Power: return HalGPIO::BTN_POWER;
    case Button::PageBack: return (inverted || landscapeCW) ? pageForwardHw : pageBackHw;
    case Button::PageForward: return (inverted || landscapeCW) ? pageBackHw : pageForwardHw;
  }
  return HalGPIO::BTN_BACK;  // unreachable: switch is exhaustive
}

bool MappedInputManager::mapButton(const Button button, bool (HalGPIO::*fn)(uint8_t) const) const {
  return (gpio.*fn)(hardwareIndexFor(button));
}

void MappedInputManager::injectPageForward() { gpio.injectPress(hardwareIndexFor(Button::PageForward)); }
void MappedInputManager::injectButton(const Button button) { gpio.injectPress(hardwareIndexFor(button)); }
void MappedInputManager::injectPageBack() { gpio.injectPress(hardwareIndexFor(Button::PageBack)); }

bool MappedInputManager::wasPressed(const Button button) const { return mapButton(button, &HalGPIO::wasPressed); }

bool MappedInputManager::wasReleased(const Button button) const { return mapButton(button, &HalGPIO::wasReleased); }

bool MappedInputManager::isPressed(const Button button) const { return mapButton(button, &HalGPIO::isPressed); }

bool MappedInputManager::wasAnyPressed() const { return gpio.wasAnyPressed(); }

bool MappedInputManager::wasAnyReleased() const { return gpio.wasAnyReleased(); }

unsigned long MappedInputManager::getHeldTime() const { return gpio.getHeldTime(); }

MappedInputManager::Labels MappedInputManager::mapLabels(const char* back, const char* confirm, const char* previous,
                                                         const char* next) const {
  // Build the label order based on the configured hardware mapping.
  // LandscapeCCW: front buttons rotate to right side (vertical). Physical
  // top-to-bottom becomes GPIO 3,2,1,0. drawButtonHints reverses labels
  // (0<->3, 1<->2) so that visual top = labels[3]. To make physical top = previous
  // (user expectation: up = previous page), we swap previous<->next in the label
  // assignment so that after drawButtonHints' reversal the labels match.
  const bool swapPrevNext = effectiveOrientation == Orientation::LandscapeCounterClockwise;
  const char* prev = swapPrevNext ? next : previous;
  const char* nxt = swapPrevNext ? previous : next;

  auto labelForHardware = [&](uint8_t hw) -> const char* {
    // Compare against configured logical roles and return the matching label.
    if (hw == SETTINGS.frontButtonBack) {
      return back;
    }
    if (hw == SETTINGS.frontButtonConfirm) {
      return confirm;
    }
    if (hw == SETTINGS.frontButtonLeft) {
      return prev;
    }
    if (hw == SETTINGS.frontButtonRight) {
      return nxt;
    }
    return "";
  };

  return {labelForHardware(HalGPIO::BTN_BACK), labelForHardware(HalGPIO::BTN_CONFIRM),
          labelForHardware(HalGPIO::BTN_LEFT), labelForHardware(HalGPIO::BTN_RIGHT)};
}

StrId MappedInputManager::sideButtonPositionLabel(const Button button) const {
  // Button::Up は側面ボタンの並びの先頭側（sideFirst）、Down は後ろ側。
  // 先頭側の物理位置: X3 は左端、X4 は右端の上。反転時は割当も反転するので、
  // 画面から見た位置は縦持ちなら向きに関わらず同じになる。
  // 横向きは端末の回転で辺が移る: CW（時計回り）では 上→右, 右→下, 下→左, 左→上。
  const bool isUp = button == Button::Up;
  const bool isX3 = gpio.deviceIsX3();
  switch (effectiveOrientation) {
    case Orientation::LandscapeClockwise:
      // X3: 左端→上, 右端→下。X4: 上→右, 下→左
      if (isX3) return isUp ? StrId::STR_DIR_UP : StrId::STR_DIR_DOWN;
      return isUp ? StrId::STR_DIR_RIGHT : StrId::STR_DIR_LEFT;
    case Orientation::LandscapeCounterClockwise:
      // X3: 左端→下, 右端→上。X4: 上→左, 下→右
      if (isX3) return isUp ? StrId::STR_DIR_DOWN : StrId::STR_DIR_UP;
      return isUp ? StrId::STR_DIR_LEFT : StrId::STR_DIR_RIGHT;
    case Orientation::Portrait:
    case Orientation::PortraitInverted:
    default:
      if (isX3) return isUp ? StrId::STR_DIR_LEFT : StrId::STR_DIR_RIGHT;
      return isUp ? StrId::STR_DIR_UP : StrId::STR_DIR_DOWN;
  }
}

int MappedInputManager::getPressedFrontButton() const {
  // Scan the raw front buttons in hardware order.
  // This bypasses remapping so the remap activity can capture physical presses.
  if (gpio.wasPressed(HalGPIO::BTN_BACK)) {
    return HalGPIO::BTN_BACK;
  }
  if (gpio.wasPressed(HalGPIO::BTN_CONFIRM)) {
    return HalGPIO::BTN_CONFIRM;
  }
  if (gpio.wasPressed(HalGPIO::BTN_LEFT)) {
    return HalGPIO::BTN_LEFT;
  }
  if (gpio.wasPressed(HalGPIO::BTN_RIGHT)) {
    return HalGPIO::BTN_RIGHT;
  }
  return -1;
}
