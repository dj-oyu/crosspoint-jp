#include "BookFileHelper.h"

#include <Epub.h>
#include <FileNameOrder.h>
#include <FsHelpers.h>
#include <HalStorage.h>
#include <Logging.h>

#include <utility>

#include "CrossPointSettings.h"

namespace {

// EPUB のみキャッシュを持つ。パスのハッシュで引くので、移動・削除の前に消す。
void clearEpubCache(const std::string& fullPath) {
  if (FsHelpers::hasEpubExtension(fullPath)) {
    Epub(fullPath, "/.crosspoint").clearCache();
    LOG_DBG("BookFile", "Cleared metadata cache for: %s", fullPath.c_str());
  }
}

bool removeEntry(const std::string& path, bool isDirectory) {
  return isDirectory ? Storage.removeDir(path.c_str()) : Storage.remove(path.c_str());
}

}  // namespace

namespace BookFileHelper {

bool archive(const std::string& fullPath, bool isDirectory) {
  const size_t slash = fullPath.find_last_of('/');
  const std::string filename = slash == std::string::npos ? fullPath : fullPath.substr(slash + 1);
  if (filename.empty()) {
    LOG_ERR("BookFile", "Cannot archive path without a name: %s", fullPath.c_str());
    return false;
  }
  const std::string destPath = std::string(ARCHIVE_DIR) + "/" + filename;
  Storage.mkdir(ARCHIVE_DIR);
  // 同名が存在する場合は先に削除する（rename は上書きしない）
  if (Storage.exists(destPath.c_str())) {
    removeEntry(destPath, isDirectory);
  }
  if (!isDirectory) clearEpubCache(fullPath);
  if (!Storage.rename(fullPath.c_str(), destPath.c_str())) {
    LOG_ERR("BookFile", "Failed to archive: %s", fullPath.c_str());
    return false;
  }
  LOG_DBG("BookFile", "Archived to: %s", destPath.c_str());
  return true;
}

bool remove(const std::string& fullPath, bool isDirectory) {
  LOG_DBG("BookFile", "Attempting to delete: %s", fullPath.c_str());
  if (!isDirectory) clearEpubCache(fullPath);
  if (!removeEntry(fullPath, isDirectory)) {
    LOG_ERR("BookFile", "Failed to delete file: %s", fullPath.c_str());
    return false;
  }
  LOG_DBG("BookFile", "Deleted successfully");
  return true;
}

std::string findNextInFolder(const std::string& fullPath) {
  const size_t slash = fullPath.find_last_of('/');
  if (slash == std::string::npos) return "";
  const std::string current = fullPath.substr(slash + 1);

  auto dir = Storage.open(slash == 0 ? "/" : fullPath.substr(0, slash).c_str());
  if (!dir || !dir.isDirectory()) return "";

  // 一覧を溜めずに、current より後ろで最小の名前だけを覚える
  std::string next;
  char name[500];
  dir.rewindDirectory();
  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (file.isDirectory()) continue;
    file.getName(name, sizeof(name));
    if (!SETTINGS.showHiddenFiles && name[0] == '.') continue;
    std::string candidate(name);
    if (!FsHelpers::hasEpubExtension(candidate) && !FsHelpers::hasXtcExtension(candidate) &&
        !FsHelpers::hasTxtExtension(candidate) && !FsHelpers::hasMarkdownExtension(candidate)) {
      continue;
    }
    if (!FsHelpers::fileNameLess(current, candidate)) continue;
    if (next.empty() || FsHelpers::fileNameLess(candidate, next)) next = std::move(candidate);
  }
  return next.empty() ? "" : fullPath.substr(0, slash + 1) + next;
}

}  // namespace BookFileHelper
