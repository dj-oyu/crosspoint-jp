#pragma once

#include <EpdFontFamily.h>
#include <MarkdownPageLayout.h>
#include <Txt.h>

#include <memory>
#include <vector>

#include "CrossPointSettings.h"
#include "activities/Activity.h"

class TxtReaderActivity final : public Activity {
  std::unique_ptr<Txt> txt;

  int currentPage = 0;
  int pagesUntilFullRefresh = 0;

  // Streaming text reader - stores file offsets for each page
  std::vector<uint32_t> pageOffsets;  // File offset for start of each page
  // Markdown だけ、ページ先頭の残りの情報（Markdown::PagePos を参照）。pageOffsets と同じ数。
  struct PageMark {
    uint32_t table = Markdown::NO_TABLE;
    uint16_t skip = 0;
    uint8_t state = 0;
  };
  std::vector<PageMark> pageMarks;
  Markdown::TableLayout tableLayout;  // 直前に組んだ表の列幅
  // 目次は本文の表示後に loop() で少しずつ作る。indexComplete になるまで pageOffsets は途中まで。
  bool indexComplete = false;
  std::unique_ptr<uint8_t[]> indexBuffer;
  TxtPageLayout::Window indexWindow;
  size_t currentPageEnd = 0;  // 表示中のページの終わり（ファイル内の位置）
  std::vector<TxtPageLayout::Line> currentPageLines;
  bool isMarkdownFile = false;
  int linesPerPage = 0;
  int viewportWidth = 0;
  bool initialized = false;

  // Cached settings for cache validation (different fonts/margins require re-indexing)
  int cachedFontId = 0;
  uint8_t cachedScreenMargin = 0;
  uint8_t cachedParagraphAlignment = CrossPointSettings::LEFT_ALIGN;
  int cachedOrientedMarginTop = 0;
  int cachedOrientedMarginRight = 0;
  int cachedOrientedMarginBottom = 0;
  int cachedOrientedMarginLeft = 0;

  void renderPage();
  void renderStatusBar() const;

  void initializeReader();
  // ページ分割から使う、ファイルの読み込みと文字幅の測定（TxtPageLayout.h の Env）。
  struct LayoutEnv {
    const TxtReaderActivity& reader;
    uint8_t* buffer;
    size_t preloadBytes;  // 読み込み時に文字幅をまとめて準備する量。0 なら全体

    bool load(size_t offset, TxtPageLayout::Window& window);
    void prepare(const std::string& text, uint8_t mask) const;
    size_t fit(std::string& text, uint8_t style, int width) const;
    int measure(const std::string& text, uint8_t style) const;
  };
  EpdFontFamily::Style fontStyle(uint8_t style) const;
  bool layoutPage(TxtPageLayout::Window& window, int page, LayoutEnv& env, std::vector<TxtPageLayout::Line>* lines,
                  Markdown::PagePos& next);
  bool loadCurrentPage();
  void startPageIndex();
  void indexNextPage();
  void indexUntil(int page);
  int totalPages() const;
  bool loadPageIndexCache();
  void savePageIndexCache() const;
  void saveProgress() const;
  void loadProgress();

 public:
  explicit TxtReaderActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::unique_ptr<Txt> txt)
      : Activity("TxtReader", renderer, mappedInput), txt(std::move(txt)) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool isReaderActivity() const override { return true; }
  bool supportsLandscape() const override { return true; }
  // 目次の作成中は待ち時間と省電力クロックを挟まない
  bool skipLoopDelay() override { return initialized && !indexComplete; }
};
