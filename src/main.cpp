#include <Arduino.h>
#include <HalSys.h>
#include <Epub.h>
#include <FontCacheManager.h>
#include <FontDecompressor.h>
#include <FontManager.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalRTC.h>
#include <HalStorage.h>
#include <HalSystem.h>
#include <HalTiltSensor.h>
#include <I18n.h>
#include <Logging.h>
#include <ScratchArena.h>
#include <HalI2C.h>
#include <HalSerial.h>
#include <builtinFonts/all.h>
#include <esp_task_wdt.h>
#include <sys/time.h>

#include <algorithm>
#include <cstring>
#include <ctime>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "KOReaderCredentialStore.h"
#include "MappedInputManager.h"
#include "OpdsServerStore.h"
#include "OrientationHelper.h"
#include "OtaRollback.h"
#include "RecentBooksStore.h"
#include "SdCardFontSystem.h"
#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "activities/settings/SdFirmwareUpdateActivity.h"
#ifdef GRAYSCALE_TEST_MODE
#include "activities/util/GrayscaleTestActivity.h"
#endif
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/ButtonNavigator.h"
#include "util/ScreenshotUtil.h"

// デバッグ: 起動時にどの時刻復元ブランチが使われたかを記録
// 0=未設定, 1=DS3231, 3=ESP-IDF, 5=なし
uint8_t g_timeRestoreSource = 0;

MappedInputManager mappedInputManager(gpio);
GfxRenderer renderer(display);
ActivityManager activityManager(renderer, mappedInputManager);
FontDecompressor fontDecompressor;
SdCardFontSystem sdFontSystem;
FontCacheManager fontCacheManager(renderer.getFontMap(), renderer.getSdCardFonts());

// Fonts
EpdFont notoserif14RegularFont(&notoserif_14_regular);
EpdFont notoserif14BoldFont(&notoserif_14_bold);
EpdFont notoserif14ItalicFont(&notoserif_14_italic);
EpdFont notoserif14BoldItalicFont(&notoserif_14_bolditalic);
EpdFontFamily notoserif14FontFamily(&notoserif14RegularFont, &notoserif14BoldFont, &notoserif14ItalicFont,
                                    &notoserif14BoldItalicFont);
#ifndef OMIT_FONTS
EpdFont notoserif12RegularFont(&notoserif_12_regular);
EpdFont notoserif12BoldFont(&notoserif_12_bold);
EpdFont notoserif12ItalicFont(&notoserif_12_italic);
EpdFont notoserif12BoldItalicFont(&notoserif_12_bolditalic);
EpdFontFamily notoserif12FontFamily(&notoserif12RegularFont, &notoserif12BoldFont, &notoserif12ItalicFont,
                                    &notoserif12BoldItalicFont);
EpdFont notoserif16RegularFont(&notoserif_16_regular);
EpdFont notoserif16BoldFont(&notoserif_16_bold);
EpdFont notoserif16ItalicFont(&notoserif_16_italic);
EpdFont notoserif16BoldItalicFont(&notoserif_16_bolditalic);
EpdFontFamily notoserif16FontFamily(&notoserif16RegularFont, &notoserif16BoldFont, &notoserif16ItalicFont,
                                    &notoserif16BoldItalicFont);
EpdFont notoserif18RegularFont(&notoserif_18_regular);
EpdFont notoserif18BoldFont(&notoserif_18_bold);
EpdFont notoserif18ItalicFont(&notoserif_18_italic);
EpdFont notoserif18BoldItalicFont(&notoserif_18_bolditalic);
EpdFontFamily notoserif18FontFamily(&notoserif18RegularFont, &notoserif18BoldFont, &notoserif18ItalicFont,
                                    &notoserif18BoldItalicFont);

EpdFont notosans12RegularFont(&notosans_12_regular);
EpdFont notosans12BoldFont(&notosans_12_bold);
EpdFont notosans12ItalicFont(&notosans_12_italic);
EpdFont notosans12BoldItalicFont(&notosans_12_bolditalic);
EpdFontFamily notosans12FontFamily(&notosans12RegularFont, &notosans12BoldFont, &notosans12ItalicFont,
                                   &notosans12BoldItalicFont);
EpdFont notosans14RegularFont(&notosans_14_regular);
EpdFont notosans14BoldFont(&notosans_14_bold);
EpdFont notosans14ItalicFont(&notosans_14_italic);
EpdFont notosans14BoldItalicFont(&notosans_14_bolditalic);
EpdFontFamily notosans14FontFamily(&notosans14RegularFont, &notosans14BoldFont, &notosans14ItalicFont,
                                   &notosans14BoldItalicFont);
EpdFont notosans16RegularFont(&notosans_16_regular);
EpdFont notosans16BoldFont(&notosans_16_bold);
EpdFont notosans16ItalicFont(&notosans_16_italic);
EpdFont notosans16BoldItalicFont(&notosans_16_bolditalic);
EpdFontFamily notosans16FontFamily(&notosans16RegularFont, &notosans16BoldFont, &notosans16ItalicFont,
                                   &notosans16BoldItalicFont);
EpdFont notosans18RegularFont(&notosans_18_regular);
EpdFont notosans18BoldFont(&notosans_18_bold);
EpdFont notosans18ItalicFont(&notosans_18_italic);
EpdFont notosans18BoldItalicFont(&notosans_18_bolditalic);
EpdFontFamily notosans18FontFamily(&notosans18RegularFont, &notosans18BoldFont, &notosans18ItalicFont,
                                   &notosans18BoldItalicFont);

EpdFont opendyslexic8RegularFont(&opendyslexic_8_regular);
EpdFont opendyslexic8BoldFont(&opendyslexic_8_bold);
EpdFont opendyslexic8ItalicFont(&opendyslexic_8_italic);
EpdFont opendyslexic8BoldItalicFont(&opendyslexic_8_bolditalic);
EpdFontFamily opendyslexic8FontFamily(&opendyslexic8RegularFont, &opendyslexic8BoldFont, &opendyslexic8ItalicFont,
                                      &opendyslexic8BoldItalicFont);
EpdFont opendyslexic10RegularFont(&opendyslexic_10_regular);
EpdFont opendyslexic10BoldFont(&opendyslexic_10_bold);
EpdFont opendyslexic10ItalicFont(&opendyslexic_10_italic);
EpdFont opendyslexic10BoldItalicFont(&opendyslexic_10_bolditalic);
EpdFontFamily opendyslexic10FontFamily(&opendyslexic10RegularFont, &opendyslexic10BoldFont, &opendyslexic10ItalicFont,
                                       &opendyslexic10BoldItalicFont);
EpdFont opendyslexic12RegularFont(&opendyslexic_12_regular);
EpdFont opendyslexic12BoldFont(&opendyslexic_12_bold);
EpdFont opendyslexic12ItalicFont(&opendyslexic_12_italic);
EpdFont opendyslexic12BoldItalicFont(&opendyslexic_12_bolditalic);
EpdFontFamily opendyslexic12FontFamily(&opendyslexic12RegularFont, &opendyslexic12BoldFont, &opendyslexic12ItalicFont,
                                       &opendyslexic12BoldItalicFont);
EpdFont opendyslexic14RegularFont(&opendyslexic_14_regular);
EpdFont opendyslexic14BoldFont(&opendyslexic_14_bold);
EpdFont opendyslexic14ItalicFont(&opendyslexic_14_italic);
EpdFont opendyslexic14BoldItalicFont(&opendyslexic_14_bolditalic);
EpdFontFamily opendyslexic14FontFamily(&opendyslexic14RegularFont, &opendyslexic14BoldFont, &opendyslexic14ItalicFont,
                                       &opendyslexic14BoldItalicFont);
#endif  // OMIT_FONTS

EpdFont smallFont(&notosans_8_regular);
EpdFontFamily smallFontFamily(&smallFont);

EpdFont ui10RegularFont(&ubuntu_10_regular);
EpdFont ui10BoldFont(&ubuntu_10_bold);
EpdFontFamily ui10FontFamily(&ui10RegularFont, &ui10BoldFont);

EpdFont ui12RegularFont(&ubuntu_12_regular);
EpdFont ui12BoldFont(&ubuntu_12_bold);
EpdFontFamily ui12FontFamily(&ui12RegularFont, &ui12BoldFont);

// 「動的壁紙」スリープ画面の見出し用フォント（数字と英大文字のみ、1bit、Noto Sans Bold）
EpdFont wallpaper26Font(&wallpaper_26_bold);
EpdFontFamily wallpaper26FontFamily(&wallpaper26Font);
EpdFont wallpaper13Font(&wallpaper_13_bold);
EpdFontFamily wallpaper13FontFamily(&wallpaper13Font);
EpdFont wallpaper8Font(&wallpaper_8_bold);
EpdFontFamily wallpaper8FontFamily(&wallpaper8Font);

// measurement of power button press duration calibration value
unsigned long t1 = 0;
unsigned long t2 = 0;

// Verify power button press duration on wake-up from deep sleep
// Pre-condition: isWakeupByPowerButton() == true
void verifyPowerButtonDuration() {
  if (SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP) {
    // Fast path for short press
    // Needed because inputManager.isPressed() may take up to ~500ms to return the correct state
    return;
  }

  // Give the user up to 1000ms to start holding the power button, and must hold for SETTINGS.getPowerButtonDuration()
  const auto start = halMillis();
  bool abort = false;
  // Subtract the current time, because inputManager only starts counting the HeldTime from the first update()
  // This way, we remove the time we already took to reach here from the duration,
  // assuming the button was held until now from halMillis()==0 (i.e. device start time).
  const uint16_t calibration = start;
  const uint16_t calibratedPressDuration =
      (calibration < SETTINGS.getPowerButtonDuration()) ? SETTINGS.getPowerButtonDuration() - calibration : 1;

  gpio.update();
  // Needed because inputManager.isPressed() may take up to ~500ms to return the correct state
  while (!gpio.isPressed(HalGPIO::BTN_POWER) && halMillis() - start < 1000) {
    halDelayMs(10);  // only wait 10ms each iteration to not delay too much in case of short configured duration.
    gpio.update();
  }

  t2 = halMillis();
  if (gpio.isPressed(HalGPIO::BTN_POWER)) {
    do {
      halDelayMs(10);
      gpio.update();
    } while (gpio.isPressed(HalGPIO::BTN_POWER) && gpio.getHeldTime() < calibratedPressDuration);
    abort = gpio.getHeldTime() < calibratedPressDuration;
  } else {
    abort = true;
  }

  if (abort) {
    // Button released too early. Returning to sleep.
    // IMPORTANT: Re-arm the wakeup trigger before sleeping again
    powerManager.startDeepSleep(gpio, gpio.deviceIsX4() || !SETTINGS.rtcEnabled);
  }
}
void waitForPowerRelease() {
  gpio.update();
  while (gpio.isPressed(HalGPIO::BTN_POWER)) {
    halDelayMs(50);
    gpio.update();
  }
}

// デバッグ表示有効時、バッテリーログをSDカードに追記（/.crosspoint/power_log.txt）
static void appendPowerLog(const char* event) {
  if (!SETTINGS.debugDisplay) return;
  const time_t now = time(nullptr);
  struct tm ti;
  localtime_r(&now, &ti);

  // BQ27220から電圧(mV)と電流(mA)を読み取り（X3のみ）
  uint16_t voltageMv = 0;
  int16_t currentMa = 0;
  if (gpio.deviceIsX3()) {
    HalI2C::readReg16LE(0x55, 0x08, &voltageMv);  // BQ27220_VOLT_REG
    uint16_t rawCur = 0;
    if (HalI2C::readReg16LE(0x55, 0x0C, &rawCur)) {  // BQ27220_CUR_REG
      currentMa = static_cast<int16_t>(rawCur);
    }
  }

  char line[128];
  snprintf(line, sizeof(line), "%04d/%02d/%02d %02d:%02d:%02d %s %d%% %dmV %dmA RTC:%s\n", ti.tm_year + 1900,
           ti.tm_mon + 1, ti.tm_mday, ti.tm_hour, ti.tm_min, ti.tm_sec, event, powerManager.getBatteryPercentage(),
           voltageMv, currentMa, SETTINGS.rtcEnabled ? "ON" : "OFF");
  auto file = Storage.open("/.crosspoint/power_log.txt", O_WRONLY | O_CREAT | O_APPEND);
  if (file) {
    file.write(line, strlen(line));
    file.close();
  }
}

// Enter deep sleep mode
void enterDeepSleep() {
  HalPowerManager::Lock powerLock;  // Ensure we are at normal CPU frequency for sleep preparation
  APP_STATE.lastSleepFromReader = activityManager.isReaderActivity();
  APP_STATE.saveToFile();
  appendPowerLog("SLEEP");

  activityManager.goToSleep();

  halTiltSensor.deepSleep();
  display.deepSleep();
  LOG_DBG("MAIN", "Entering deep sleep");

  // X4: 常に完全電源断。X3: RTC無効なら完全電源断、RTC有効ならディープスリープ（DS3231時刻保持）
  const bool fullPowerOff = gpio.deviceIsX4() || !SETTINGS.rtcEnabled;
  powerManager.startDeepSleep(gpio, fullPowerOff);
}

void ensureSdFontLoaded(bool isVertical) { sdFontSystem.ensureLoaded(renderer, isVertical); }

void setupDisplayAndFonts() {
  display.begin();
  renderer.begin();
  activityManager.begin();
  LOG_DBG("MAIN", "Display initialized");

  // Initialize font decompressor for compressed reader fonts
  if (!fontDecompressor.init()) {
    LOG_ERR("MAIN", "Font decompressor init failed");
  }
  fontCacheManager.setFontDecompressor(&fontDecompressor);
  renderer.setFontCacheManager(&fontCacheManager);
  renderer.insertFont(NOTOSERIF_14_FONT_ID, notoserif14FontFamily);
#ifndef OMIT_FONTS
  renderer.insertFont(NOTOSERIF_12_FONT_ID, notoserif12FontFamily);
  renderer.insertFont(NOTOSERIF_16_FONT_ID, notoserif16FontFamily);
  renderer.insertFont(NOTOSERIF_18_FONT_ID, notoserif18FontFamily);

  renderer.insertFont(NOTOSANS_12_FONT_ID, notosans12FontFamily);
  renderer.insertFont(NOTOSANS_14_FONT_ID, notosans14FontFamily);
  renderer.insertFont(NOTOSANS_16_FONT_ID, notosans16FontFamily);
  renderer.insertFont(NOTOSANS_18_FONT_ID, notosans18FontFamily);
  renderer.insertFont(OPENDYSLEXIC_8_FONT_ID, opendyslexic8FontFamily);
  renderer.insertFont(OPENDYSLEXIC_10_FONT_ID, opendyslexic10FontFamily);
  renderer.insertFont(OPENDYSLEXIC_12_FONT_ID, opendyslexic12FontFamily);
  renderer.insertFont(OPENDYSLEXIC_14_FONT_ID, opendyslexic14FontFamily);
#endif  // OMIT_FONTS
  renderer.insertFont(UI_10_FONT_ID, ui10FontFamily);
  renderer.insertFont(UI_12_FONT_ID, ui12FontFamily);
  renderer.insertFont(SMALL_FONT_ID, smallFontFamily);
  renderer.insertFont(WALLPAPER_26_FONT_ID, wallpaper26FontFamily);
  renderer.insertFont(WALLPAPER_13_FONT_ID, wallpaper13FontFamily);
  renderer.insertFont(WALLPAPER_8_FONT_ID, wallpaper8FontFamily);
  // 内蔵 CJK UI フォントへの ASCII 置き換えを受けず、自前の字形で描く
  renderer.setExactGlyphFont(WALLPAPER_26_FONT_ID);
  renderer.setExactGlyphFont(WALLPAPER_13_FONT_ID);
  renderer.setExactGlyphFont(WALLPAPER_8_FONT_ID);

  // Discover and load SD card fonts
  sdFontSystem.begin(renderer);

  LOG_DBG("MAIN", "Fonts setup");
}

// SPIピンを明示的にリセットする。ディープスリープ中にSDカードを抜き差しした場合、
// SPIバスが不定状態になり sd.begin() がハングする可能性がある（Issue #23）。
static void resetSpiPins() {
  constexpr gpio_num_t spiPins[] = {
      GPIO_NUM_7,   // SPI_MISO (SD/Display共有)
      GPIO_NUM_8,   // EPD_SCLK
      GPIO_NUM_10,  // EPD_MOSI
      GPIO_NUM_12,  // SD_CS
  };
  for (auto pin : spiPins) {
    gpio_reset_pin(pin);
  }
}

void setup() {
  t1 = halMillis();

  // タイムゾーン設定（JST = UTC+9）。ディープスリープ後のリブートでも
  // localtime_r()が日本時間を返すようにするため、起動直後に設定する。
  setenv("TZ", "JST-9", 1);
  tzset();

  resetSpiPins();
  HalSystem::begin();
  gpio.begin();
  powerManager.begin();
  halRTC.begin();
  halTiltSensor.begin();

#ifdef ENABLE_SERIAL_LOG
  // Serial 初期化は無条件で行う。
  //
  // 過去の実装では gpio.isUsbConnected() で判定していたが、X3 では BQ27220 の
  // 電流レジスタ(充電中=電流>0)を見て USB 接続を推測しているため、バッテリー
  // 100% で充電電流が流れない状態だと USB 接続時でも Serial が有効化されず
  // フラッシュや監視ができないという副作用があった (crosspoint-reader/#2467)。
  //
  // 250ms の delay は USB Serial/JTAG ペリフェラルの電源投入とホスト側の
  // enumeration 完了を待つためのもの。cold boot で races を防ぐ。
  // (upstream crosspoint-reader/develop より)
  halDelayMs(250);
  HalSerial::begin();
#endif

  LOG_INF("MAIN", "Hardware detect: %s", gpio.deviceIsX3() ? "X3" : "X4");
  // パネルコントローラ判別の診断リプレイ: 判別自体は gpio.begin() (Serial
  // 初期化前) で走るため、ここで VER/FLG/MTP ダンプをシリアルに再出力する。
  gpio.logX3DisplayProbeDiag();

  // SD Card Initialization
  // We need 6 open files concurrently when parsing a new chapter
  // WDTガード: sd.begin()がSPIハングした場合、5秒で自動再起動する（Issue #23）
  static const esp_task_wdt_config_t wdtConfig = {
      .timeout_ms = 5000,
      .idle_core_mask = 0,
      .trigger_panic = true,
  };
  esp_task_wdt_init(&wdtConfig);
  esp_task_wdt_add(NULL);
  const bool sdOk = Storage.begin();
  esp_task_wdt_delete(NULL);
  esp_task_wdt_deinit();
  if (!sdOk) {
    LOG_ERR("MAIN", "SD card initialization failed");
    setupDisplayAndFonts();
    activityManager.goToFullScreenMessage("SD card error", EpdFontFamily::BOLD);
    return;
  }

  HalSystem::checkPanic();

  SETTINGS.loadFromFile();
  I18N.loadSettings();
  KOREADER_STORE.loadFromFile();
  OPDS_STORE.loadFromFile();
  UITheme::getInstance().reload();
  ButtonNavigator::setMappedInputManager(mappedInputManager);

  // CJK: External font system
  renderer.setReaderFallbackFontId(SETTINGS.getBuiltInReaderFontId(false));
  FontManager::getInstance().scanFonts();
  FontManager::getInstance().loadSettings();

  // CJK: Dark mode
  renderer.setDarkMode(SETTINGS.colorMode == CrossPointSettings::COLOR_MODE::DARK_MODE);
  renderer.setInvertImagesInDarkMode(SETTINGS.invertImages);

  const auto wakeupReason = gpio.getWakeupReason();
  switch (wakeupReason) {
    case HalGPIO::WakeupReason::PowerButton:
      LOG_DBG("MAIN", "Verifying power button press duration");
      gpio.verifyPowerButtonWakeup(SETTINGS.getPowerButtonDuration(),
                                   SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP);
      break;
    case HalGPIO::WakeupReason::AfterUSBPower:
      // If USB power caused a cold boot, go back to sleep
      LOG_DBG("MAIN", "Wakeup reason: After USB Power");
      powerManager.startDeepSleep(gpio, gpio.deviceIsX4() || !SETTINGS.rtcEnabled);
      break;
    case HalGPIO::WakeupReason::AfterFlash:
      // After flashing, just proceed to boot
    case HalGPIO::WakeupReason::Other:
    default:
      break;
  }

  // Recovery firmware mode: 起動時に電源+側面ボタン（並びの先頭側）の同時押しで
  // SD カード経由のファーム更新画面へ直行する。USB フラッシュがロック
  // された端末（特に X3）で他 FW へ戻すための救済経路。
  //
  // ボタン位置: 側面ボタンの並びの先頭側を使う。X3 は左側面の BTN_UP、
  // X4 は右側面の上側（BTN_DOWN）。MappedInputManager.cpp の SidePair 参照。
  bool recoveryFirmwareMode = false;
  if (wakeupReason == HalGPIO::WakeupReason::PowerButton) {
    // isPressed() needs ~half a second to settle after boot.
    const unsigned long settleStart = halMillis();
    while (halMillis() - settleStart < 500) {
      gpio.update();
      halDelayMs(10);
    }
    const uint8_t recoveryButton = gpio.deviceIsX3() ? HalGPIO::BTN_UP : HalGPIO::BTN_DOWN;
    if (gpio.isPressed(recoveryButton)) {
      recoveryFirmwareMode = true;
      LOG_INF("MAIN", "Recovery firmware mode (side-first + POWER held at boot)");
    }
  }

  // First serial output only here to avoid timing inconsistencies for power button press duration verification
  LOG_DBG("MAIN", "Starting CrossPoint version " CROSSPOINT_VERSION);
  // markCurrentAppValid() より前に控えておく。setup() の最後で VALID にして
  // しまうと、あとから「override が効いていたか」を確かめる術が無くなる。
  // OTA/SD更新の直後の初回起動なら PENDING_VERIFY になる。VALID しか出ないなら
  // verifyRollbackLater() の override が効いておらず、initArduino() が既に
  // 確認を済ませてしまっている（scripts/check_rollback_hook.py も参照）。
  ota_rollback::captureBootState();
  LOG_INF("BOOT", "Running %s, ota state %s", ota_rollback::runningPartitionLabel(), ota_rollback::bootStateName());

  setupDisplayAndFonts();

  // Single 50 KB scratch arena (48 KB BW framebuffer + 2 KB headroom),
  // allocated once at boot so hot paths never fragment the heap.
  if (globalScratchArena().init(50000)) {
    LOG_INF("MAIN", "ScratchArena capacity=%zu remaining=%zu freeHeap=%d", globalScratchArena().capacity(),
            globalScratchArena().remaining(), halFreeHeap());
  } else {
    LOG_ERR("MAIN", "ScratchArena init failed");
  }

#ifdef GRAYSCALE_TEST_MODE
  activityManager.replaceActivity(std::make_unique<GrayscaleTestActivity>(renderer, mappedInputManager));
  return;
#endif

  if (recoveryFirmwareMode) {
    // 表示とフォントが揃ったら即リカバリ画面へ (#116)。APP_STATE / RECENT_BOOKS の
    // 読み込みや時刻復元はここより後ろにあり、壊れたファームはそこで落ちることが
    // ある。救済経路がそれらに依存しないよう、通常起動の処理には一切入らない。
    // フォント初期化そのものが落ちる場合はこの前倒しでも救えない（既知の限界）。
    activityManager.replaceActivity(
        std::make_unique<SdFirmwareUpdateActivity>(renderer, mappedInputManager, /*recoveryMode=*/true));
    // 従来どおりリカバリ画面に到達した時点で確認済みにする。ここで確認しないと、
    // 誤ってリカバリに入っただけの正常なファームが次回起動でロールバックされる。
    ota_rollback::markCurrentAppValid();
    waitForPowerRelease();
    return;
  }

  activityManager.goToBoot();

  APP_STATE.loadFromFile();

  // 時刻復元の優先順位:
  // 1. DS3231 外部RTC（X3のみ、USB給電中は動作するがバッテリースリープでは電源断）
  // 2. ESP-IDF内部復元（CONFIG_NEWLIB_TIME_SYSCALL_USE_RTC_HRT、USB給電時のみ有効）
  // 時刻が不明な場合はエポック付近のまま残し、isTimeValid()がfalseを返すようにする。
  {
    const time_t bootTime = time(nullptr);
    struct tm rtcTm;
    if (halRTC.readTime(rtcTm)) {
      // DS3231 から UTC 時刻を復元
      // timegm() が利用できないため、TZを一時的にUTCに変更してmktime()を使用
      setenv("TZ", "UTC0", 1);
      tzset();
      const time_t rtcTime = mktime(&rtcTm);
      setenv("TZ", "JST-9", 1);
      tzset();
      if (rtcTime >= 1704067200) {
        struct timeval tv = {.tv_sec = rtcTime, .tv_usec = 0};
        settimeofday(&tv, nullptr);
        g_timeRestoreSource = 1;
        LOG_DBG("MAIN", "Restored time from DS3231: %ld (boot=%ld)", (long)rtcTime, (long)bootTime);
      } else {
        LOG_DBG("MAIN", "DS3231 time too old: %ld", (long)rtcTime);
      }
    } else if (bootTime >= 1704067200) {
      g_timeRestoreSource = 3;
      LOG_DBG("MAIN", "Using ESP-IDF restored time: %ld", (long)bootTime);
    } else {
      g_timeRestoreSource = 5;
      LOG_DBG("MAIN", "No valid time source available");
    }
  }

  // 前回の起動が自分自身の確認まで到達できず、ブートローダが旧アプリに戻した場合。
  // ユーザーには「アップデートしたのにバージョンが戻っている」としか見えないので、
  // 痕跡を残して後から追えるようにする。
  if (ota_rollback::didRollBack()) {
    LOG_INF("BOOT", "Previous boot did not confirm itself; rolled back to %s", ota_rollback::runningPartitionLabel());
    appendPowerLog("RLBK ");
  }

  // 起動時の ota_state を残す。実機ではシリアルが取れないことが多く、SDカードを
  // 抜いてこのログを読むのが一番確実な確認手段になる。
  {
    char wakeEvent[48];
    snprintf(wakeEvent, sizeof(wakeEvent), "WAKE  ota=%s", ota_rollback::bootStateName());
    appendPowerLog(wakeEvent);
  }

  RECENT_BOOKS.loadFromFile();

  if (HalSystem::isRebootFromPanic()) {
    // If we rebooted from a panic, go to crash report screen to show the panic info
    activityManager.goToCrashReport();
  } else if (APP_STATE.openEpubPath.empty() || !APP_STATE.lastSleepFromReader ||
             mappedInputManager.isPressed(MappedInputManager::Button::Back) || APP_STATE.readerActivityLoadCount > 0) {
    // Boot to home screen if no book is open, last sleep was not from reader, back button is held, or reader activity
    // crashed (indicated by readerActivityLoadCount > 0)
    activityManager.goHome();
  } else {
    // Clear app state to avoid getting into a boot loop if the epub doesn't load
    const auto path = APP_STATE.openEpubPath;
    APP_STATE.openEpubPath = "";
    APP_STATE.readerActivityLoadCount++;
    APP_STATE.saveToFile();
    activityManager.goToReader(path);
  }

  // ここまで来たら「このファームは起動できる」と確定してよい。フォント読み込み、
  // 設定と APP_STATE のパース、アクティビティ生成を全て通過している。
  // waitForPowerRelease() はボタンを離すまでブロックするので、その前に記録する。
  // 押しっぱなしのまま電源を切られると確認が残らず、次回起動で戻ってしまう。
  ota_rollback::markCurrentAppValid();

  // Ensure we're not still holding the power button before leaving setup
  waitForPowerRelease();
}

void loop() {
  static unsigned long maxLoopDuration = 0;
  const unsigned long loopStartTime = halMillis();
  static unsigned long lastMemPrint = 0;

  mappedInputManager.update();
  halTiltSensor.update(SETTINGS.tiltPageTurn, SETTINGS.orientation, activityManager.isReaderActivity());

  renderer.setFadingFix(SETTINGS.fadingFix);

  if (Serial && halMillis() - lastMemPrint >= 10000) {
    LOG_INF("MEM", "Free: %d bytes, Total: %d bytes, Min Free: %d bytes, MaxAlloc: %d bytes", halFreeHeap(),
            halHeapSize(), halMinFreeHeap(), halMaxAllocHeap());
    lastMemPrint = halMillis();
  }

  // Check for any user activity (button press or release) or active background work
  static unsigned long lastActivityTime = halMillis();

  // Handle incoming serial commands over pure ESP-IDF USB-Serial/JTAG.
  std::string line;
  if (HalSerial::readLine(line)) {
    if (line.rfind("CMD:", 0) == 0) {
      // Keep the device awake while a host is driving it via serial commands.
      lastActivityTime = halMillis();
      powerManager.setPowerSaving(false);
      std::string cmd = line.substr(4);
      while (!cmd.empty() && (cmd.back() == ' ' || cmd.back() == '\t' || cmd.back() == '\r')) cmd.pop_back();
      while (!cmd.empty() && (cmd.front() == ' ' || cmd.front() == '\t')) cmd.erase(cmd.begin());
      if (cmd == "SCREENSHOT") {
        const uint32_t bufferSize = display.getBufferSize();
        HalSerial::printf("SCREENSHOT_START:%u\n", static_cast<unsigned>(bufferSize));
        uint8_t* buf = display.getFrameBuffer();
        // 一度に渡すと送信バッファに入りきらず、何も送られない
        for (uint32_t sent = 0, retries = 0; sent < bufferSize && retries < 200;) {
          const size_t written = HalSerial::write(buf + sent, std::min<uint32_t>(bufferSize - sent, 256));
          sent += written;
          if (written > 0) {
            retries = 0;
          } else {
            retries++;
            halDelayMs(5);
          }
        }
        HalSerial::printf("SCREENSHOT_END\n");
      } else if (cmd == "NEXT") {
        mappedInputManager.injectPageForward();
        HalSerial::printf("KEY_OK:NEXT\n");
      } else if (cmd == "PREV") {
        mappedInputManager.injectPageBack();
        HalSerial::printf("KEY_OK:PREV\n");
      } else if (cmd.rfind("KEY ", 0) == 0) {
        using Button = MappedInputManager::Button;
        static constexpr std::pair<const char*, Button> keys[] = {
            {"BACK", Button::Back}, {"CONFIRM", Button::Confirm}, {"LEFT", Button::Left}, {"RIGHT", Button::Right}};
        for (const auto& [name, button] : keys) {
          if (cmd.compare(4, std::string::npos, name) != 0) continue;
          mappedInputManager.injectButton(button);
          HalSerial::printf("KEY_OK:%s\n", name);
        }
      } else if (cmd == "HOME") {
        activityManager.goHome();
        HalSerial::printf("HOME_OK\n");
      } else if (cmd == "MEM") {
        HalSerial::printf("MEM:%u,%u,%u\n", static_cast<unsigned>(halFreeHeap()),
                          static_cast<unsigned>(halMinFreeHeap()), static_cast<unsigned>(halMaxAllocHeap()));
      } else if (cmd.rfind("OPEN ", 0) == 0) {
        std::string path = cmd.substr(5);
        while (!path.empty() && (path.back() == ' ' || path.back() == '\t')) path.pop_back();
        while (!path.empty() && (path.front() == ' ' || path.front() == '\t')) path.erase(path.begin());
        if (!path.empty()) {
          activityManager.goToReader(path);
          HalSerial::printf("OPEN_OK:%s\n", path.c_str());
        }
      } else if (cmd.rfind("CAT ", 0) == 0) {
        std::string path = cmd.substr(4);
        while (!path.empty() && (path.back() == ' ' || path.back() == '\t')) path.pop_back();
        while (!path.empty() && (path.front() == ' ' || path.front() == '\t')) path.erase(path.begin());
        if (!path.empty()) {
          FsFile f;
          if (!Storage.openFileForRead("HIL", path.c_str(), f)) {
            HalSerial::println("CAT_ERR:NOT_FOUND");
          } else {
            HalSerial::println("CAT_START");
            uint8_t buffer[256];
            size_t remaining = 8192;
            while (remaining > 0) {
              const int toRead = static_cast<int>(std::min<size_t>(remaining, sizeof(buffer)));
              const int read = f.read(buffer, toRead);
              if (read <= 0) break;
              HalSerial::write(buffer, static_cast<size_t>(read));
              remaining -= static_cast<size_t>(read);
            }
            HalSerial::println();
            HalSerial::println("CAT_END");
          }
        }
      } else if (cmd == "LS" || cmd.rfind("LS ", 0) == 0) {
        std::string dir = (cmd.rfind("LS ", 0) == 0) ? cmd.substr(3) : "/";
        while (!dir.empty() && (dir.back() == ' ' || dir.back() == '\t')) dir.pop_back();
        while (!dir.empty() && (dir.front() == ' ' || dir.front() == '\t')) dir.erase(dir.begin());
        if (dir.empty()) dir = "/";
        HalSerial::printf("LS_START\n");
        auto dirHandle = Storage.open(dir.c_str());
        if (dirHandle && dirHandle.isDirectory()) {
          char name[256];
          for (auto entry = dirHandle.openNextFile(); entry; entry = dirHandle.openNextFile()) {
            if (entry.getName(name, sizeof(name)) > 0) {
              HalSerial::printf("%s%s\n", name, entry.isDirectory() ? "/" : "");
            }
            entry.close();
          }
        }
        HalSerial::printf("LS_END\n");
      }
    }
  }
  if (gpio.wasAnyPressed() || gpio.wasAnyReleased() || halTiltSensor.hadActivity() ||
      activityManager.preventAutoSleep()) {
    lastActivityTime = halMillis();         // Reset inactivity timer
    powerManager.setPowerSaving(false);  // Restore normal CPU frequency on user activity
  }

  static bool screenshotButtonsReleased = true;
  if (gpio.isPressed(HalGPIO::BTN_POWER) && gpio.isPressed(HalGPIO::BTN_DOWN)) {
    if (screenshotButtonsReleased) {
      screenshotButtonsReleased = false;
      {
        RenderLock lock;
        ScreenshotUtil::takeScreenshot(renderer);
      }
    }
    return;
  } else {
    screenshotButtonsReleased = true;
  }

  const unsigned long sleepTimeoutMs = SETTINGS.getSleepTimeoutMs();
  if (halMillis() - lastActivityTime >= sleepTimeoutMs) {
    LOG_DBG("SLP", "Auto-sleep triggered after %lu ms of inactivity", sleepTimeoutMs);
    enterDeepSleep();
    // This should never be hit as `enterDeepSleep` calls esp_deep_sleep_start
    return;
  }

  if (gpio.isPressed(HalGPIO::BTN_POWER) && gpio.getHeldTime() > SETTINGS.getPowerButtonDuration()) {
    // If the screenshot combination is potentially being pressed, don't sleep
    if (gpio.isPressed(HalGPIO::BTN_DOWN)) {
      return;
    }
    enterDeepSleep();
    // This should never be hit as `enterDeepSleep` calls esp_deep_sleep_start
    return;
  }

  // Refresh screen when power button is short-pressed with FORCE_REFRESH setting.
  if (SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::FORCE_REFRESH &&
      mappedInputManager.wasReleased(MappedInputManager::Button::Power)) {
    LOG_DBG("MAIN", "Manual screen refresh triggered");
    RenderLock lock;
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  }

  // Refresh the battery icon when USB is plugged or unplugged.
  // Placed after sleep guards so we never queue a render that won't be processed.
  if (gpio.wasUsbStateChanged()) {
    activityManager.requestUpdate();
  }

  const unsigned long activityStartTime = halMillis();
  activityManager.loop();
  const unsigned long activityDuration = halMillis() - activityStartTime;

  const unsigned long loopDuration = halMillis() - loopStartTime;
  if (loopDuration > maxLoopDuration) {
    maxLoopDuration = loopDuration;
    if (maxLoopDuration > 50) {
      LOG_DBG("LOOP", "New max loop duration: %lu ms (activity: %lu ms)", maxLoopDuration, activityDuration);
    }
  }

  // Add delay at the end of the loop to prevent tight spinning
  // When an activity requests skip loop delay (e.g., webserver running), use yield() for faster response
  // Otherwise, use longer delay to save power
  if (activityManager.skipLoopDelay() || gpio.wasAnyPressed() || gpio.wasAnyReleased()) {
    powerManager.setPowerSaving(false);  // Stay responsive during active input/rendering
    yield();                             // Give FreeRTOS a chance to run tasks, but return immediately
  } else {
    if (halMillis() - lastActivityTime >= HalPowerManager::IDLE_POWER_SAVING_MS) {
      // If we've been inactive for a while, increase the delay to save power
      powerManager.setPowerSaving(true);  // Lower CPU frequency after extended inactivity
      halDelayMs(50);
    } else {
      // Short delay to prevent tight loop while still being responsive
      halDelayMs(10);
    }
  }
}

#ifdef CROSSPOINT_ESPIDF
extern "C" void app_main(void) {
  setup();
  for (;;) {
    loop();
  }
}
#endif
