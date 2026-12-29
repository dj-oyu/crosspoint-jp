#include "Txt.h"

#include <cstdlib>

#include <Bench.h>
#include <FsHelpers.h>
#include <JpegToBmpConverter.h>
#include <Logging.h>
#include <TxtToHtml.h>

Txt::Txt(std::string path, std::string cacheBasePath)
    : filepath(std::move(path)), cacheBasePath(std::move(cacheBasePath)) {
  // Generate cache path from file path hash
  const size_t hash = FsHelpers::pathHash(filepath);
  cachePath = this->cacheBasePath + "/txt_" + std::to_string(hash);
}

bool Txt::load() {
  if (loaded) {
    return true;
  }

  if (!Storage.exists(filepath.c_str())) {
    LOG_ERR("TXT", "File does not exist: %s", filepath.c_str());
    return false;
  }

  FsFile file;
  if (!Storage.openFileForRead("TXT", filepath, file)) {
    LOG_ERR("TXT", "Failed to open file: %s", filepath.c_str());
    return false;
  }

  fileSize = file.size();
  file.close();

  loaded = true;
  LOG_DBG("TXT", "Loaded TXT file: %s (%zu bytes)", filepath.c_str(), fileSize);
  return true;
}

std::string Txt::getTitle() const {
  // Extract filename without path and extension
  size_t lastSlash = filepath.find_last_of('/');
  std::string filename = (lastSlash != std::string::npos) ? filepath.substr(lastSlash + 1) : filepath;

  // Remove .txt / .md extension
  if (FsHelpers::hasTxtExtension(filename) || FsHelpers::hasMarkdownExtension(filename)) {
    filename = filename.substr(0, filename.length() - 4);
  }

  return filename;
}

namespace {
int readIntoBuffer(void* ctx, uint8_t* buf, size_t size) { return static_cast<FsFile*>(ctx)->read(buf, size); }
}  // namespace

bool Txt::ensureHtmlCache() {
  if (!loaded) {
    return false;
  }
  setupCacheDir();
  const std::string htmlPath = getHtmlCachePath();
  const std::string metaPath = htmlPath + ".meta";
  const std::string tag = TxtToHtml::cacheVersionTag(filepath);

  auto cacheIsValid = [&]() {
    if (!Storage.exists(htmlPath.c_str()) || !Storage.exists(metaPath.c_str())) {
      return false;
    }
    FsFile meta;
    if (!Storage.openFileForRead("TXT", metaPath, meta)) {
      return false;
    }
    char metaBuf[32]{};
    // FsFile::read returns int (Arduino/SdFat), not size_t.
    const int n = meta.read(metaBuf, static_cast<int>(sizeof(metaBuf) - 1));
    meta.close();
    if (n <= 0) {
      return false;
    }
    metaBuf[n] = '\0';
    if (std::strtoull(metaBuf, nullptr, 10) != fileSize) {
      return false;  // Source changed since the cache was built.
    }
    FsFile cache;
    if (!Storage.openFileForRead("TXT", htmlPath, cache)) {
      return false;
    }
    // The version tag is the first comment of the XHTML, right after the
    // <?xml ...?> prolog.
    std::string head(256, '\0');
    const int headRead = cache.read(head.data(), head.size());
    cache.close();
    if (headRead <= 0) {
      return false;
    }
    head.resize(static_cast<size_t>(headRead));
    return head.find(tag) != std::string::npos;
  };

  bool valid = false;
  {
    bench::Timer timer("Txt html cache validate");
    valid = cacheIsValid();
  }
  if (valid) {
    return true;
  }
  Storage.remove(htmlPath.c_str());
  Storage.remove(metaPath.c_str());

  FsFile src, dst;
  if (!Storage.openFileForRead("TXT", filepath, src)) {
    LOG_ERR("TXT", "Failed to open source for XHTML conversion: %s", filepath.c_str());
    return false;
  }
  if (!Storage.openFileForWrite("TXT", htmlPath, dst)) {
    src.close();
    return false;
  }
  bool ok = false;
  {
    bench::Timer timer("TxtToHtml convert");
    ok = TxtToHtml::stream(filepath, &src, &readIntoBuffer, dst);
  }
  src.close();
  dst.close();
  if (!ok) {
    LOG_ERR("TXT", "TxtToHtml conversion failed: %s", filepath.c_str());
    Storage.remove(htmlPath.c_str());
    return false;
  }
  FsFile meta;
  if (!Storage.openFileForWrite("TXT", metaPath, meta)) {
    return false;
  }
  meta.printf("%zu\n", fileSize);
  meta.close();
  LOG_DBG("TXT", "Cached XHTML for %s (%zu bytes)", filepath.c_str(), fileSize);
  return true;
}

void Txt::setupCacheDir() const {
  if (!Storage.exists(cacheBasePath.c_str())) {
    Storage.mkdir(cacheBasePath.c_str());
  }
  if (!Storage.exists(cachePath.c_str())) {
    Storage.mkdir(cachePath.c_str());
  }
}

std::string Txt::findCoverImage() const {
  // Get the folder containing the txt file
  size_t lastSlash = filepath.find_last_of('/');
  std::string folder = (lastSlash != std::string::npos) ? filepath.substr(0, lastSlash) : "";
  if (folder.empty()) {
    folder = "/";
  }

  // Get the base filename without extension (e.g., "mybook" from "/books/mybook.txt")
  std::string baseName = getTitle();

  // Image extensions to try
  const char* extensions[] = {".bmp", ".jpg", ".jpeg", ".png", ".BMP", ".JPG", ".JPEG", ".PNG"};

  // First priority: look for image with same name as txt file (e.g., mybook.jpg)
  for (const auto& ext : extensions) {
    std::string coverPath = folder + "/" + baseName + ext;
    if (Storage.exists(coverPath.c_str())) {
      LOG_DBG("TXT", "Found matching cover image: %s", coverPath.c_str());
      return coverPath;
    }
  }

  // Fallback: look for cover image files
  const char* coverNames[] = {"cover", "Cover", "COVER"};
  for (const auto& name : coverNames) {
    for (const auto& ext : extensions) {
      std::string coverPath = folder + "/" + std::string(name) + ext;
      if (Storage.exists(coverPath.c_str())) {
        LOG_DBG("TXT", "Found fallback cover image: %s", coverPath.c_str());
        return coverPath;
      }
    }
  }

  return "";
}

std::string Txt::getCoverBmpPath() const { return cachePath + "/cover.bmp"; }

bool Txt::generateCoverBmp() const {
  // Already generated, return true
  if (Storage.exists(getCoverBmpPath().c_str())) {
    return true;
  }

  std::string coverImagePath = findCoverImage();
  if (coverImagePath.empty()) {
    LOG_DBG("TXT", "No cover image found for TXT file");
    return false;
  }

  // Setup cache directory
  setupCacheDir();

  if (FsHelpers::hasBmpExtension(coverImagePath)) {
    // Copy BMP file to cache
    LOG_DBG("TXT", "Copying BMP cover image to cache");
    FsFile src, dst;
    if (!Storage.openFileForRead("TXT", coverImagePath, src)) {
      return false;
    }
    if (!Storage.openFileForWrite("TXT", getCoverBmpPath(), dst)) {
      return false;
    }
    uint8_t buffer[1024];
    while (src.available()) {
      size_t bytesRead = src.read(buffer, sizeof(buffer));
      dst.write(buffer, bytesRead);
    }
    LOG_DBG("TXT", "Copied BMP cover to cache");
    return true;
  } else if (FsHelpers::hasJpgExtension(coverImagePath)) {
    // Convert JPG/JPEG to BMP (same approach as Epub)
    LOG_DBG("TXT", "Generating BMP from JPG cover image");
    FsFile coverJpg, coverBmp;
    if (!Storage.openFileForRead("TXT", coverImagePath, coverJpg)) {
      return false;
    }
    if (!Storage.openFileForWrite("TXT", getCoverBmpPath(), coverBmp)) {
      return false;
    }
    const bool success = JpegToBmpConverter::jpegFileToBmpStream(coverJpg, coverBmp);

    if (!success) {
      LOG_ERR("TXT", "Failed to generate BMP from JPG cover image");
      Storage.remove(getCoverBmpPath().c_str());
    } else {
      LOG_DBG("TXT", "Generated BMP from JPG cover image");
    }
    return success;
  }

  // PNG files are not supported (would need a PNG decoder)
  LOG_ERR("TXT", "Cover image format not supported (only BMP/JPG/JPEG)");
  return false;
}

bool Txt::readContent(uint8_t* buffer, size_t offset, size_t length) const {
  if (!loaded) {
    return false;
  }

  FsFile file;
  if (!Storage.openFileForRead("TXT", filepath, file)) {
    return false;
  }

  if (!file.seek(offset)) {
    return false;
  }

  size_t bytesRead = file.read(buffer, length);
  return bytesRead > 0;
}
