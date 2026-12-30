#include "CrossPointWebServer.h"

#include <ArduinoJson.h>
#include <HalSys.h>
#include <Epub.h>
#include <FontManager.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <Logging.h>
#include <BufferedWriter.h>
#include <Memory.h>
#include <ScratchArena.h>
#include <EspWifi.h>
#include <esp_task_wdt.h>
#include <esp_err.h>
#include <esp_http_server.h>
#include <freertos/semphr.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <limits>
#include <cstring>
#include <map>

#include "CrossPointSettings.h"
#include "WsUploadProtocol.h"
#include "EmptyDirCleanup.h"
#include "FontInstaller.h"
#include "SdCardFontGlobals.h"
#include "SettingsList.h"
#include "WebDAVHandler.h"
#include "WifiCredentialStore.h"
#include "html/FilesPageHtml.generated.h"
#include "html/FontsPageHtml.generated.h"
#include "html/HomePageHtml.generated.h"
#include "html/SettingsPageHtml.generated.h"
#include "html/SleepPageHtml.generated.h"
#include "html/css/filesCss.generated.h"
#include "html/js/aozoraWasm.generated.h"
#include "html/js/aozora_epubJs.generated.h"
#include "html/js/filesJs.generated.h"
#include "html/js/jszip_minJs.generated.h"

extern GfxRenderer renderer;

namespace {
// Folders/files to hide from the web interface file browser
// Note: Items starting with "." are automatically hidden
const char* HIDDEN_ITEMS[] = {"System Volume Information", "XTCache"};
constexpr size_t HIDDEN_ITEMS_COUNT = sizeof(HIDDEN_ITEMS) / sizeof(HIDDEN_ITEMS[0]);
constexpr uint16_t UDP_PORTS[] = {54982, 48123, 39001, 44044, 59678};
constexpr uint16_t LOCAL_UDP_PORT = 8134;

// Static pointer for httpd WS callbacks (user_ctx also carries it)
CrossPointWebServer* wsInstance = nullptr;

// WebSocket upload state
FsFile wsUploadFile;
String wsUploadFileName;
String wsUploadPath;
size_t wsUploadSize = 0;
size_t wsUploadReceived = 0;
unsigned long wsUploadStartTime = 0;
bool wsUploadInProgress = false;
int wsUploadClientFd = -1;  // -1 = no active upload client
SemaphoreHandle_t arenaMutex = nullptr;
size_t wsLastProgressSent = 0;
String wsLastCompleteName;
size_t wsLastCompleteSize = 0;
unsigned long wsLastCompleteAt = 0;

void takeArenaMutex() { if (arenaMutex) xSemaphoreTake(arenaMutex, portMAX_DELAY); }
void giveArenaMutex() { if (arenaMutex) xSemaphoreGive(arenaMutex); }

// 32 KB SD upload write-coalescing buffers, borrowed from the 48 KB
// frameBuffer0-backed globalScratchArena() while SERVER_RUNNING. The
// remaining ~15 KB stays available for handleGetSettings() (its
// ScratchArena::Scope rewinds its own 2 KB allocation on top of the
// upload buffer cleanly). Both writers are released (reset + rewind)
// on completion / abort / stop() so the arena is never left with an
// un-rewound mark.
constexpr size_t UPLOAD_ARENA_BUFFER_SIZE = 32768;
constexpr size_t kNoArenaMark = std::numeric_limits<size_t>::max();
BufferedFileWriter wsUploadWriter;
BufferedFileWriter httpUploadWriter;
size_t wsArenaMark = kNoArenaMark;
size_t httpArenaMark = kNoArenaMark;

bool acquireUploadArenaBuffer(BufferedFileWriter& writer, size_t& mark, bool requireEmpty) {
  takeArenaMutex();
  mark = globalScratchArena().mark();
  if (!globalScratchArena().isInitialized() ||
      (requireEmpty && globalScratchArena().used() != 0) ||
      globalScratchArena().remaining() < UPLOAD_ARENA_BUFFER_SIZE) {
    mark = kNoArenaMark;
    writer.reset();
    giveArenaMutex();
    return false;
  }
  uint8_t* ptr = static_cast<uint8_t*>(globalScratchArena().alloc(UPLOAD_ARENA_BUFFER_SIZE, 1));
  if (!ptr) {
    mark = kNoArenaMark;
    writer.reset();
    giveArenaMutex();
    return false;
  }
  writer.attach(ptr, UPLOAD_ARENA_BUFFER_SIZE);
  giveArenaMutex();
  return true;
}

void releaseUploadArenaBuffer(BufferedFileWriter& writer, size_t& mark) {
  takeArenaMutex();
  writer.reset();
  if (mark != kNoArenaMark) {
    globalScratchArena().rewind(mark);
    mark = kNoArenaMark;
  }
  giveArenaMutex();
}

// Helper function to clear epub cache after upload
void clearEpubCacheIfNeeded(const String& filePath) {
  // Only clear cache for .epub files
  if (FsHelpers::hasEpubExtension(filePath)) {
    Epub(filePath.c_str(), "/.crosspoint").clearCache();
    LOG_DBG("WEB", "Cleared epub cache for: %s", filePath.c_str());
  }
}

String normalizeWebPath(const String& inputPath) {
  if (inputPath.isEmpty() || inputPath == "/") {
    return "/";
  }
  std::string normalized = FsHelpers::normalisePath(inputPath.c_str());
  String result = normalized.c_str();
  if (result.isEmpty()) {
    return "/";
  }
  if (!result.startsWith("/")) {
    result = "/" + result;
  }
  if (result.length() > 1 && result.endsWith("/")) {
    result = result.substring(0, result.length() - 1);
  }
  return result;
}

bool isProtectedItemName(const char* name) {
  if (name == nullptr || name[0] == '\0') {
    return false;
  }
  if (name[0] == '.') {
    return true;
  }
  for (size_t i = 0; i < HIDDEN_ITEMS_COUNT; i++) {
    if (strcmp(name, HIDDEN_ITEMS[i]) == 0) {
      return true;
    }
  }
  return false;
}

bool isProtectedItemName(const String& name) { return isProtectedItemName(name.c_str()); }

bool endsWithIgnoreCase(const char* value, const char* suffix) {
  if (value == nullptr || suffix == nullptr) {
    return false;
  }

  const size_t valueLen = strlen(value);
  const size_t suffixLen = strlen(suffix);
  if (suffixLen > valueLen) {
    return false;
  }

  const char* start = value + (valueLen - suffixLen);
  for (size_t i = 0; i < suffixLen; i++) {
    const unsigned char left = static_cast<unsigned char>(start[i]);
    const unsigned char right = static_cast<unsigned char>(suffix[i]);
    if (std::tolower(left) != std::tolower(right)) {
      return false;
    }
  }

  return true;
}

size_t appendEscapedJsonString(char* output, const size_t outputSize, const char* input) {
  if (output == nullptr || outputSize == 0) {
    return 0;
  }

  size_t outPos = 0;
  const char* src = input == nullptr ? "" : input;

  while (*src != '\0') {
    const unsigned char c = static_cast<unsigned char>(*src);
    const char* replacement = nullptr;

    switch (c) {
      case '"':
        replacement = "\\\"";
        break;
      case '\\':
        replacement = "\\\\";
        break;
      case '\b':
        replacement = "\\b";
        break;
      case '\f':
        replacement = "\\f";
        break;
      case '\n':
        replacement = "\\n";
        break;
      case '\r':
        replacement = "\\r";
        break;
      case '\t':
        replacement = "\\t";
        break;
      default:
        break;
    }

    if (replacement != nullptr) {
      const size_t replacementLen = strlen(replacement);
      if (outPos + replacementLen >= outputSize) {
        output[0] = '\0';
        return 0;
      }
      memcpy(output + outPos, replacement, replacementLen);
      outPos += replacementLen;
    } else if (c < 0x20) {
      if (outPos + 6 >= outputSize) {
        output[0] = '\0';
        return 0;
      }
      const int written = snprintf(output + outPos, outputSize - outPos, "\\u%04x", c);
      if (written != 6) {
        output[0] = '\0';
        return 0;
      }
      outPos += 6;
    } else {
      if (outPos + 1 >= outputSize) {
        output[0] = '\0';
        return 0;
      }
      output[outPos++] = static_cast<char>(c);
    }
    src++;
  }

  output[outPos] = '\0';
  return outPos;
}

bool isReaderFontFamilySetting(const SettingInfo& s) { return s.key != nullptr && strcmp(s.key, "fontFamily") == 0; }

bool isUiFontFamilyKey(const char* key) { return key != nullptr && strcmp(key, "uiFontFamily") == 0; }

bool isLanguageSettingKey(const char* key) { return key != nullptr && strcmp(key, "language") == 0; }
}  // namespace

// File listing page template - now using generated headers:
// - HomePageHtml (from html/HomePage.html)
// - FilesPageHeaderHtml (from html/FilesPageHeader.html)
// - FilesPageFooterHtml (from html/FilesPageFooter.html)
template <typename T, void (T::*M)()>
static void bindRoute(void* ctx) {
  auto* self = static_cast<T*>(ctx);
  (self->*M)();
}

template <typename T, void (T::*M)() const>
static void bindRoute(void* ctx) {
  auto* self = static_cast<const T*>(ctx);
  (self->*M)();
}

CrossPointWebServer::CrossPointWebServer() {}

CrossPointWebServer::~CrossPointWebServer() { stop(); }

void CrossPointWebServer::begin() {
  if (running) {
    LOG_DBG("WEB", "Web server already running");
    return;
  }

  // Check if we have a valid network connection (either STA connected or AP mode)
  const wifi_mode_t wifiMode = EspWifi.getMode();
  const bool isStaConnected = (wifiMode & WIFI_MODE_STA) && (EspWifi.status() == WL_CONNECTED);
  const bool isInApMode = (wifiMode & WIFI_MODE_AP) && (EspWifi.softAPgetStationNum() >= 0);  // AP is running

  if (!isStaConnected && !isInApMode) {
    LOG_DBG("WEB", "Cannot start webserver - no valid network (mode=%d, status=%d)", wifiMode, EspWifi.status());
    return;
  }

  // Store AP mode flag for later use (e.g., in handleStatus)
  apMode = isInApMode;

  LOG_DBG("WEB", "[MEM] Free heap before begin: %d bytes", halFreeHeap());
  LOG_DBG("WEB", "Network mode: %s", apMode ? "AP" : "STA");

  LOG_DBG("WEB", "Creating web server on port %d...", port);
  server.reset(new EspHttpServer(port));

  // Disable WiFi sleep to improve responsiveness and prevent 'unreachable' errors.
  // This is critical for reliable web server operation on ESP32.
  EspWifi.setSleep(false);

  // Note: WebServer class doesn't have setNoDelay() in the standard ESP32 library.
  // We rely on disabling WiFi sleep for responsiveness.

  LOG_DBG("WEB", "[MEM] Free heap after WebServer allocation: %d bytes", halFreeHeap());

  if (!server) {
    LOG_ERR("WEB", "Failed to create WebServer!");
    return;
  }

  // Setup routes (function pointers + void* ctx: no std::function lambdas).
  LOG_DBG("WEB", "Setting up routes...");
  struct RouteEntry {
    const char* uri;
    HTTPMethod method;
    EspHttpServer::HandlerFn handler;
    EspHttpServer::HandlerFn uploadHandler = nullptr;
  };
  static constexpr RouteEntry kRoutes[] = {
      {"/", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleRoot>},
      {"/files", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleFileList>},
      {"/js/jszip.min.js", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleJszip>},
      {"/js/aozora-epub.js", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleAozoraEpubJs>},
      {"/js/aozora.wasm", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleAozoraWasm>},
      {"/css/files.css", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleFilesCss>},
      {"/js/files.js", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleFilesJs>},
      {"/api/status", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleStatus>},
      {"/api/files", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleFileListData>},
      {"/download", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleDownload>},
      {"/upload", HTTP_POST, &CrossPointWebServer::uploadPostTrampoline,
       &CrossPointWebServer::uploadTrampoline},
      {"/mkdir", HTTP_POST, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleCreateFolder>},
      {"/rename", HTTP_POST, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleRename>},
      {"/move", HTTP_POST, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleMove>},
      {"/delete", HTTP_POST, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleDelete>},
      {"/settings", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleSettingsPage>},
      {"/api/settings", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleGetSettings>},
      {"/api/settings", HTTP_POST, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handlePostSettings>},
      {"/fonts", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleFontsPage>},
      {"/api/fonts", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleFontList>},
      {"/api/fonts/uploaded", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleFontUploaded>},
      {"/api/fonts/delete", HTTP_POST, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleFontDelete>},
      {"/sleep", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleSleepPage>},
      {"/api/sleep/images", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleSleepImageList>},
      {"/api/sleep/thumbnail", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleSleepThumbnail>},
      {"/api/sleep/delete", HTTP_POST, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleSleepDelete>},
      {"/api/wifi/scan", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleWifiScan>},
      {"/api/wifi/save", HTTP_POST, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleWifiSave>},
      {"/api/wifi/list", HTTP_GET, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleWifiList>},
      {"/api/wifi/delete", HTTP_POST, &bindRoute<CrossPointWebServer, &CrossPointWebServer::handleWifiDelete>},
  };
  for (const auto& route : kRoutes) {
    server->on(route.uri, route.method, route.handler, this, route.uploadHandler);
  }
  server->onNotFound(&bindRoute<CrossPointWebServer, &CrossPointWebServer::handleNotFound>, this);
  LOG_DBG("WEB", "[MEM] Free heap after route setup: %d bytes", halFreeHeap());

  // Collect WebDAV headers and register handler
  const char* davHeaders[] = {"Depth", "Destination", "Overwrite", "If", "Lock-Token", "Timeout"};
  server->collectHeaders(davHeaders, 6);
  server->addHandler(new WebDAVHandler());  // Note: WebDAVHandler will be deleted by WebServer when server is stopped
  LOG_DBG("WEB", "WebDAV handler initialized");

  // Unified WebSocket on the same port-80 server (no second httpd task).
  wsInstance = this;
  server->registerWebSocket("/ws", wsHandlerCallback, this, wsCloseCallback);

  server->begin();

  if (!arenaMutex) {
    arenaMutex = xSemaphoreCreateMutex();
  }

  udpSock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (udpSock >= 0) {
    int opt = 1;
    setsockopt(udpSock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    fcntl(udpSock, F_SETFL, O_NONBLOCK);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(LOCAL_UDP_PORT);
    if (bind(udpSock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
      close(udpSock);
      udpSock = -1;
    }
  }
  LOG_DBG("WEB", "Discovery UDP %s on port %d", udpSock >= 0 ? "enabled" : "failed", LOCAL_UDP_PORT);

  running = true;

  LOG_DBG("WEB", "Web server started on port %d", port);
  // Show the correct IP based on network mode
  const String ipAddr = apMode ? EspWifi.softAPIP().toString() : EspWifi.localIP().toString();
  LOG_DBG("WEB", "Access at http://%s/", ipAddr.c_str());
  LOG_DBG("WEB", "WebSocket at ws://%s/ws", ipAddr.c_str());
  LOG_DBG("WEB", "[MEM] Free heap after server.begin(): %d bytes", halFreeHeap());
}

void CrossPointWebServer::uploadTrampoline(void* ctx) {
  auto* self = static_cast<CrossPointWebServer*>(ctx);
  if (self) self->handleUpload(self->upload);
}

void CrossPointWebServer::uploadPostTrampoline(void* ctx) {
  auto* self = static_cast<CrossPointWebServer*>(ctx);
  if (self) self->handleUploadPost(self->upload);
}

void CrossPointWebServer::abortWsUpload(const char* tag) {
  releaseUploadArenaBuffer(wsUploadWriter, wsArenaMark);
  wsUploadFile.close();
  String filePath = wsUploadPath;
  if (!filePath.endsWith("/")) filePath += "/";
  filePath += wsUploadFileName;
  if (Storage.remove(filePath.c_str())) {
    LOG_DBG(tag, "Deleted incomplete upload: %s", filePath.c_str());
  } else {
    LOG_DBG(tag, "Failed to delete incomplete upload: %s", filePath.c_str());
  }
  wsUploadInProgress = false;
  wsUploadClientFd = -1;
  wsLastProgressSent = 0;
}

void CrossPointWebServer::stop() {
  if (!running || !server) {
    LOG_DBG("WEB", "stop() called but already stopped (running=%d, server=%p)", running, server.get());
    return;
  }

  LOG_DBG("WEB", "STOP INITIATED - setting running=false first");
  running = false;  // Set this FIRST to prevent handleClient from using server

  LOG_DBG("WEB", "[MEM] Free heap before stop: %d bytes", halFreeHeap());

  // Brief delay to allow any in-flight handleClient() calls to complete
  halDelayMs(20);

  server->stop();  // single httpd_stop() stops both HTTP and WS
  wsInstance = nullptr;
  LOG_DBG("WEB", "[MEM] Free heap after server->stop(): %d bytes", halFreeHeap());

  // Clean up in-progress WebSocket upload and arena marks only after the
  // httpd task has fully exited.
  if (wsUploadInProgress && wsUploadFile) {
    abortWsUpload("WEB");
  }
  releaseUploadArenaBuffer(httpUploadWriter, httpArenaMark);
  releaseUploadArenaBuffer(wsUploadWriter, wsArenaMark);

  if (udpSock >= 0) {
    close(udpSock);
    udpSock = -1;
  }

  if (arenaMutex) {
    vSemaphoreDelete(arenaMutex);
    arenaMutex = nullptr;
  }

  // Brief delay before deletion
  halDelayMs(10);

  server.reset();
  LOG_DBG("WEB", "Web server stopped and deleted");
  LOG_DBG("WEB", "[MEM] Free heap after delete server: %d bytes", halFreeHeap());

  // Note: Static upload variables (uploadFileName, uploadPath, uploadError) are declared
  // later in the file and will be cleared when they go out of scope or on next upload
  LOG_DBG("WEB", "[MEM] Free heap final: %d bytes", halFreeHeap());
}

void CrossPointWebServer::handleClient() {
  static unsigned long lastDebugPrint = 0;

  // Check running flag FIRST before accessing server
  if (!running) {
    return;
  }

  // Double-check server pointer is valid
  if (!server) {
    LOG_DBG("WEB", "WARNING: handleClient called with null server!");
    return;
  }

  // Print debug every 10 seconds to confirm handleClient is being called
  if (halMillis() - lastDebugPrint > 10000) {
    LOG_DBG("WEB", "handleClient active, server running on port %d", port);
    lastDebugPrint = halMillis();
  }

  server->handleClient();

  // Respond to discovery broadcasts (non-blocking BSD UDP socket)
  if (udpSock >= 0) {
    char buffer[16];
    sockaddr_in remote{};
    socklen_t remoteLen = sizeof(remote);
    int len = recvfrom(udpSock, buffer, sizeof(buffer) - 1, 0, reinterpret_cast<sockaddr*>(&remote), &remoteLen);
    if (len > 0) {
      buffer[len] = '\0';
      if (strcmp(buffer, "hello") == 0) {
        String hostname = EspWifi.getHostname();
        if (hostname.isEmpty()) {
          hostname = "crosspoint";
        }
        String message = "crosspoint (on " + hostname + ");" + String(port);
        sendto(udpSock, message.c_str(), message.length(), 0, reinterpret_cast<sockaddr*>(&remote), remoteLen);
      }
    }
  }
}

CrossPointWebServer::WsUploadStatus CrossPointWebServer::getWsUploadStatus() const {
  WsUploadStatus status;
  status.inProgress = wsUploadInProgress;
  status.received = wsUploadReceived;
  status.total = wsUploadSize;
  status.filename = wsUploadFileName.c_str();
  status.lastCompleteName = wsLastCompleteName.c_str();
  status.lastCompleteSize = wsLastCompleteSize;
  status.lastCompleteAt = wsLastCompleteAt;
  return status;
}

static void sendHtmlContent(EspHttpServer* server, const char* data, size_t len) {
  server->sendHeader("Content-Encoding", "gzip");
  server->send_P(200, "text/html", data, len);
}

void CrossPointWebServer::handleRoot() const {
  sendHtmlContent(server.get(), HomePageHtml, sizeof(HomePageHtml));
  LOG_DBG("WEB", "Served root page");
}

void CrossPointWebServer::handleJszip() const {
  server->sendHeader("Content-Encoding", "gzip");
  server->send_P(200, "application/javascript", jszip_minJs, jszip_minJsCompressedSize);
  LOG_DBG("WEB", "Served jszip.min.js");
}

void CrossPointWebServer::handleAozoraEpubJs() const {
  server->sendHeader("Content-Encoding", "gzip");
  server->send_P(200, "application/javascript", aozora_epubJs, aozora_epubJsCompressedSize);
  LOG_DBG("WEB", "Served aozora-epub.js");
}

void CrossPointWebServer::handleAozoraWasm() const {
  server->sendHeader("Content-Encoding", "gzip");
  server->sendHeader("Cache-Control", "public, max-age=86400");
  server->send_P(200, "application/wasm", aozoraWasm, aozoraWasmCompressedSize);
  LOG_DBG("WEB", "Served aozora.wasm");
}

void CrossPointWebServer::handleFilesCss() const {
  server->sendHeader("Content-Encoding", "gzip");
  server->sendHeader("Cache-Control", "public, max-age=86400");
  server->send_P(200, "text/css", filesCss, filesCssCompressedSize);
  LOG_DBG("WEB", "Served files.css");
}

void CrossPointWebServer::handleFilesJs() const {
  server->sendHeader("Content-Encoding", "gzip");
  server->sendHeader("Cache-Control", "public, max-age=86400");
  server->send_P(200, "application/javascript", filesJs, filesJsCompressedSize);
  LOG_DBG("WEB", "Served files.js");
}

void CrossPointWebServer::handleNotFound() const {
  String message = "404 Not Found\n\n";
  message += "URI: " + server->uri() + "\n";
  server->send(404, "text/plain", message);
}

void CrossPointWebServer::handleStatus() const {
  // Get correct IP based on AP vs STA mode
  const String ipAddr = apMode ? EspWifi.softAPIP().toString() : EspWifi.localIP().toString();

  JsonDocument doc;
  doc["version"] = CROSSPOINT_VERSION;
  doc["ip"] = ipAddr;
  doc["mode"] = apMode ? "AP" : "STA";
  doc["rssi"] = apMode ? 0 : EspWifi.RSSI();
  doc["freeHeap"] = halFreeHeap();
  doc["uptime"] = halMillis() / 1000;
  doc["screenWidth"] = renderer.getScreenWidth();
  doc["screenHeight"] = renderer.getScreenHeight();

  String json;
  serializeJson(doc, json);
  server->send(200, "application/json", json);
}

void CrossPointWebServer::scanFiles(const char* path, const std::function<void(const FileInfo&)>& callback) const {
  FsFile root = Storage.open(path);
  if (!root) {
    LOG_DBG("WEB", "Failed to open directory: %s", path);
    return;
  }

  if (!root.isDirectory()) {
    LOG_DBG("WEB", "Not a directory: %s", path);
    root.close();
    return;
  }

  LOG_DBG("WEB", "Scanning files in: %s", path);

  FsFile file = root.openNextFile();
  while (file) {
    FileInfo info;
    if (!file.getName(info.name, sizeof(info.name))) {
      LOG_DBG("WEB", "Skipping file entry with invalid name in: %s", path);
      file.close();
      yield();
      if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();
      file = root.openNextFile();
      continue;
    }

    if (!isProtectedItemName(info.name)) {
      info.isDirectory = file.isDirectory();
      if (info.isDirectory) {
        info.size = 0;
        info.isEpub = false;
      } else {
        info.size = file.size();
        info.isEpub = endsWithIgnoreCase(info.name, ".epub");
      }

      callback(info);
    }

    file.close();
    yield();               // Yield to allow WiFi and other tasks to process during long scans
    if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();  // Reset watchdog to prevent timeout on large directories
    file = root.openNextFile();
  }
  root.close();
}

bool CrossPointWebServer::isEpubFile(const String& filename) const { return FsHelpers::hasEpubExtension(filename); }

void CrossPointWebServer::handleFileList() const {
  sendHtmlContent(server.get(), FilesPageHtml, sizeof(FilesPageHtml));
}

void CrossPointWebServer::handleFileListData() const {
  // Get current path from query string (default to root)
  String currentPath = "/";
  if (server->hasArg("path")) {
    currentPath = server->arg("path");
    // Ensure path starts with /
    if (!currentPath.startsWith("/")) {
      currentPath = "/" + currentPath;
    }
    // Remove trailing slash unless it's root
    if (currentPath.length() > 1 && currentPath.endsWith("/")) {
      currentPath = currentPath.substring(0, currentPath.length() - 1);
    }
  }

  server->setContentLength(CONTENT_LENGTH_UNKNOWN);
  server->send(200, "application/json", "");
  server->sendContent("[");
  char output[512];
  char escapedName[FileInfo::NAME_BUFFER_SIZE * 2];
  constexpr size_t outputSize = sizeof(output);
  bool seenFirst = false;

  scanFiles(currentPath.c_str(), [this, &output, &escapedName, seenFirst](const FileInfo& info) mutable {
    if (appendEscapedJsonString(escapedName, sizeof(escapedName), info.name) == 0 && info.name[0] != '\0') {
      LOG_DBG("WEB", "Skipping file entry with oversized escaped JSON name");
      return;
    }

    const int written = snprintf(output, outputSize, "{\"name\":\"%s\",\"size\":%llu,\"isDirectory\":%s,\"isEpub\":%s}",
                                 escapedName, static_cast<unsigned long long>(info.size),
                                 info.isDirectory ? "true" : "false", info.isEpub ? "true" : "false");
    if (written < 0 || static_cast<size_t>(written) >= outputSize) {
      LOG_DBG("WEB", "Skipping file entry with oversized JSON for name: %s", info.name);
      return;
    }

    if (seenFirst) {
      server->sendContent(",");
    } else {
      seenFirst = true;
    }
    server->sendContent(output);
  });
  server->sendContent("]");
  // End of streamed response, empty chunk to signal client
  server->sendContent("");
  LOG_DBG("WEB", "Served file listing page for path: %s", currentPath.c_str());
}

void CrossPointWebServer::handleDownload() const {
  if (!server->hasArg("path")) {
    server->send(400, "text/plain", "Missing path");
    return;
  }

  String itemPath = server->arg("path");
  if (itemPath.isEmpty() || itemPath == "/") {
    server->send(400, "text/plain", "Invalid path");
    return;
  }
  if (!itemPath.startsWith("/")) {
    itemPath = "/" + itemPath;
  }

  const String itemName = itemPath.substring(itemPath.lastIndexOf('/') + 1);
  if (itemName.startsWith(".")) {
    server->send(403, "text/plain", "Cannot access system files");
    return;
  }
  for (size_t i = 0; i < HIDDEN_ITEMS_COUNT; i++) {
    if (itemName.equals(HIDDEN_ITEMS[i])) {
      server->send(403, "text/plain", "Cannot access protected items");
      return;
    }
  }

  if (!Storage.exists(itemPath.c_str())) {
    server->send(404, "text/plain", "Item not found");
    return;
  }

  FsFile file = Storage.open(itemPath.c_str());
  if (!file) {
    server->send(500, "text/plain", "Failed to open file");
    return;
  }
  if (file.isDirectory()) {
    file.close();
    server->send(400, "text/plain", "Path is a directory");
    return;
  }

  String contentType = "application/octet-stream";
  if (isEpubFile(itemPath)) {
    contentType = "application/epub+zip";
  }

  char nameBuf[128] = {0};
  String filename = "download";
  if (file.getName(nameBuf, sizeof(nameBuf))) {
    filename = nameBuf;
  }

  server->setContentLength(file.size());
  server->sendHeader("Content-Disposition", "attachment; filename=\"" + filename + "\"");
  server->send(200, contentType.c_str(), "");

  auto client = server->client();
  // Use 4 KB from globalScratchArena() (backed by 48 KB frameBuffer0) instead
  // of a 4 KB stack array that overflows the 8 KB httpd task stack.
  struct DownloadArenaGuard {
    explicit DownloadArenaGuard(SemaphoreHandle_t m) : mutex(m) {
      if (mutex) xSemaphoreTake(mutex, portMAX_DELAY);
    }
    ~DownloadArenaGuard() {
      if (mutex) xSemaphoreGive(mutex);
    }
    SemaphoreHandle_t mutex;
  } lockGuard(arenaMutex);
  ScratchArena::Scope arenaScope(globalScratchArena());
  size_t chunkSize = 4096;
  uint8_t* buffer = globalScratchArena().allocArray<uint8_t>(chunkSize);
  uint8_t fallbackBuf[512];
  if (!buffer) {
    buffer = fallbackBuf;
    chunkSize = sizeof(fallbackBuf);
  }

  bool downloadOk = true;
  while (downloadOk && file.available()) {
    int result = file.read(buffer, chunkSize);
    if (result <= 0) break;
    size_t bytesRead = static_cast<size_t>(result);
    size_t totalWritten = 0;
    while (totalWritten < bytesRead) {
      if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();
      size_t wrote = client.write(buffer + totalWritten, bytesRead - totalWritten);
      if (wrote == 0) {
        downloadOk = false;
        break;
      }
      totalWritten += wrote;
    }
  }
  client.clear();
  file.close();
}

// Diagnostic counters for upload performance analysis
static unsigned long uploadStartTime = 0;
static unsigned long totalWriteTime = 0;
static size_t writeCount = 0;

static bool flushUploadBuffer(CrossPointWebServer::UploadState& state) {
  if (httpUploadWriter.used == 0 || !state.file) {
    return true;
  }
  if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();  // Reset watchdog before potentially slow SD write
  const unsigned long writeStart = halMillis();
  const bool ok = httpUploadWriter.flush([&state](const uint8_t* data, size_t len) {
    return state.file.write(data, len);
  });
  totalWriteTime += halMillis() - writeStart;
  writeCount++;
  if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();  // Reset watchdog after SD write
  state.bufferPos = httpUploadWriter.used;
  if (!ok) {
    LOG_DBG("WEB", "[UPLOAD] Buffer flush failed (short write)");
  }
  return ok;
}

void CrossPointWebServer::handleUpload(UploadState& state) const {
  static size_t lastLoggedSize = 0;

  // Reset watchdog at start of every upload callback - HTTP parsing can be slow
  if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();

  // Safety check: ensure server is still valid
  if (!running || !server) {
    LOG_DBG("WEB", "[UPLOAD] ERROR: handleUpload called but server not running!");
    return;
  }

  const HTTPUpload& upload = server->upload();

  if (upload.status == UPLOAD_FILE_START) {
    // Reset watchdog - this is the critical 1% crash point
    if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();

    state.fileName = upload.filename;
    state.size = 0;
    state.success = false;
    state.error = "";
    uploadStartTime = halMillis();
    lastLoggedSize = 0;
    state.bufferPos = 0;
    totalWriteTime = 0;
    writeCount = 0;

    // Get upload path from query parameter (defaults to root if not specified)
    // Note: We use query parameter instead of form data because multipart form
    // fields aren't available until after file upload completes
    if (server->hasArg("path")) {
      state.path = server->arg("path");
      // Ensure path starts with /
      if (!state.path.startsWith("/")) {
        state.path = "/" + state.path;
      }
      // Remove trailing slash unless it's root
      if (state.path.length() > 1 && state.path.endsWith("/")) {
        state.path = state.path.substring(0, state.path.length() - 1);
      }
    } else {
      state.path = "/";
    }

    LOG_DBG("WEB", "[UPLOAD] START: %s to path: %s", state.fileName.c_str(), state.path.c_str());
    LOG_DBG("WEB", "[UPLOAD] Free heap: %d bytes", halFreeHeap());

    // Create file path
    String filePath = state.path;
    if (!filePath.endsWith("/")) filePath += "/";
    filePath += state.fileName;

    // Check if file already exists - SD operations can be slow
    if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();
    if (Storage.exists(filePath.c_str())) {
      LOG_DBG("WEB", "[UPLOAD] Overwriting existing file: %s", filePath.c_str());
      if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();
      Storage.remove(filePath.c_str());
    }

    // Open file for writing - this can be slow due to FAT cluster allocation
    if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();
    if (!Storage.openFileForWrite("WEB", filePath, state.file)) {
      state.error = "Failed to create file on SD card";
      LOG_DBG("WEB", "[UPLOAD] FAILED to create file: %s", filePath.c_str());
      return;
    }
    if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();

    // Borrow a 32 KB coalescing buffer from globalScratchArena() for
    // this upload. Only allocate when the arena is empty (LIFO bump
    // arena): handleGetSettings() rewinds its own allocation on top
    // of this buffer cleanly, and uploads never run concurrently.
    // Falls back to unbuffered writes if the arena lacks 32 KB.
    releaseUploadArenaBuffer(httpUploadWriter, httpArenaMark);
    acquireUploadArenaBuffer(httpUploadWriter, httpArenaMark, /*requireEmpty=*/true);

    LOG_DBG("WEB", "[UPLOAD] File created successfully: %s", filePath.c_str());
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (state.file && state.error.isEmpty()) {
      // Coalesce incoming data through the 32 KB arena-backed buffered
      // writer (unbuffered fallback if the arena was unavailable).
      auto flushFn = [&state](const uint8_t* data, size_t len) -> size_t {
        if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();  // Reset watchdog before potentially slow SD write
        const unsigned long writeStart = halMillis();
        const size_t written = state.file.write(data, len);
        totalWriteTime += halMillis() - writeStart;
        writeCount++;
        if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();  // Reset watchdog after SD write
        return written;
      };
      if (!httpUploadWriter.write(upload.buf, upload.currentSize, flushFn)) {
        state.error = "Failed to write to SD card - disk may be full";
        state.file.close();
        releaseUploadArenaBuffer(httpUploadWriter, httpArenaMark);
        return;
      }
      state.bufferPos = httpUploadWriter.used;

      state.size += upload.currentSize;

      // Log progress every 100KB
      if (state.size - lastLoggedSize >= 102400) {
        const unsigned long elapsed = halMillis() - uploadStartTime;
        const float kbps = (elapsed > 0) ? (state.size / 1024.0) / (elapsed / 1000.0) : 0;
        LOG_DBG("WEB", "[UPLOAD] %d bytes (%.1f KB), %.1f KB/s, %d writes", state.size, state.size / 1024.0, kbps,
                writeCount);
        lastLoggedSize = state.size;
      }
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    if (state.file) {
      // Flush any remaining buffered data before closing, then rewind
      // the arena mark so the 32 KB buffer is returned.
      if (!flushUploadBuffer(state)) {
        state.error = "Failed to write final data to SD card";
      }
      releaseUploadArenaBuffer(httpUploadWriter, httpArenaMark);
      state.file.close();

      if (state.error.isEmpty()) {
        state.success = true;
        const unsigned long elapsed = halMillis() - uploadStartTime;
        const float avgKbps = (elapsed > 0) ? (state.size / 1024.0) / (elapsed / 1000.0) : 0;
        const float writePercent = (elapsed > 0) ? (totalWriteTime * 100.0 / elapsed) : 0;
        LOG_DBG("WEB", "[UPLOAD] Complete: %s (%d bytes in %lu ms, avg %.1f KB/s)", state.fileName.c_str(), state.size,
                elapsed, avgKbps);
        LOG_DBG("WEB", "[UPLOAD] Diagnostics: %d writes, total write time: %lu ms (%.1f%%)", writeCount, totalWriteTime,
                writePercent);

        // Clear epub cache to prevent stale metadata issues when overwriting files
        String filePath = state.path;
        if (!filePath.endsWith("/")) filePath += "/";
        filePath += state.fileName;
        clearEpubCacheIfNeeded(filePath);
      }
    }
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    releaseUploadArenaBuffer(httpUploadWriter, httpArenaMark);  // Discard buffered data
    state.bufferPos = 0;
    if (state.file) {
      state.file.close();
      // Try to delete the incomplete file
      String filePath = state.path;
      if (!filePath.endsWith("/")) filePath += "/";
      filePath += state.fileName;
      Storage.remove(filePath.c_str());
    }
    state.error = "Upload aborted";
    LOG_DBG("WEB", "Upload aborted");
  }
}

void CrossPointWebServer::handleUploadPost(UploadState& state) const {
  if (state.success) {
    server->send(200, "text/plain", "File uploaded successfully: " + state.fileName);
  } else {
    const String error = state.error.isEmpty() ? "Unknown error during upload" : state.error;
    server->send(400, "text/plain", error);
  }
}

void CrossPointWebServer::handleCreateFolder() const {
  // Get folder name from form data
  if (!server->hasArg("name")) {
    server->send(400, "text/plain", "Missing folder name");
    return;
  }

  const String folderName = server->arg("name");

  // Validate folder name
  if (folderName.isEmpty()) {
    server->send(400, "text/plain", "Folder name cannot be empty");
    return;
  }

  // Get parent path
  String parentPath = "/";
  if (server->hasArg("path")) {
    parentPath = server->arg("path");
    if (!parentPath.startsWith("/")) {
      parentPath = "/" + parentPath;
    }
    if (parentPath.length() > 1 && parentPath.endsWith("/")) {
      parentPath = parentPath.substring(0, parentPath.length() - 1);
    }
  }

  // Build full folder path
  String folderPath = parentPath;
  if (!folderPath.endsWith("/")) folderPath += "/";
  folderPath += folderName;

  LOG_DBG("WEB", "Creating folder: %s", folderPath.c_str());

  // Check if already exists
  if (Storage.exists(folderPath.c_str())) {
    server->send(400, "text/plain", "Folder already exists");
    return;
  }

  // Create the folder
  if (Storage.mkdir(folderPath.c_str())) {
    LOG_DBG("WEB", "Folder created successfully: %s", folderPath.c_str());
    server->send(200, "text/plain", "Folder created: " + folderName);
  } else {
    LOG_DBG("WEB", "Failed to create folder: %s", folderPath.c_str());
    server->send(500, "text/plain", "Failed to create folder");
  }
}

void CrossPointWebServer::handleRename() const {
  if (!server->hasArg("path") || !server->hasArg("name")) {
    server->send(400, "text/plain", "Missing path or new name");
    return;
  }

  String itemPath = normalizeWebPath(server->arg("path"));
  String newName = server->arg("name");
  newName.trim();

  if (itemPath.isEmpty() || itemPath == "/") {
    server->send(400, "text/plain", "Invalid path");
    return;
  }
  if (newName.isEmpty()) {
    server->send(400, "text/plain", "New name cannot be empty");
    return;
  }
  if (newName.indexOf('/') >= 0 || newName.indexOf('\\') >= 0) {
    server->send(400, "text/plain", "Invalid file name");
    return;
  }
  if (isProtectedItemName(newName)) {
    server->send(403, "text/plain", "Cannot rename to protected name");
    return;
  }

  const String itemName = itemPath.substring(itemPath.lastIndexOf('/') + 1);
  if (isProtectedItemName(itemName)) {
    server->send(403, "text/plain", "Cannot rename protected item");
    return;
  }
  if (newName == itemName) {
    server->send(200, "text/plain", "Name unchanged");
    return;
  }

  if (!Storage.exists(itemPath.c_str())) {
    server->send(404, "text/plain", "Item not found");
    return;
  }

  FsFile file = Storage.open(itemPath.c_str());
  if (!file) {
    server->send(500, "text/plain", "Failed to open file");
    return;
  }
  if (file.isDirectory()) {
    file.close();
    server->send(400, "text/plain", "Only files can be renamed");
    return;
  }

  String parentPath = itemPath.substring(0, itemPath.lastIndexOf('/'));
  if (parentPath.isEmpty()) {
    parentPath = "/";
  }
  String newPath = parentPath;
  if (!newPath.endsWith("/")) {
    newPath += "/";
  }
  newPath += newName;

  if (Storage.exists(newPath.c_str())) {
    file.close();
    server->send(409, "text/plain", "Target already exists");
    return;
  }

  clearEpubCacheIfNeeded(itemPath);
  const bool success = file.rename(newPath.c_str());
  file.close();

  if (success) {
    LOG_DBG("WEB", "Renamed file: %s -> %s", itemPath.c_str(), newPath.c_str());
    server->send(200, "text/plain", "Renamed successfully");
  } else {
    LOG_ERR("WEB", "Failed to rename file: %s -> %s", itemPath.c_str(), newPath.c_str());
    server->send(500, "text/plain", "Failed to rename file");
  }
}

void CrossPointWebServer::handleMove() const {
  if (!server->hasArg("path") || !server->hasArg("dest")) {
    server->send(400, "text/plain", "Missing path or destination");
    return;
  }

  String itemPath = normalizeWebPath(server->arg("path"));
  String destPath = normalizeWebPath(server->arg("dest"));

  if (itemPath.isEmpty() || itemPath == "/") {
    server->send(400, "text/plain", "Invalid path");
    return;
  }
  if (destPath.isEmpty()) {
    server->send(400, "text/plain", "Invalid destination");
    return;
  }

  const String itemName = itemPath.substring(itemPath.lastIndexOf('/') + 1);
  if (isProtectedItemName(itemName)) {
    server->send(403, "text/plain", "Cannot move protected item");
    return;
  }
  if (destPath != "/") {
    const String destName = destPath.substring(destPath.lastIndexOf('/') + 1);
    if (isProtectedItemName(destName)) {
      server->send(403, "text/plain", "Cannot move into protected folder");
      return;
    }
  }

  if (!Storage.exists(itemPath.c_str())) {
    server->send(404, "text/plain", "Item not found");
    return;
  }

  FsFile file = Storage.open(itemPath.c_str());
  if (!file) {
    server->send(500, "text/plain", "Failed to open file");
    return;
  }
  if (file.isDirectory()) {
    file.close();
    server->send(400, "text/plain", "Only files can be moved");
    return;
  }

  if (!Storage.exists(destPath.c_str())) {
    file.close();
    server->send(404, "text/plain", "Destination not found");
    return;
  }
  FsFile destDir = Storage.open(destPath.c_str());
  if (!destDir || !destDir.isDirectory()) {
    if (destDir) {
      destDir.close();
    }
    file.close();
    server->send(400, "text/plain", "Destination is not a folder");
    return;
  }
  destDir.close();

  String newPath = destPath;
  if (!newPath.endsWith("/")) {
    newPath += "/";
  }
  newPath += itemName;

  if (newPath == itemPath) {
    file.close();
    server->send(200, "text/plain", "Already in destination");
    return;
  }
  if (Storage.exists(newPath.c_str())) {
    file.close();
    server->send(409, "text/plain", "Target already exists");
    return;
  }

  clearEpubCacheIfNeeded(itemPath);
  const bool success = file.rename(newPath.c_str());
  file.close();

  if (success) {
    LOG_DBG("WEB", "Moved file: %s -> %s", itemPath.c_str(), newPath.c_str());
    server->send(200, "text/plain", "Moved successfully");
  } else {
    LOG_ERR("WEB", "Failed to move file: %s -> %s", itemPath.c_str(), newPath.c_str());
    server->send(500, "text/plain", "Failed to move file");
  }
}

void CrossPointWebServer::handleDelete() const {
  // Check if 'paths' argument is provided
  if (!server->hasArg("paths")) {
    server->send(400, "text/plain", "Missing paths");
    return;
  }

  // Parse paths
  String pathsArg = server->arg("paths");
  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, pathsArg);
  if (error) {
    server->send(400, "text/plain", "Invalid paths format");
    return;
  }

  auto paths = doc.as<JsonArray>();
  if (paths.isNull() || paths.size() == 0) {
    server->send(400, "text/plain", "No paths provided");
    return;
  }

  // Iterate over paths and delete each item
  bool allSuccess = true;
  String failedItems;

  for (const auto& p : paths) {
    auto itemPath = p.as<String>();

    // Validate path
    if (itemPath.isEmpty() || itemPath == "/") {
      failedItems += itemPath + " (cannot delete root); ";
      allSuccess = false;
      continue;
    }

    // Ensure path starts with /
    if (!itemPath.startsWith("/")) {
      itemPath = "/" + itemPath;
    }

    // Security check: prevent deletion of protected items
    const String itemName = itemPath.substring(itemPath.lastIndexOf('/') + 1);

    // Hidden/system files are protected
    if (itemName.startsWith(".")) {
      failedItems += itemPath + " (hidden/system file); ";
      allSuccess = false;
      continue;
    }

    // Check against explicitly protected items
    bool isProtected = false;
    for (size_t i = 0; i < HIDDEN_ITEMS_COUNT; i++) {
      if (itemName.equals(HIDDEN_ITEMS[i])) {
        isProtected = true;
        break;
      }
    }
    if (isProtected) {
      failedItems += itemPath + " (protected file); ";
      allSuccess = false;
      continue;
    }

    // Check if item exists
    if (!Storage.exists(itemPath.c_str())) {
      failedItems += itemPath + " (not found); ";
      allSuccess = false;
      continue;
    }

    // Decide whether it's a directory or file by opening it
    bool success = false;
    FsFile f = Storage.open(itemPath.c_str());
    if (f && f.isDirectory()) {
      f.close();
      success = Storage.removeDir(itemPath.c_str());
    } else {
      // It's a file (or couldn't open as dir) — remove file
      if (f) f.close();
      success = Storage.remove(itemPath.c_str());
      clearEpubCacheIfNeeded(itemPath);
    }

    if (success) {
      // 親ディレクトリが空になったかもしれないので掃除を予約する（Issue #33 / #136）
      requestEmptyDirCleanup();
    } else {
      failedItems += itemPath + " (deletion failed); ";
      allSuccess = false;
    }
  }

  if (allSuccess) {
    server->send(200, "text/plain", "All items deleted successfully");
  } else {
    server->send(500, "text/plain", "Failed to delete some items: " + failedItems);
  }
}

void CrossPointWebServer::handleSettingsPage() const {
  sendHtmlContent(server.get(), SettingsPageHtml, sizeof(SettingsPageHtml));
  LOG_DBG("WEB", "Served settings page");
}

void CrossPointWebServer::handleGetSettings() const {
  // Guard the arena against concurrent WS (httpd task) acquire/release.
  // The lock guard is declared before the Scope so the Scope is rewound
  // before the mutex is released.
  struct ArenaLockGuard {
    explicit ArenaLockGuard(SemaphoreHandle_t m) : mutex(m) { if (mutex) xSemaphoreTake(mutex, portMAX_DELAY); }
    ~ArenaLockGuard() { if (mutex) xSemaphoreGive(mutex); }
    SemaphoreHandle_t mutex;
  } lockGuard(arenaMutex);
  ScratchArena::Scope scope(globalScratchArena());
  const auto& settings = getSettingsList();

  // Per-request heap buffer: the previous `static char output[2048]` held
  // 2 KB in .bss permanently, even with Wi-Fi off. Heap-allocating here
  // confines it to the duration of this request and keeps it off the 8 KB
  // loopTask stack. Allocate before starting the chunked response so an
  // allocation failure can still be reported as a real HTTP 503.
  constexpr size_t outputSize = 2048;
  char* outputBuffer = globalScratchArena().allocArray<char>(outputSize);
  std::unique_ptr<char[]> heapOutput;
  if (!outputBuffer) {
    heapOutput = makeUniqueNoThrow<char[]>(outputSize);
    outputBuffer = heapOutput.get();
  }
  if (!outputBuffer) {
    LOG_ERR("WEB", "Failed to allocate settings JSON output buffer");
    server->send(503, "application/json", "{\"error\":\"out of memory\"}");
    return;
  }

  server->setContentLength(CONTENT_LENGTH_UNKNOWN);
  server->send(200, "application/json", "");
  server->sendContent("[");
  bool seenFirst = false;
  JsonDocument doc;
  bool fontsScanned = false;

  for (const auto& s : settings) {
    if (!s.key) continue;  // Skip ACTION-only entries

    doc.clear();
    doc["key"] = s.key;
    doc["name"] = I18N.get(s.nameId);
    doc["category"] = I18N.get(s.category);
    if (s.depth > 0) doc["depth"] = s.depth;  // 親設定の子項目（Web では字下げ表示）

    switch (s.type) {
      case SettingType::TOGGLE: {
        doc["type"] = "toggle";
        if (s.valuePtr) {
          doc["value"] = static_cast<int>(SETTINGS.*(s.valuePtr));
        }
        break;
      }
      case SettingType::ENUM: {
        doc["type"] = "enum";
        JsonArray options = doc["options"].to<JsonArray>();

        if (isReaderFontFamilySetting(s)) {
          if (!fontsScanned) {
            FontMgr.scanFonts();
            fontsScanned = true;
          }

          const int builtinCount = static_cast<int>(s.enumValues.size());
          const int selectedExternal = FontMgr.getSelectedIndex();
          if (selectedExternal >= 0) {
            doc["value"] = builtinCount + selectedExternal;
          } else if (s.valuePtr) {
            doc["value"] = static_cast<int>(SETTINGS.*(s.valuePtr));
          } else {
            doc["value"] = 0;
          }

          for (const auto& opt : s.enumValues) {
            options.add(I18N.get(opt));
          }

          for (int i = 0; i < FontMgr.getFontCount(); i++) {
            const FontInfo* info = FontMgr.getFontInfo(i);
            if (!info) continue;
            std::string label = std::string(info->name) + " (" + std::to_string(info->size) + "pt)";
            if (!ExternalFont::canFitGlyph(info->width, info->height)) {
              label += " [!]";
            }
            options.add(label);
          }
        } else if (!s.enumStringValues.empty()) {
          if (s.valueGetter) {
            doc["value"] = static_cast<int>(s.valueGetter());
          } else if (s.valuePtr) {
            doc["value"] = static_cast<int>(SETTINGS.*(s.valuePtr));
          }
          for (const auto& opt : s.enumStringValues) {
            options.add(opt);
          }
        } else {
          if (s.valuePtr) {
            doc["value"] = static_cast<int>(SETTINGS.*(s.valuePtr));
          } else if (s.valueGetter) {
            doc["value"] = static_cast<int>(s.valueGetter());
          }
          for (const auto& opt : s.enumValues) {
            options.add(I18N.get(opt));
          }
        }
        break;
      }
      case SettingType::VALUE: {
        doc["type"] = "value";
        if (s.valuePtr) {
          doc["value"] = static_cast<int>(SETTINGS.*(s.valuePtr));
        }
        doc["min"] = s.valueRange.min;
        doc["max"] = s.valueRange.max;
        doc["step"] = s.valueRange.step;
        break;
      }
      case SettingType::STRING: {
        doc["type"] = "string";
        if (s.stringGetter) {
          doc["value"] = s.stringGetter();
        } else if (s.stringMaxLen > 0) {
          doc["value"] = reinterpret_cast<const char*>(&SETTINGS) + s.stringOffset;
        }
        break;
      }
      default:
        continue;
    }

    const size_t written = serializeJson(doc, outputBuffer, outputSize);
    if (written >= outputSize) {
      LOG_DBG("WEB", "Skipping oversized setting JSON for: %s", s.key);
      continue;
    }

    if (seenFirst) {
      server->sendContent(",");
    } else {
      seenFirst = true;
    }
    server->sendContent(outputBuffer);
  }

  // Add UI font selector for web settings.
  // Device UI already has a dedicated action page for this; web gets an enum list.
  doc.clear();
  doc["key"] = "uiFontFamily";
  doc["name"] = I18N.get(StrId::STR_EXT_UI_FONT);
  doc["category"] = I18N.get(StrId::STR_CAT_DISPLAY);
  doc["type"] = "enum";
  if (!fontsScanned) {
    FontMgr.scanFonts();
    fontsScanned = true;
  }
  const int selectedUiExternal = FontMgr.getUiSelectedIndex();
  doc["value"] = selectedUiExternal >= 0 ? selectedUiExternal + 1 : 0;

  JsonArray uiOptions = doc["options"].to<JsonArray>();
  uiOptions.add(I18N.get(StrId::STR_BUILTIN_DISABLED));
  for (int i = 0; i < FontMgr.getFontCount(); i++) {
    const FontInfo* info = FontMgr.getFontInfo(i);
    if (!info) continue;
    std::string label = std::string(info->name) + " (" + std::to_string(info->size) + "pt)";
    if (!ExternalFont::canFitGlyph(info->width, info->height)) {
      label += " [!]";
    }
    uiOptions.add(label);
  }

  const size_t uiWritten = serializeJson(doc, outputBuffer, outputSize);
  if (uiWritten < outputSize) {
    if (seenFirst) {
      server->sendContent(",");
    }
    seenFirst = true;
    server->sendContent(outputBuffer);
  } else {
    LOG_DBG("WEB", "Skipping oversized setting JSON for: uiFontFamily");
  }

  // Add language selector for web settings.
  doc.clear();
  doc["key"] = "language";
  doc["name"] = I18N.get(StrId::STR_LANGUAGE);
  doc["category"] = I18N.get(StrId::STR_CAT_SYSTEM);
  doc["type"] = "enum";
  doc["value"] = static_cast<int>(I18N.getLanguage());

  JsonArray languageOptions = doc["options"].to<JsonArray>();
  for (int i = 0; i < static_cast<int>(getLanguageCount()); i++) {
    languageOptions.add(I18N.getLanguageName(static_cast<Language>(i)));
  }

  const size_t langWritten = serializeJson(doc, outputBuffer, outputSize);
  if (langWritten < outputSize) {
    if (seenFirst) {
      server->sendContent(",");
    }
    server->sendContent(outputBuffer);
  } else {
    LOG_DBG("WEB", "Skipping oversized setting JSON for: language");
  }

  server->sendContent("]");
  server->sendContent("");
  LOG_DBG("WEB", "Served settings API");
}

void CrossPointWebServer::handlePostSettings() {
  if (!server->hasArg("plain")) {
    server->send(400, "text/plain", "Missing JSON body");
    return;
  }

  const String body = server->arg("plain");
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, body);
  if (err) {
    server->send(400, "text/plain", String("Invalid JSON: ") + err.c_str());
    return;
  }

  const auto& settings = getSettingsList();
  int applied = 0;
  bool fontsScanned = false;

  if (doc["uiFontFamily"].is<JsonVariant>()) {
    const int val = doc["uiFontFamily"].as<int>();
    if (!fontsScanned) {
      FontMgr.scanFonts();
      fontsScanned = true;
    }

    if (val == 0) {
      FontMgr.selectUiFont(-1);
      applied++;
    } else {
      const int externalIndex = val - 1;
      const FontInfo* info = FontMgr.getFontInfo(externalIndex);
      if (info && ExternalFont::canFitGlyph(info->width, info->height)) {
        FontMgr.selectUiFont(externalIndex);
        applied++;
      }
    }
  }

  if (doc["language"].is<JsonVariant>()) {
    const int val = doc["language"].as<int>();
    if (val >= 0 && val < static_cast<int>(getLanguageCount())) {
      I18N.setLanguage(static_cast<Language>(val));
      applied++;
    }
  }

  for (const auto& s : settings) {
    if (isUiFontFamilyKey(s.key) || isLanguageSettingKey(s.key)) continue;
    if (!s.key) continue;
    if (!doc[s.key].is<JsonVariant>()) continue;

    switch (s.type) {
      case SettingType::TOGGLE: {
        const int val = doc[s.key].as<int>() ? 1 : 0;
        if (s.valuePtr) {
          SETTINGS.*(s.valuePtr) = val;
        }
        applied++;
        break;
      }
      case SettingType::ENUM: {
        const int val = doc[s.key].as<int>();
        if (isReaderFontFamilySetting(s)) {
          if (!fontsScanned) {
            FontMgr.scanFonts();
            fontsScanned = true;
          }

          const int builtinCount = static_cast<int>(s.enumValues.size());
          if (val >= 0 && val < builtinCount) {
            if (s.valuePtr) {
              SETTINGS.*(s.valuePtr) = static_cast<uint8_t>(val);
            }
            // Switch to built-in family selected in web UI.
            FontMgr.selectFont(-1);
            applied++;
          } else {
            const int externalIndex = val - builtinCount;
            const FontInfo* info = FontMgr.getFontInfo(externalIndex);
            if (info && ExternalFont::canFitGlyph(info->width, info->height)) {
              FontMgr.selectFont(externalIndex);
              applied++;
            }
          }
          break;
        }

        const int maxVal = s.enumStringValues.empty() ? static_cast<int>(s.enumValues.size())
                                                      : static_cast<int>(s.enumStringValues.size());
        if (val >= 0 && val < maxVal) {
          if (s.valuePtr) {
            SETTINGS.*(s.valuePtr) = static_cast<uint8_t>(val);
          } else if (s.valueSetter) {
            s.valueSetter(static_cast<uint8_t>(val));
          }
          applied++;
        }
        break;
      }
      case SettingType::VALUE: {
        const int val = doc[s.key].as<int>();
        if (val >= s.valueRange.min && val <= s.valueRange.max) {
          if (s.valuePtr) {
            SETTINGS.*(s.valuePtr) = static_cast<uint8_t>(val);
          }
          applied++;
        }
        break;
      }
      case SettingType::STRING: {
        const std::string val = doc[s.key].as<std::string>();
        if (s.stringSetter) {
          s.stringSetter(val);
        } else if (s.stringMaxLen > 0) {
          char* ptr = reinterpret_cast<char*>(&SETTINGS) + s.stringOffset;
          strncpy(ptr, val.c_str(), s.stringMaxLen - 1);
          ptr[s.stringMaxLen - 1] = '\0';
        }
        applied++;
        break;
      }
      default:
        break;
    }
  }

  SETTINGS.saveToFile();

  LOG_DBG("WEB", "Applied %d setting(s)", applied);
  server->send(200, "text/plain", String("Applied ") + String(applied) + " setting(s)");
}

void CrossPointWebServer::sendWsText(httpd_req_t* req, const char* msg) {
  httpd_ws_frame_t pkt{};
  pkt.payload = const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(msg));
  pkt.len = std::strlen(msg);
  pkt.type = HTTPD_WS_TYPE_TEXT;
  (void)httpd_ws_send_frame(req, &pkt);
}

void CrossPointWebServer::wsCloseCallback(httpd_handle_t /*hd*/, int sockfd) {
  if (wsInstance && sockfd == wsUploadClientFd && wsUploadInProgress && wsUploadFile) {
    wsInstance->abortWsUpload("WS");
  }
  // ESP-IDF replaces its default close when close_fn is set, so always
  // close the socket ourselves.
  close(sockfd);
}

// WebSocket handler for fast binary uploads (esp_http_server).
// Protocol:
//   1. Client sends TEXT message: "START:<filename>:<size>:<path>"
//   2. Client sends BINARY messages with file data chunks
//   3. Server sends TEXT "PROGRESS:<received>:<total>" after each chunk
//   4. Server sends TEXT "DONE" or "ERROR:<message>" when complete
esp_err_t CrossPointWebServer::wsHandlerCallback(httpd_req_t* req) {
  if (req->method == HTTP_GET) {
    // WebSocket handshake: nothing to do, httpd upgrades the connection.
    return ESP_OK;
  }
  if (!wsInstance) {
    return ESP_ERR_INVALID_ARG;
  }

  httpd_ws_frame_t wsPkt{};
  esp_err_t err = httpd_ws_recv_frame(req, &wsPkt, 0);
  if (err != ESP_OK) {
    return err;
  }
  constexpr size_t kMaxWsFrame = 16384;
  if (wsPkt.len > kMaxWsFrame) {
    return ESP_ERR_INVALID_SIZE;
  }

  // Heap-allocate the payload: the httpd task stack is only 6 KB.
  auto payload = makeUniqueNoThrow<uint8_t[]>(wsPkt.len + 1);
  if (!payload) {
    return ESP_ERR_NO_MEM;
  }
  wsPkt.payload = payload.get();
  err = httpd_ws_recv_frame(req, &wsPkt, wsPkt.len);
  if (err != ESP_OK) {
    return err;
  }
  if (wsPkt.type == HTTPD_WS_TYPE_TEXT) {
    payload[wsPkt.len] = '\0';
  }
  const int clientFd = httpd_req_to_sockfd(req);

  if (wsPkt.type == HTTPD_WS_TYPE_TEXT) {
    const std::string_view msg(reinterpret_cast<const char*>(payload.get()), wsPkt.len);
    LOG_DBG("WS", "Text: %.*s", static_cast<int>(msg.size()), msg.data());

    if (msg.starts_with("START:")) {
      // Reject any START while an upload is already active to prevent
      // leaking the open wsUploadFile handle (owning client re-START included)
      if (wsUploadInProgress) {
        sendWsText(req, "ERROR:Upload already in progress");
        return ESP_OK;
      }

      const auto parsed = WsUploadProtocol::parseStart(msg);
      if (!parsed.valid) {
        LOG_DBG("WS", "START rejected: invalid format '%.*s'", static_cast<int>(msg.size()), msg.data());
        sendWsText(req, "ERROR:Invalid START format");
        return ESP_OK;
      }

      wsUploadFileName = parsed.filename.c_str();
      wsUploadSize = parsed.size;
      wsUploadPath = parsed.path.c_str();
      wsUploadReceived = 0;
      wsLastProgressSent = 0;
      wsUploadStartTime = halMillis();

      // Build file path
      String filePath = wsUploadPath;
      if (!filePath.endsWith("/")) filePath += "/";
      filePath += wsUploadFileName;

      LOG_DBG("WS", "Starting upload: %s (%d bytes) to %s", wsUploadFileName.c_str(), static_cast<int>(wsUploadSize),
              filePath.c_str());

      // Ensure parent directory exists (needed for font uploads to /.crosspoint/fonts/<family>/)
      if (!Storage.exists(wsUploadPath.c_str())) {
        Storage.mkdir(wsUploadPath.c_str());
      }

      // Check if file exists and remove it
      if (Storage.exists(filePath.c_str())) {
        Storage.remove(filePath.c_str());
      }

      // Open file for writing
      if (!Storage.openFileForWrite("WS", filePath, wsUploadFile)) {
        sendWsText(req, "ERROR:Failed to create file");
        wsUploadInProgress = false;
        wsUploadClientFd = -1;
        return ESP_OK;
      }

      // Zero-byte upload: complete immediately without waiting for BIN frames
      if (wsUploadSize == 0) {
        wsUploadFile.close();
        wsLastCompleteName = wsUploadFileName;
        wsLastCompleteSize = 0;
        wsLastCompleteAt = halMillis();
        LOG_DBG("WS", "Zero-byte upload complete: %s", filePath.c_str());
        clearEpubCacheIfNeeded(filePath);
        sendWsText(req, "DONE");
        wsLastProgressSent = 0;
        return ESP_OK;
      }

      // Borrow a 32 KB coalescing buffer from globalScratchArena()
      // for this upload (unbuffered fallback if < 32 KB remains).
      // The remaining ~15 KB stays available for handleGetSettings().
      releaseUploadArenaBuffer(wsUploadWriter, wsArenaMark);
      acquireUploadArenaBuffer(wsUploadWriter, wsArenaMark, /*requireEmpty=*/false);

      wsUploadClientFd = clientFd;
      wsUploadInProgress = true;
      sendWsText(req, "READY");
    }
    return ESP_OK;
  }

  if (wsPkt.type == HTTPD_WS_TYPE_BINARY) {
    if (!wsUploadInProgress || !wsUploadFile || clientFd != wsUploadClientFd) {
      sendWsText(req, "ERROR:No upload in progress");
      return ESP_OK;
    }

    // Write binary data directly to file
    size_t remaining = wsUploadSize - wsUploadReceived;
    if (wsPkt.len > remaining) {
      wsInstance->abortWsUpload("WS");
      sendWsText(req, "ERROR:Upload overflow");
      return ESP_OK;
    }
    auto flushFn = [](const uint8_t* data, size_t len) -> size_t { return wsUploadFile.write(data, len); };
    const bool ok = wsUploadWriter.write(payload.get(), wsPkt.len, flushFn);

    if (!ok) {
      wsInstance->abortWsUpload("WS");
      sendWsText(req, "ERROR:Write failed - disk full?");
      return ESP_OK;
    }

    wsUploadReceived += wsPkt.len;

    // Send progress update (every 64KB or at end)
    if (wsUploadReceived - wsLastProgressSent >= 65536 || wsUploadReceived >= wsUploadSize) {
      String progress = "PROGRESS:" + String(wsUploadReceived) + ":" + String(wsUploadSize);
      sendWsText(req, progress.c_str());
      wsLastProgressSent = wsUploadReceived;
    }

    // Check if upload complete
    if (wsUploadReceived >= wsUploadSize) {
      // Flush any remaining buffered bytes before closing, then
      // rewind the arena mark so the 32 KB buffer is returned.
      const bool flushOk = wsUploadWriter.flush(flushFn);
      if (!flushOk) {
        wsInstance->abortWsUpload("WS");
        sendWsText(req, "ERROR:Write failed - disk full?");
        return ESP_OK;
      }
      releaseUploadArenaBuffer(wsUploadWriter, wsArenaMark);
      wsUploadFile.close();
      wsUploadInProgress = false;
      wsUploadClientFd = -1;

      wsLastCompleteName = wsUploadFileName;
      wsLastCompleteSize = wsUploadSize;
      wsLastCompleteAt = halMillis();

      unsigned long elapsed = halMillis() - wsUploadStartTime;
      float kbps = (elapsed > 0) ? (wsUploadSize / 1024.0) / (elapsed / 1000.0) : 0;

      LOG_DBG("WS", "Upload complete: %s (%d bytes in %lu ms, %.1f KB/s)", wsUploadFileName.c_str(),
              static_cast<int>(wsUploadSize), elapsed, kbps);

      // Clear epub cache to prevent stale metadata issues when overwriting files
      String filePath = wsUploadPath;
      if (!filePath.endsWith("/")) filePath += "/";
      filePath += wsUploadFileName;
      clearEpubCacheIfNeeded(filePath);

      sendWsText(req, "DONE");
      wsLastProgressSent = 0;
    }
    return ESP_OK;
  }

  return ESP_OK;
}

// --- Font management handlers ---

void CrossPointWebServer::handleFontsPage() const {
  sendHtmlContent(server.get(), FontsPageHtml, sizeof(FontsPageHtml));
  LOG_DBG("WEB", "Served fonts page");
}

void CrossPointWebServer::handleFontList() const {
  const auto& families = sdFontSystem.registry().getFamilies();

  JsonDocument doc;
  JsonArray arr = doc["families"].to<JsonArray>();
  doc["maxFamilies"] = SdCardFontRegistry::MAX_SD_FAMILIES;

  for (const auto& family : families) {
    JsonObject fObj = arr.add<JsonObject>();
    fObj["name"] = family.name;

    JsonArray sizes = fObj["sizes"].to<JsonArray>();
    for (uint8_t s : family.availableSizes()) {
      sizes.add(s);
    }

    JsonArray files = fObj["files"].to<JsonArray>();
    for (const auto& file : family.files) {
      JsonObject fileObj = files.add<JsonObject>();
      // Extract filename from full path
      const char* name = strrchr(file.path.c_str(), '/');
      fileObj["name"] = name ? name + 1 : file.path.c_str();

      // Stat the file for size
      FsFile f;
      if (Storage.openFileForRead("WEB", file.path.c_str(), f)) {
        fileObj["size"] = static_cast<unsigned long>(f.size());
        f.close();
      } else {
        fileObj["size"] = 0;
      }
    }
  }

  String json;
  serializeJson(doc, json);
  server->send(200, "application/json", json);
}

void CrossPointWebServer::handleFontUploaded() {
  String family = server->arg("family");
  String file = server->arg("file");

  if (!FontInstaller::isValidFamilyName(family.c_str()) || file.isEmpty() || !file.endsWith(".cpfont")) {
    server->send(400, "application/json", "{\"error\":\"Invalid family or filename\"}");
    return;
  }

  char path[128];
  FontInstaller::buildFontPath(family.c_str(), file.c_str(), path, sizeof(path));

  FontInstaller installer(sdFontSystem.registry());
  if (!installer.validateCpfontFile(path)) {
    Storage.remove(path);
    server->send(400, "application/json", "{\"error\":\"Invalid .cpfont file\"}");
    return;
  }

  installer.refreshRegistry();
  server->send(200, "application/json", "{\"ok\":true}");
  LOG_DBG("WEB", "Font validated and registered: %s", path);
}

void CrossPointWebServer::handleFontDelete() {
  String body = server->arg("plain");
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body);

  if (err || !doc["family"].is<const char*>()) {
    server->send(400, "application/json", "{\"error\":\"Invalid request\"}");
    return;
  }

  const char* familyName = doc["family"];
  FontInstaller installer(sdFontSystem.registry());
  auto result = installer.deleteFamily(familyName);

  if (result == FontInstaller::Error::OK) {
    sdFontSystem.registry().discover();
    server->send(200, "application/json", "{\"ok\":true}");
    LOG_DBG("WEB", "Deleted font family: %s", familyName);
  } else {
    server->send(500, "application/json", "{\"error\":\"Delete failed\"}");
    LOG_ERR("WEB", "Failed to delete font family: %s", familyName);
  }
}

// --- Sleep image management handlers ---

void CrossPointWebServer::handleSleepPage() const {
  sendHtmlContent(server.get(), SleepPageHtml, sizeof(SleepPageHtml));
  LOG_DBG("WEB", "Served sleep page");
}

void CrossPointWebServer::handleSleepImageList() const {
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();

  FsFile dir = Storage.open("/sleep");
  if (dir && dir.isDirectory()) {
    char name[256];
    FsFile file = dir.openNextFile();
    while (file) {
      if (!file.isDirectory()) {
        file.getName(name, sizeof(name));
        if (name[0] != '.' && endsWithIgnoreCase(name, ".bmp")) {
          JsonObject obj = arr.add<JsonObject>();
          obj["name"] = name;
          obj["size"] = file.size();
        }
      }
      file.close();
      yield();
      if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();
      file = dir.openNextFile();
    }
    dir.close();
  }

  String json;
  serializeJson(doc, json);
  server->send(200, "application/json", json);
}

void CrossPointWebServer::handleSleepThumbnail() const {
  String filename = server->arg("file");
  if (filename.isEmpty()) {
    server->send(400, "text/plain", "Missing file parameter");
    return;
  }

  // Sanitize: no path traversal, only allow simple filenames
  if (filename.indexOf("..") >= 0 || filename.indexOf('/') >= 0 || filename.indexOf('\\') >= 0) {
    server->send(400, "text/plain", "Invalid filename");
    return;
  }

  String path = "/sleep/" + filename;
  FsFile file;
  if (!Storage.openFileForRead("WEB", path, file)) {
    server->send(404, "text/plain", "File not found");
    return;
  }

  const size_t fileSize = file.size();
  server->setContentLength(fileSize);
  server->send(200, "image/bmp", "");

  // Stream file in chunks to avoid large RAM allocation
  uint8_t buf[512];
  while (file.available()) {
    const size_t bytesRead = file.read(buf, sizeof(buf));
    if (bytesRead == 0) break;
    server->client().write(buf, bytesRead);
    if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();
  }
  file.close();
}

void CrossPointWebServer::handleSleepDelete() {
  String body = server->arg("plain");
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body);

  if (err || !doc["file"].is<const char*>()) {
    server->send(400, "application/json", "{\"error\":\"Invalid request\"}");
    return;
  }

  const char* filename = doc["file"];

  // Sanitize: no path traversal
  if (strstr(filename, "..") || strchr(filename, '/') || strchr(filename, '\\')) {
    server->send(400, "application/json", "{\"error\":\"Invalid filename\"}");
    return;
  }

  char path[280];
  snprintf(path, sizeof(path), "/sleep/%s", filename);

  if (Storage.exists(path)) {
    Storage.remove(path);
    server->send(200, "application/json", "{\"ok\":true}");
    LOG_DBG("WEB", "Deleted sleep image: %s", path);
  } else {
    server->send(404, "application/json", "{\"error\":\"File not found\"}");
  }
}

// --- WiFi credential management API handlers (CJK) ---

void CrossPointWebServer::handleWifiScan() const {
  LOG_DBG("WEB", "WiFi scan requested");

  // In AP mode we need to briefly enable STA to scan, without tearing down the AP.
  const wifi_mode_t prevMode = EspWifi.getMode();
  if (apMode) {
    EspWifi.mode(WIFI_AP_STA);
    halDelayMs(100);
  }

  // Use async scan to avoid long blocking calls that can trigger task watchdog resets.
  const unsigned long scanStart = halMillis();
  constexpr unsigned long SCAN_TIMEOUT_MS = 20000;
  EspWifi.scanNetworks(/*async=*/true, /*show_hidden=*/false);

  int n = WIFI_SCAN_RUNNING;
  while (n == WIFI_SCAN_RUNNING && (halMillis() - scanStart) < SCAN_TIMEOUT_MS) {
    if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();
    halDelayMs(20);
    n = EspWifi.scanComplete();
  }

  // Restore previous WiFi mode after scan
  if (apMode && prevMode != WIFI_AP_STA) {
    EspWifi.mode(prevMode);
  }

  if (n == WIFI_SCAN_RUNNING) {
    EspWifi.scanDelete();
    server->send(500, "application/json", "{\"error\":\"Scan timeout\"}");
    LOG_ERR("WEB", "WiFi scan timed out after %lu ms", halMillis() - scanStart);
    return;
  }

  if (n < 0) {
    server->send(500, "application/json", "{\"error\":\"Scan failed\"}");
    LOG_ERR("WEB", "WiFi scan failed with code %d", n);
    return;
  }

  // De-duplicate by SSID, keeping the strongest signal
  std::map<String, int> bestIndex;
  for (int i = 0; i < n; i++) {
    const String ssid = EspWifi.SSID(i);
    if (ssid.isEmpty()) continue;  // Skip hidden networks
    auto it = bestIndex.find(ssid);
    if (it == bestIndex.end() || EspWifi.RSSI(i) > EspWifi.RSSI(it->second)) {
      bestIndex[ssid] = i;
    }
  }

  // Build JSON array
  String json = "[";
  bool first = true;
  for (const auto& entry : bestIndex) {
    const int i = entry.second;
    if (!first) json += ",";
    first = false;

    JsonDocument doc;
    doc["ssid"] = EspWifi.SSID(i);
    doc["rssi"] = EspWifi.RSSI(i);
    doc["encrypted"] = (EspWifi.encryptionType(i) != WIFI_AUTH_OPEN);
    doc["saved"] = WIFI_STORE.hasSavedCredential(EspWifi.SSID(i).c_str());

    char buf[256];
    serializeJson(doc, buf, sizeof(buf));
    json += buf;
  }
  json += "]";

  EspWifi.scanDelete();
  server->send(200, "application/json", json);
  LOG_DBG("WEB", "WiFi scan returned %d unique networks", bestIndex.size());
}

void CrossPointWebServer::handleWifiSave() const {
  // Expect JSON body: {"ssid": "...", "password": "..."}
  if (!server->hasArg("plain")) {
    server->send(400, "application/json", "{\"error\":\"Missing request body\"}");
    return;
  }

  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, server->arg("plain"));
  if (err) {
    server->send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
    return;
  }

  const char* ssid = doc["ssid"];
  const char* password = doc["password"];

  if (!ssid || strlen(ssid) == 0) {
    server->send(400, "application/json", "{\"error\":\"SSID is required\"}");
    return;
  }
  if (!password) {
    server->send(400, "application/json", "{\"error\":\"Password is required\"}");
    return;
  }

  // Load existing credentials, add/update, then save
  WIFI_STORE.loadFromFile();
  const bool ok = WIFI_STORE.addCredential(ssid, password);

  if (ok) {
    server->send(200, "application/json", "{\"success\":true}");
    LOG_DBG("WEB", "WiFi credential saved for SSID: %s", ssid);
  } else {
    server->send(500, "application/json", "{\"error\":\"Failed to save credential\"}");
    LOG_ERR("WEB", "Failed to save WiFi credential for SSID: %s", ssid);
  }
}

void CrossPointWebServer::handleWifiList() const {
  WIFI_STORE.loadFromFile();
  const auto& creds = WIFI_STORE.getCredentials();

  String json = "[";
  for (size_t i = 0; i < creds.size(); i++) {
    if (i > 0) json += ",";
    // Only expose SSID, never the password
    json += "{\"ssid\":\"";
    // Escape any quotes in SSID
    String escaped = creds[i].ssid.c_str();
    escaped.replace("\"", "\\\"");
    json += escaped;
    json += "\"}";
  }
  json += "]";

  server->send(200, "application/json", json);
}

void CrossPointWebServer::handleWifiDelete() const {
  if (!server->hasArg("plain")) {
    server->send(400, "application/json", "{\"error\":\"Missing request body\"}");
    return;
  }

  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, server->arg("plain"));
  if (err) {
    server->send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
    return;
  }

  const char* ssid = doc["ssid"];
  if (!ssid || strlen(ssid) == 0) {
    server->send(400, "application/json", "{\"error\":\"SSID is required\"}");
    return;
  }

  WIFI_STORE.loadFromFile();
  const bool ok = WIFI_STORE.removeCredential(ssid);

  if (ok) {
    server->send(200, "application/json", "{\"success\":true}");
    LOG_DBG("WEB", "WiFi credential deleted for SSID: %s", ssid);
  } else {
    server->send(404, "application/json", "{\"error\":\"Credential not found\"}");
  }
}
