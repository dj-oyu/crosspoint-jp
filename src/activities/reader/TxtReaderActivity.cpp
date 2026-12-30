#include <Bench.h>

#include "TxtReaderActivity.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <ScratchArena.h>
#include <Serialization.h>
#include <Utf8.h>

#include <algorithm>
#include <cstring>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "MappedInputManager.h"
#include "ReaderUtils.h"
#include "ReadingStatusHelper.h"
#include "RecentBooksStore.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {
constexpr size_t CHUNK_SIZE = 8 * 1024;  // 8KB chunk for reading
// Cache file magic and version
constexpr uint32_t CACHE_MAGIC = 0x54585449;  // "TXTI"
constexpr uint8_t CACHE_VERSION = 4;  // Bump: Markdown display lines          // Increment when cache format changes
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
    return;
  }

  if (prevTriggered && currentPage > 0) {
    currentPage--;
    requestUpdate();
  } else if (nextTriggered) {
    if (currentPage < totalPages - 1) {
      currentPage++;
      requestUpdate();
    } else {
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
  isMarkdownFile = txt && MarkdownLine::isMarkdownPath(txt->getPath());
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
  // [BENCH] open cost: XHTML cache validation/build + page-index load/build.
  bench::Timer openTimer("TxtReader open");

  // Convert .txt/.md to cached XHTML (TxtToHtml, version-tagged) so the
  // converted form is ready for any XHTML renderer; paging itself still reads
  // the raw source so Japanese layout handling is unchanged.
  if (txt) {
    txt->ensureHtmlCache();
  }

  // Try to load cached page index first
  if (!loadPageIndexCache()) {
    // Cache not found, build page index
    buildPageIndex();
    // Save to cache for next time
    savePageIndexCache();
  }

  // Load saved progress
  loadProgress();

  initialized = true;
}

void TxtReaderActivity::buildPageIndex() {
  bench::Timer indexTimer("TxtReader buildPageIndex");
  pageOffsets.clear();
  pageOffsets.push_back(0);  // First page starts at offset 0

  size_t offset = 0;
  const size_t fileSize = txt->getFileSize();

  LOG_DBG("TRS", "Building page index for %zu bytes...", fileSize);

  GUI.drawPopup(renderer, tr(STR_INDEXING));

  while (offset < fileSize) {
    std::vector<DisplayLine> tempLines;
    size_t nextOffset = offset;

    if (!loadPageAtOffset(offset, tempLines, nextOffset)) {
      break;
    }

    if (nextOffset <= offset) {
      // No progress made, avoid infinite loop
      break;
    }

    offset = nextOffset;
    if (offset < fileSize) {
      pageOffsets.push_back(offset);
    }

    // Yield to other tasks periodically
    if (pageOffsets.size() % 20 == 0) {
      vTaskDelay(1);
    }
  }

  totalPages = pageOffsets.size();
  LOG_DBG("TRS", "Built page index: %d pages", totalPages);
}

bool TxtReaderActivity::loadPageAtOffset(size_t offset, std::vector<DisplayLine>& outLines, size_t& nextOffset) {
  outLines.clear();
  const size_t fileSize = txt->getFileSize();

  if (offset >= fileSize) {
    return false;
  }

  // Read a chunk from file. The Scope rewinds the scratch arena (chunk
  // buffer + prefix scratch + arena-backed `boundaries`) on every return.
  ScratchArena::Scope scope(globalScratchArena());
  size_t chunkSize = std::min(CHUNK_SIZE, fileSize - offset);
  uint8_t* buffer = globalScratchArena().isInitialized()
                         ? static_cast<uint8_t*>(globalScratchArena().alloc(chunkSize + 1))
                         : nullptr;
  const bool bufferFromArena = buffer != nullptr;
  if (!buffer) {
    buffer = static_cast<uint8_t*>(malloc(chunkSize + 1));
    if (!buffer) {
      LOG_ERR("TRS", "Failed to allocate %zu bytes", chunkSize);
      return false;
    }
  }

  // Reusable scratch for NUL-terminating line prefixes in the binary
  // search below (avoids line.substr() heap copies on every probe).
  char* prefixScratch = globalScratchArena().allocArray<char>(chunkSize + 1);
  const bool scratchFromArena = prefixScratch != nullptr;
  if (!prefixScratch) {
    prefixScratch = static_cast<char*>(malloc(chunkSize + 1));
  }

  if (!txt->readContent(buffer, offset, chunkSize)) {
    if (!bufferFromArena) {
      free(buffer);
    }
    if (!scratchFromArena) {
      free(prefixScratch);
    }
    return false;
  }
  buffer[chunkSize] = '\0';
  isMarkdownFile = txt && MarkdownLine::isMarkdownPath(txt->getPath());
  if (isMarkdownFile) {
    markdownProcessor.reset();
  }
  const uint8_t fontStyleMask = isMarkdownFile
                                    ? static_cast<uint8_t>((1u << EpdFontFamily::REGULAR) | (1u << EpdFontFamily::BOLD))
                                    : static_cast<uint8_t>(1u << EpdFontFamily::REGULAR);
  renderer.ensureSdCardFontReady(cachedFontId, reinterpret_cast<const char*>(buffer), fontStyleMask);

  // Parse lines from buffer
  size_t pos = 0;

  while (pos < chunkSize && static_cast<int>(outLines.size()) < linesPerPage) {
    // Find end of line
    size_t lineEnd = pos;
    while (lineEnd < chunkSize && buffer[lineEnd] != '\n') {
      lineEnd++;
    }

    // Check if we have a complete line
    bool lineComplete = (lineEnd < chunkSize) || (offset + lineEnd >= fileSize);

    if (!lineComplete && static_cast<int>(outLines.size()) > 0) {
      // Incomplete line and we already have some lines, stop here
      break;
    }

    // Calculate the actual length of line content in the buffer (excluding newline)
    size_t lineContentLen = lineEnd - pos;

    // Check for carriage return
    bool hasCR = (lineContentLen > 0 && buffer[pos + lineContentLen - 1] == '\r');
    size_t displayLen = hasCR ? lineContentLen - 1 : lineContentLen;

    // Extract line content for display (without CR/LF)
    std::string line(reinterpret_cast<char*>(buffer + pos), displayLen);
    EpdFontFamily::Style lineStyle = EpdFontFamily::REGULAR;
    int lineIndentPx = 0;
    if (isMarkdownFile) {
      auto transformed = markdownProcessor.process(line);
      if (transformed.skip) {
        pos = lineEnd + 1;
        continue;
      }
      line = std::move(transformed.text);
      lineStyle = transformed.style == MarkdownLine::Style::Bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      lineIndentPx = transformed.indentPx;
    }
    const int effectiveWidth = std::max(1, viewportWidth - lineIndentPx);

    // Track position within this source line (in bytes from pos)
    size_t lineBytePos = 0;

    // Emit at least one visual line for each source line (including blank lines),
    // then continue with wrapping when needed.
    do {
      if (line.empty()) {
        outLines.push_back(DisplayLine{line, lineStyle, lineIndentPx});
        break;
      }

      int lineWidth = renderer.getTextAdvanceX(cachedFontId, line.c_str(), lineStyle);

      if (lineWidth <= effectiveWidth) {
        outLines.push_back(DisplayLine{line, lineStyle, lineIndentPx});
        lineBytePos = displayLen;  // Consumed entire display content
        line.clear();
        break;
      }

      // Find break point via binary search over UTF-8 codepoint boundaries
      // (O(log N) getTextWidth calls instead of the previous O(N^2) scan).
      std::vector<size_t, ArenaAllocator<size_t>> boundaries(
          ArenaAllocator<size_t>(globalScratchArena().isInitialized() ? &globalScratchArena() : nullptr));
      boundaries.reserve(line.size());
      for (size_t i = 0; i < line.size();) {
        const auto lead = static_cast<unsigned char>(line[i]);
        size_t len = 1;
        if (lead >= 0xC2 && lead <= 0xDF) {
          len = 2;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
          len = 3;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
          len = 4;
        }
        bool valid = true;
        for (size_t k = 1; k < len; ++k) {
          if (i + k >= line.size() || (static_cast<unsigned char>(line[i + k]) & 0xC0) != 0x80) {
            valid = false;
            break;
          }
        }
        if (!valid) len = 1;
        i += len;
        boundaries.push_back(i);
      }

      // Largest prefix that fits; fall back to at least one codepoint.
      size_t breakPos = boundaries.empty() ? 1 : boundaries.front();
      if (!boundaries.empty()) {
        size_t best = 0;
        size_t lo = 0;
        size_t hi = boundaries.size() - 1;
        while (lo <= hi) {
          const size_t mid = lo + (hi - lo) / 2;
          if (prefixScratch) {
            std::memcpy(prefixScratch, line.data(), boundaries[mid]);
            prefixScratch[boundaries[mid]] = '\0';
          }
          if (renderer.getTextAdvanceX(cachedFontId, prefixScratch ? prefixScratch : line.substr(0, boundaries[mid]).c_str(),
                                        lineStyle) <= effectiveWidth) {
            best = mid;
            if (mid == boundaries.size() - 1) break;
            lo = mid + 1;
          } else {
            if (mid == 0) break;
            hi = mid - 1;
          }
        }
        breakPos = boundaries[best];
      }

      // Preserve English word wrap: if the break lands mid-word (ASCII
      // printable on both sides), back up to the last space in the prefix.
      if (breakPos < line.size() && breakPos > 0) {
        const auto nextChar = static_cast<unsigned char>(line[breakPos]);
        const auto prevChar = static_cast<unsigned char>(line[breakPos - 1]);
        if (nextChar > 0x20 && nextChar < 0x7F && prevChar > 0x20 && prevChar < 0x7F) {
          const size_t spacePos = line.rfind(' ', breakPos - 1);
          if (spacePos != std::string::npos && spacePos > 0) {
            breakPos = spacePos;
          }
        }
      }

      if (breakPos == 0) {
        breakPos = 1;
      }

      outLines.push_back(DisplayLine{line.substr(0, breakPos), lineStyle, lineIndentPx});

      // Skip space at break point
      size_t skipChars = breakPos;
      if (breakPos < line.length() && line[breakPos] == ' ') {
        skipChars++;
      }
      lineBytePos += skipChars;
      line = line.substr(skipChars);
    } while (!line.empty() && static_cast<int>(outLines.size()) < linesPerPage);

    // Determine how much of the source buffer we consumed
    if (line.empty()) {
      // Fully consumed this source line, move past the newline
      pos = lineEnd + 1;
    } else {
      // Partially consumed - page is full mid-line
      // Move pos to where we stopped in the line (NOT past the line)
      pos = pos + lineBytePos;
      break;
    }
  }

  // Ensure we make progress even if calculations go wrong
  if (pos == 0 && !outLines.empty()) {
    // Fallback: at minimum, consume something to avoid infinite loop
    pos = 1;
  }

  nextOffset = offset + pos;

  // Make sure we don't go past the file
  if (nextOffset > fileSize) {
    nextOffset = fileSize;
  }

  if (!bufferFromArena) {
    free(buffer);
  }
  if (!scratchFromArena) {
    free(prefixScratch);
  }

  return !outLines.empty();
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
  if (currentPage >= totalPages) currentPage = totalPages - 1;

  // Load current page content
  size_t offset = pageOffsets[currentPage];
  size_t nextOffset;
  currentPageLines.clear();
  loadPageAtOffset(offset, currentPageLines, nextOffset);

  renderer.clearScreen();
  renderPage();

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
      if (!line.text.empty()) {
        int x = cachedOrientedMarginLeft + line.indentPx;
        const int contentWidth = std::max(1, viewportWidth - line.indentPx);

        // Apply text alignment
        switch (cachedParagraphAlignment) {
          case CrossPointSettings::LEFT_ALIGN:
          default:
            // x already set to left margin (+ indent)
            break;
          case CrossPointSettings::CENTER_ALIGN: {
            int textWidth = renderer.getTextWidth(cachedFontId, line.text.c_str(), line.style);
            x = cachedOrientedMarginLeft + line.indentPx + (contentWidth - textWidth) / 2;
            break;
          }
          case CrossPointSettings::RIGHT_ALIGN: {
            int textWidth = renderer.getTextWidth(cachedFontId, line.text.c_str(), line.style);
            x = cachedOrientedMarginLeft + line.indentPx + contentWidth - textWidth;
            break;
          }
          case CrossPointSettings::JUSTIFIED:
            // For plain text, justified is treated as left-aligned
            // (true justification would require word spacing adjustments)
            break;
        }

        renderer.drawText(cachedFontId, x, y, line.text.c_str(), true, line.style);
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
      if (currentPage >= totalPages) {
        currentPage = totalPages - 1;
      }
      if (currentPage < 0) {
        currentPage = 0;
      }
      LOG_DBG("TRS", "Loaded progress: page %d/%d", currentPage, totalPages);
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
  if (version != CACHE_VERSION) {
    LOG_DBG("TRS", "Cache version mismatch (%d != %d), rebuilding", version, CACHE_VERSION);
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

  totalPages = pageOffsets.size();
  LOG_DBG("TRS", "Loaded page index cache: %d pages", totalPages);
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
  serialization::writePod(f, CACHE_VERSION);
  serialization::writePod(f, static_cast<uint32_t>(txt->getFileSize()));
  serialization::writePod(f, static_cast<int32_t>(viewportWidth));
  serialization::writePod(f, static_cast<int32_t>(linesPerPage));
  serialization::writePod(f, static_cast<int32_t>(cachedFontId));
  serialization::writePod(f, static_cast<int32_t>(cachedScreenMargin));
  serialization::writePod(f, cachedParagraphAlignment);
  serialization::writePod(f, static_cast<uint32_t>(pageOffsets.size()));

  // Write page offsets
  for (size_t offset : pageOffsets) {
    serialization::writePod(f, static_cast<uint32_t>(offset));
  }

  LOG_DBG("TRS", "Saved page index cache: %d pages", totalPages);
}
