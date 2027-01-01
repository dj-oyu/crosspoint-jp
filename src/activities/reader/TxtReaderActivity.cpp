#include "TxtReaderActivity.h"

#include <Bench.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Memory.h>
#include <ScratchArena.h>
#include <SdCardFont.h>
#include <Serialization.h>

#include <algorithm>
#include <cstring>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "MappedInputManager.h"
#include "NextBookPrompt.h"
#include "ReaderUtils.h"
#include "ReadingStatusHelper.h"
#include "RecentBooksStore.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {
constexpr size_t CHUNK_SIZE = 8 * 1024;  // 8KB chunk for reading
// 次のページの位置がまだ分からないときに、最初に文字幅を準備する量。
constexpr size_t TYPICAL_PAGE_BYTES = 2048;
// 表示するページまでの目次がこれ以上足りないときだけ「インデックス中」を出す。
// 少なければ e-ink の更新（約0.5秒）のほうが処理そのものより長くかかる。
constexpr int POPUP_MIN_PAGES = 20;
// Cache file magic and version
constexpr uint32_t CACHE_MAGIC = 0x54585449;  // "TXTI"
// 形式やページの区切り方を変えたら上げる。.txt と .md は別々に上げてよいが、
// 同じ番号は使わないこと。
constexpr uint8_t TXT_CACHE_VERSION = 4;
constexpr uint8_t MARKDOWN_CACHE_VERSION = 5;

// 読み込み用バッファ。アリーナを優先し、空きが無ければヒープから取る。
struct ChunkBuffer {
  ScratchArena::Scope scope{globalScratchArena()};
  std::unique_ptr<uint8_t[]> heap;
  uint8_t* data = globalScratchArena().allocArray<uint8_t>(CHUNK_SIZE + 1);

  ChunkBuffer() {
    if (data) return;
    heap = makeUniqueNoThrow<uint8_t[]>(CHUNK_SIZE + 1);
    data = heap.get();
    if (!data) LOG_ERR("TRS", "Failed to allocate %zu bytes", CHUNK_SIZE + 1);
  }
};
}  // namespace

void TxtReaderActivity::onEnter() {
  Activity::onEnter();

  if (!txt) {
    return;
  }

  // Screen orientation (renderer + input) is applied by ActivityManager via
  // OrientationHelper before onEnter(), so no explicit setOrientation here.

  txt->setupCacheDir();

  // Save current txt as last opened file and add to recent books
  auto filePath = txt->getPath();
  auto fileName = filePath.substr(filePath.rfind('/') + 1);
  APP_STATE.openEpubPath = filePath;
  APP_STATE.saveToFile();
  RECENT_BOOKS.addBook(filePath, fileName, "", "");

  // Trigger first update
  requestUpdate();
}

void TxtReaderActivity::onExit() {
  Activity::onExit();

  // 次のアクティビティの向きは ActivityManager が Pop / Replace 時に適用するので、
  // ここでは戻さない（EpubReaderActivity::onExit と同じ）。

  pageOffsets.clear();
  pageMarks.clear();
  indexWindow = {};
  indexBuffer.reset();
  currentPageLines.clear();
  APP_STATE.readerActivityLoadCount = 0;
  APP_STATE.saveToFile();
  txt.reset();

  // Release the SD card font's lazy caches — see EpubReaderActivity::onExit()
  // for why they must not outlive the reader.
  auto* fcm = renderer.getFontCacheManager();
  if (fcm) {
    fcm->clearCache();
    fcm->freeKernLigatureData();
  }
}

void TxtReaderActivity::loop() {
  // Long press BACK (1s+) goes to file selection
  if (mappedInput.isPressed(MappedInputManager::Button::Back) && mappedInput.getHeldTime() >= ReaderUtils::GO_HOME_MS) {
    activityManager.goToFileBrowser(txt ? txt->getPath() : "");
    return;
  }

  // Short press BACK goes directly to home
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) &&
      mappedInput.getHeldTime() < ReaderUtils::GO_HOME_MS) {
    onGoHome();
    return;
  }

  auto [prevTriggered, nextTriggered, fromTilt] = ReaderUtils::detectPageTurn(mappedInput);
  if (!prevTriggered && !nextTriggered) {
    // 操作が無いあいだに目次の続きを作る
    if (initialized && !indexComplete) indexNextPage();
    return;
  }

  if (prevTriggered && currentPage > 0) {
    currentPage--;
    requestUpdate();
  } else if (nextTriggered) {
    indexUntil(currentPage + 1);
    if (currentPage + 1 < static_cast<int>(pageOffsets.size())) {
      currentPage++;
      requestUpdate();
    } else if (!offerNextBook(*this, renderer, mappedInput, txt->getPath(), [this] { onGoHome(); })) {
      onGoHome();
    }
  }
}

void TxtReaderActivity::initializeReader() {
  if (initialized) {
    return;
  }

  // Store current settings for cache validation
  cachedFontId = SETTINGS.getReaderFontId(false);
  isMarkdownFile = txt && Markdown::isMarkdownPath(txt->getPath());
  cachedScreenMargin = SETTINGS.horizontal.screenMargin;
  cachedParagraphAlignment = SETTINGS.horizontal.paragraphAlignment;

  // Calculate viewport dimensions
  renderer.getOrientedViewableTRBL(&cachedOrientedMarginTop, &cachedOrientedMarginRight, &cachedOrientedMarginBottom,
                                   &cachedOrientedMarginLeft);
  cachedOrientedMarginTop += cachedScreenMargin;
  cachedOrientedMarginLeft += cachedScreenMargin;
  cachedOrientedMarginRight += cachedScreenMargin;
  cachedOrientedMarginBottom +=
      std::max(cachedScreenMargin, static_cast<uint8_t>(UITheme::getInstance().getStatusBarHeight()));

  viewportWidth = renderer.getScreenWidth() - cachedOrientedMarginLeft - cachedOrientedMarginRight;
  const int viewportHeight = renderer.getScreenHeight() - cachedOrientedMarginTop - cachedOrientedMarginBottom;
  const int baseLineHeight = renderer.getLineHeight(cachedFontId);
  const int lineHeight =
      std::max(1, static_cast<int>(baseLineHeight * SETTINGS.getReaderLineCompression(false) + 0.5f));

  linesPerPage = viewportHeight / lineHeight;
  if (linesPerPage < 1) linesPerPage = 1;

  LOG_DBG("TRS", "Viewport: %dx%d, lines per page: %d", viewportWidth, viewportHeight, linesPerPage);
  // [BENCH] open cost: page-index load, or build up to the saved page.
  bench::Timer openTimer("TxtReader open");

  // Try to load cached page index first
  if (!loadPageIndexCache()) {
    // 全体は作らず、残りは本文を表示したあと loop() で進める
    startPageIndex();
  }
  // 開いた直後もページめくりと同じ速い更新にする（全面更新は設定のページ数ごと）
  pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();

  // Load saved progress
  loadProgress();

  initialized = true;
}

void TxtReaderActivity::startPageIndex() {
  LOG_DBG("TRS", "Building page index for %zu bytes...", txt->getFileSize());
  pageOffsets.assign(1, 0);
  pageMarks.assign(1, {});
  indexWindow = {};
  indexBuffer = makeUniqueNoThrow<uint8_t[]>(CHUNK_SIZE + 1);
  if (!indexBuffer) LOG_ERR("TRS", "Failed to allocate %zu bytes", CHUNK_SIZE + 1);
  indexComplete = false;
}

// 目次を1ページ分だけ進める。末尾まで終わったら index.bin に保存する。
void TxtReaderActivity::indexNextPage() {
  const size_t fileSize = txt->getFileSize();
  Markdown::PagePos next;
  bool ok = false;
  if (indexBuffer) {
    LayoutEnv env{*this, indexBuffer.get(), 0};
    ok = layoutPage(indexWindow, static_cast<int>(pageOffsets.size()) - 1, env, nullptr, next);
  }
  if (ok && next.offset < fileSize) {
    pageOffsets.push_back(next.offset);
    if (isMarkdownFile) pageMarks.push_back({next.table, next.skip, next.state});
    if (pageOffsets.size() % 20 == 0) vTaskDelay(1);  // 他のタスクに譲る
    return;
  }

  indexComplete = true;
  LOG_DBG("TRS", "Built page index: %zu pages", pageOffsets.size());
  // メモリ不足や読み取り失敗で途切れた目次は残さない（次に開いたときに作り直す）。
  if (fileSize == 0 || indexWindow.data) savePageIndexCache();
  indexWindow = {};
  indexBuffer.reset();
  // 文字幅のテーブルを読書中に載せたままにしない
  if (auto* fcm = renderer.getFontCacheManager()) fcm->clearCache();
}

void TxtReaderActivity::indexUntil(const int page) {
  while (!indexComplete && static_cast<int>(pageOffsets.size()) <= page) indexNextPage();
}

// 目次の作成中は、表示中のページまでの進み具合から全体を見積もる。
int TxtReaderActivity::totalPages() const {
  const int known = static_cast<int>(pageOffsets.size());
  if (indexComplete || currentPageEnd == 0) return known;
  const auto estimated = static_cast<int>(static_cast<uint64_t>(currentPage + 1) * txt->getFileSize() / currentPageEnd);
  return std::max(known, estimated);
}

// 書体が無ければ、描画で実際に使われるもので測る（EpdFontFamily::getFont と同じ順）。
EpdFontFamily::Style TxtReaderActivity::fontStyle(const uint8_t style) const {
  uint8_t wanted = style & Markdown::FONT_MASK;
  const auto& sdFonts = renderer.getSdCardFonts();
  const auto it = sdFonts.find(cachedFontId);
  if (it != sdFonts.end() && !it->second->hasStyle(wanted)) {
    const bool bold = (wanted & Markdown::BOLD) && it->second->hasStyle(EpdFontFamily::BOLD);
    wanted = bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
  }
  return static_cast<EpdFontFamily::Style>(wanted);
}

// offset から読み込む。よく使う文字の幅は、ここでまとめて読んでおくほうが速い。
bool TxtReaderActivity::LayoutEnv::load(const size_t offset, TxtPageLayout::Window& window) {
  window = {};
  const size_t size = std::min(CHUNK_SIZE, reader.txt->getFileSize() - offset);
  if (!reader.txt->readContent(buffer, offset, size)) return false;
  buffer[size] = '\0';

  size_t fontLen = preloadBytes == 0 ? size : std::min(size, preloadBytes);
  while (fontLen < size && fontLen > 0 && (buffer[fontLen] & 0xC0) == 0x80) fontLen--;
  const uint8_t saved = buffer[fontLen];
  buffer[fontLen] = '\0';
  reader.renderer.ensureSdCardFontReady(reader.cachedFontId, reinterpret_cast<const char*>(buffer),
                                        1u << EpdFontFamily::REGULAR);
  buffer[fontLen] = saved;
  window = {buffer, offset, size};
  return true;
}

void TxtReaderActivity::LayoutEnv::prepare(const std::string& text, const uint8_t mask) const {
  uint8_t fontMask = 0;
  for (uint8_t style = 0; style < 4; style++) {
    if (mask & (1u << style)) fontMask |= static_cast<uint8_t>(1u << reader.fontStyle(style));
  }
  reader.renderer.ensureSdCardFontReady(reader.cachedFontId, text.c_str(), fontMask);
}

int TxtReaderActivity::LayoutEnv::measure(const std::string& text, const uint8_t style) const {
  return reader.renderer.getTextAdvanceX(reader.cachedFontId, text.c_str(), reader.fontStyle(style));
}

// 幅に収まる最長の先頭部分のバイト数。text は測定のため一時的に書き換えるが、元に戻す。
size_t TxtReaderActivity::LayoutEnv::fit(std::string& text, const uint8_t style, const int width) const {
  const EpdFontFamily::Style font = reader.fontStyle(style);
  size_t fitBytes = 0;
  if (reader.renderer.fitTextAdvanceX(reader.cachedFontId, text, width, font, fitBytes)) return fitBytes;

  // 内蔵フォントなどはカーニングがあり足し算で測れないので、二分探索する。
  return TxtPageLayout::fitByBinarySearch(
      text, width, [&](const char* part) { return reader.renderer.getTextAdvanceX(reader.cachedFontId, part, font); });
}

bool TxtReaderActivity::layoutPage(TxtPageLayout::Window& window, const int page, LayoutEnv& env,
                                   std::vector<TxtPageLayout::Line>* lines, Markdown::PagePos& next) {
  const TxtPageLayout::Params params{txt->getFileSize(), linesPerPage, viewportWidth};
  if (isMarkdownFile) {
    const PageMark& mark = pageMarks[page];
    const Markdown::PagePos pos{pageOffsets[page], mark.table, mark.skip, mark.state};
    return Markdown::layoutPage(window, tableLayout, pos, params, env, lines, next) && !(next == pos);
  }
  size_t nextOffset = pageOffsets[page];
  const bool ok = TxtPageLayout::layoutPage(window, pageOffsets[page], params, env, lines, nextOffset);
  next.offset = static_cast<uint32_t>(nextOffset);
  return ok && nextOffset > pageOffsets[page];
}

bool TxtReaderActivity::loadCurrentPage() {
  const ChunkBuffer buffer;
  if (!buffer.data) return false;

  const size_t preloadBytes = currentPage + 1 < static_cast<int>(pageOffsets.size())
                                  ? std::max<size_t>(1, pageOffsets[currentPage + 1] - pageOffsets[currentPage])
                                  : TYPICAL_PAGE_BYTES;
  LayoutEnv env{*this, buffer.data, preloadBytes};
  TxtPageLayout::Window window;
  Markdown::PagePos next;
  const bool ok = layoutPage(window, currentPage, env, &currentPageLines, next);
  currentPageEnd = next.offset;
  return ok;
}

void TxtReaderActivity::render(RenderLock&&) {
  if (!txt) {
    return;
  }
  // [BENCH] page load + draw on every exit path.
  bench::Timer renderTimer("TxtReader render");

  // Initialize reader if not done
  if (!initialized) {
    initializeReader();
  }

  if (pageOffsets.empty()) {
    renderer.clearScreen();
    renderer.drawCenteredText(UI_12_FONT_ID, 300, tr(STR_EMPTY_FILE), true, EpdFontFamily::BOLD);
    renderer.displayBuffer();
    return;
  }

  // Bounds check
  if (currentPage < 0) currentPage = 0;
  indexUntil(currentPage);
  if (currentPage >= static_cast<int>(pageOffsets.size())) currentPage = static_cast<int>(pageOffsets.size()) - 1;

  // Load current page content
  loadCurrentPage();

  renderer.clearScreen();
  renderPage();
  // 描画で文字幅のテーブルが破棄されるので、目次の続きは読み直しから始める
  indexWindow = {};

  // Save progress
  saveProgress();
}

void TxtReaderActivity::renderPage() {
  const int baseLineHeight = renderer.getLineHeight(cachedFontId);
  const int lineHeight =
      std::max(1, static_cast<int>(baseLineHeight * SETTINGS.getReaderLineCompression(false) + 0.5f));

  // Render text lines with alignment
  auto renderLines = [&]() {
    int y = cachedOrientedMarginTop;
    for (const auto& line : currentPageLines) {
      int shift = 0;
      if (!line.runs.empty() && line.verticals.empty() && !line.top && !line.bottom) {
        const int space = viewportWidth - (line.runs.back().x + line.runs.back().width);
        // JUSTIFIED は左揃えと同じ扱い（単語間の調整はしない）
        if (cachedParagraphAlignment == CrossPointSettings::CENTER_ALIGN) shift = space / 2;
        if (cachedParagraphAlignment == CrossPointSettings::RIGHT_ALIGN) shift = space;
      }
      for (const auto& run : line.runs) {
        renderer.drawText(cachedFontId, cachedOrientedMarginLeft + run.x + shift, y, run.text.c_str(), true,
                          fontStyle(run.style));
      }
      y += lineHeight;
    }
  };

  // 罫線と、書体で表せない装飾の線。グレーパスでは描き直さない。
  const auto renderRules = [&]() {
    const int left = cachedOrientedMarginLeft;
    int y = cachedOrientedMarginTop;
    for (const auto& line : currentPageLines) {
      if (line.rule) renderer.drawLine(left, y + lineHeight / 2, left + line.ruleWidth, y + lineHeight / 2);
      if (line.top) renderer.drawLine(left, y, left + line.ruleWidth, y);
      if (line.bottom) renderer.drawLine(left, y + lineHeight, left + line.ruleWidth, y + lineHeight);
      for (const int x : line.verticals) renderer.drawLine(left + x, y, left + x, y + lineHeight);
      for (const auto& run : line.runs) {
        const int x = left + run.x;
        if (run.style & Markdown::STRIKE) {
          renderer.drawLine(x, y + baseLineHeight / 2, x + run.width, y + baseLineHeight / 2);
        }
        // 斜体の書体が無いフォントでは、下線で強調を示す
        if ((run.style & Markdown::ITALIC) && !(fontStyle(run.style) & EpdFontFamily::ITALIC)) {
          const int underlineY = y + renderer.getFontAscenderSize(cachedFontId) + 2;
          renderer.drawLine(x, underlineY, x + run.width, underlineY);
        }
      }
      y += lineHeight;
    }
  };

  // Font prewarm: scan pass accumulates text, then prewarm, then real render
  auto* fcm = renderer.getFontCacheManager();
  auto scope = fcm->createPrewarmScope();
  renderLines();  // scan pass — text accumulated, no drawing
  scope.endScanAndPrewarm();

  // BW rendering
  // アンチエイリアスするときだけ、BW パスでグリフのフチまで黒く敷いておく
  // （後段のグレー2パスがその画素を灰色へ持ち上げる）。しないときは 50% しきい値の
  // Sharp のままにする。フチまで黒くすると字画がつぶれて解像感が落ちるため。
  renderer.setGlyphInk(SETTINGS.horizontal.textAntiAliasing ? GfxRenderer::GlyphInk::GrayscaleBase
                                                            : GfxRenderer::GlyphInk::Sharp);
  renderLines();
  renderRules();
  // ステータスバーはグレーパスで描き直さないので常に Sharp で描く
  renderer.setGlyphInk(GfxRenderer::GlyphInk::Sharp);
  renderStatusBar();

  ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh);

  if (SETTINGS.horizontal.textAntiAliasing) {
    ReaderUtils::renderAntiAliased(renderer, [&renderLines]() { renderLines(); });
  }
  // scope destructor clears font cache via FontCacheManager
}

void TxtReaderActivity::renderStatusBar() const {
  const int totalPages = this->totalPages();
  const float progress = totalPages > 0 ? (currentPage + 1) * 100.0f / totalPages : 0;
  std::string title;
  if (SETTINGS.statusBarTitle != CrossPointSettings::STATUS_BAR_TITLE::HIDE_TITLE) {
    title = txt->getTitle();
  }
  GUI.drawStatusBar(renderer, progress, currentPage + 1, totalPages, title);
}

void TxtReaderActivity::saveProgress() const {
  FsFile f;
  if (Storage.openFileForWrite("TRS", txt->getCachePath() + "/progress.bin", f)) {
    // 形式は docs/file-formats.md の progress.bin を参照。末尾の進捗率はホーム画面の表示用
    uint8_t percent = ReadingProgress::PERCENT_UNKNOWN;
    const int totalPages = this->totalPages();
    if (totalPages > 0) {
      const int shown = std::min(currentPage + 1, totalPages);
      percent = static_cast<uint8_t>((static_cast<uint32_t>(shown) * 100) / static_cast<uint32_t>(totalPages));
    }
    uint8_t data[5];
    data[0] = currentPage & 0xFF;
    data[1] = (currentPage >> 8) & 0xFF;
    data[2] = 0;
    data[3] = 0;
    data[4] = percent;
    f.write(data, sizeof(data));
  }
}

void TxtReaderActivity::loadProgress() {
  FsFile f;
  if (Storage.openFileForRead("TRS", txt->getCachePath() + "/progress.bin", f)) {
    uint8_t data[4];
    if (f.read(data, 4) == 4) {
      currentPage = data[0] + (data[1] << 8);
      if (!indexComplete && currentPage >= POPUP_MIN_PAGES) {
        GUI.drawPopup(renderer, tr(STR_INDEXING));
        pagesUntilFullRefresh = 0;  // ポップアップの残像を消す
      }
      indexUntil(currentPage);
      const int knownPages = static_cast<int>(pageOffsets.size());
      if (currentPage >= knownPages) {
        currentPage = knownPages - 1;
      }
      if (currentPage < 0) {
        currentPage = 0;
      }
      LOG_DBG("TRS", "Loaded progress: page %d/%d", currentPage, knownPages);
    }
  }
}

bool TxtReaderActivity::loadPageIndexCache() {
  // Cache file format (using serialization module):
  // - uint32_t: magic "TXTI"
  // - uint8_t: cache version
  // - uint32_t: file size (to validate cache)
  // - int32_t: viewport width
  // - int32_t: lines per page
  // - int32_t: font ID (to invalidate cache on font change)
  // - int32_t: screen margin (to invalidate cache on margin change)
  // - uint8_t: paragraph alignment (to invalidate cache on alignment change)
  // - uint32_t: total pages count
  // - N * uint32_t: page offsets
  // - Markdown only, N * { uint32_t table, uint16_t skip, uint8_t state }: see Markdown::PagePos

  std::string cachePath = txt->getCachePath() + "/index.bin";
  FsFile f;
  if (!Storage.openFileForRead("TRS", cachePath, f)) {
    LOG_DBG("TRS", "No page index cache found");
    return false;
  }

  // Read and validate header using serialization module
  uint32_t magic;
  serialization::readPod(f, magic);
  if (magic != CACHE_MAGIC) {
    LOG_DBG("TRS", "Cache magic mismatch, rebuilding");
    return false;
  }

  uint8_t version;
  serialization::readPod(f, version);
  const uint8_t wantedVersion = isMarkdownFile ? MARKDOWN_CACHE_VERSION : TXT_CACHE_VERSION;
  if (version != wantedVersion) {
    LOG_DBG("TRS", "Cache version mismatch (%d != %d), rebuilding", version, wantedVersion);
    return false;
  }

  uint32_t fileSize;
  serialization::readPod(f, fileSize);
  if (fileSize != txt->getFileSize()) {
    LOG_DBG("TRS", "Cache file size mismatch, rebuilding");
    return false;
  }

  int32_t cachedWidth;
  serialization::readPod(f, cachedWidth);
  if (cachedWidth != viewportWidth) {
    LOG_DBG("TRS", "Cache viewport width mismatch, rebuilding");
    return false;
  }

  int32_t cachedLines;
  serialization::readPod(f, cachedLines);
  if (cachedLines != linesPerPage) {
    LOG_DBG("TRS", "Cache lines per page mismatch, rebuilding");
    return false;
  }

  int32_t fontId;
  serialization::readPod(f, fontId);
  if (fontId != cachedFontId) {
    LOG_DBG("TRS", "Cache font ID mismatch (%d != %d), rebuilding", fontId, cachedFontId);
    return false;
  }

  int32_t margin;
  serialization::readPod(f, margin);
  if (margin != cachedScreenMargin) {
    LOG_DBG("TRS", "Cache screen margin mismatch, rebuilding");
    return false;
  }

  uint8_t alignment;
  serialization::readPod(f, alignment);
  if (alignment != cachedParagraphAlignment) {
    LOG_DBG("TRS", "Cache paragraph alignment mismatch, rebuilding");
    return false;
  }

  uint32_t numPages;
  serialization::readPod(f, numPages);

  // Read page offsets
  pageOffsets.clear();
  pageOffsets.reserve(numPages);

  for (uint32_t i = 0; i < numPages; i++) {
    uint32_t offset;
    serialization::readPod(f, offset);
    pageOffsets.push_back(offset);
  }

  pageMarks.clear();
  if (isMarkdownFile) {
    pageMarks.resize(numPages);
    for (PageMark& mark : pageMarks) {
      serialization::readPod(f, mark.table);
      serialization::readPod(f, mark.skip);
      serialization::readPod(f, mark.state);
    }
  }

  indexComplete = true;
  LOG_DBG("TRS", "Loaded page index cache: %zu pages", pageOffsets.size());
  return true;
}

void TxtReaderActivity::savePageIndexCache() const {
  std::string cachePath = txt->getCachePath() + "/index.bin";
  FsFile f;
  if (!Storage.openFileForWrite("TRS", cachePath, f)) {
    LOG_ERR("TRS", "Failed to save page index cache");
    return;
  }

  // Write header using serialization module
  serialization::writePod(f, CACHE_MAGIC);
  serialization::writePod(f, isMarkdownFile ? MARKDOWN_CACHE_VERSION : TXT_CACHE_VERSION);
  serialization::writePod(f, static_cast<uint32_t>(txt->getFileSize()));
  serialization::writePod(f, static_cast<int32_t>(viewportWidth));
  serialization::writePod(f, static_cast<int32_t>(linesPerPage));
  serialization::writePod(f, static_cast<int32_t>(cachedFontId));
  serialization::writePod(f, static_cast<int32_t>(cachedScreenMargin));
  serialization::writePod(f, cachedParagraphAlignment);
  serialization::writePod(f, static_cast<uint32_t>(pageOffsets.size()));

  // Write page offsets
  for (const uint32_t offset : pageOffsets) {
    serialization::writePod(f, offset);
  }
  for (const PageMark& mark : pageMarks) {
    if (!isMarkdownFile) break;
    serialization::writePod(f, mark.table);
    serialization::writePod(f, mark.skip);
    serialization::writePod(f, mark.state);
  }

  LOG_DBG("TRS", "Saved page index cache: %zu pages", pageOffsets.size());
}
