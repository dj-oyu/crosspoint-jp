#pragma once

#include <HalStorage.h>
#include "EspHttpServer.h"
#include <esp_http_server.h>
#include <freertos/semphr.h>

#include <memory>
#include <string>
#include <vector>

// Structure to hold file information
struct FileInfo {
  static constexpr size_t NAME_BUFFER_SIZE = 500;
  char name[NAME_BUFFER_SIZE] = {0};
  size_t size = 0;
  bool isEpub = false;
  bool isDirectory = false;
};

class CrossPointWebServer {
 public:
  struct WsUploadStatus {
    bool inProgress = false;
    size_t received = 0;
    size_t total = 0;
    std::string filename;
    std::string lastCompleteName;
    size_t lastCompleteSize = 0;
    unsigned long lastCompleteAt = 0;
  };

  // Used by POST upload handler
  struct UploadState {
    FsFile file;
    String fileName;
    String path = "/";
    size_t size = 0;
    bool success = false;
    String error = "";

    // Upload write buffering is backed by the 32 KB globalScratchArena()
    // slice in CrossPointWebServer.cpp (no heap vector needed here).
    size_t bufferPos = 0;
  } upload;

  CrossPointWebServer();
  ~CrossPointWebServer();

  // Start the web server (call after WiFi is connected)
  void begin();

  // Stop the web server
  void stop();

  // Call this periodically to handle client requests
  void handleClient();

  // Check if server is running
  bool isRunning() const { return running; }

  WsUploadStatus getWsUploadStatus() const;

  // Get the port number
  uint16_t getPort() const { return port; }

 private:
  std::unique_ptr<EspHttpServer> server = nullptr;
  httpd_handle_t wsServer = nullptr;
  bool running = false;
  bool apMode = false;  // true when running in AP mode, false for STA mode
  uint16_t port = 80;
  uint16_t wsPort = 81;  // WebSocket port
  int udpSock = -1;

  // WebSocket upload state
  static esp_err_t wsHandlerCallback(httpd_req_t* req);
  static void wsCloseCallback(httpd_handle_t hd, int sockfd);
  static void sendWsText(httpd_req_t* req, const char* msg);
  void abortWsUpload(const char* tag);

  // File scanning
  void scanFiles(const char* path, const std::function<void(const FileInfo&)>& callback) const;
  String formatFileSize(size_t bytes) const;
  bool isEpubFile(const String& filename) const;

  // Request handlers
  void handleRoot() const;
  void handleJszip() const;
  void handleAozoraEpubJs() const;
  void handleNotFound() const;
  void handleStatus() const;
  void handleFileList() const;
  void handleFileListData() const;
  void handleDownload() const;
  void handleUpload(UploadState& state) const;
  void handleUploadPost(UploadState& state) const;
  void handleCreateFolder() const;
  void handleRename() const;
  void handleMove() const;
  void handleDelete() const;

  // Settings handlers
  void handleSettingsPage() const;
  void handleGetSettings() const;
  void handlePostSettings();

  // Font management handlers
  void handleFontsPage() const;
  void handleFontList() const;
  void handleFontUploaded();
  void handleFontDelete();

  // Sleep image management handlers
  void handleSleepPage() const;
  void handleSleepImageList() const;
  void handleSleepThumbnail() const;
  void handleSleepDelete();

  // WiFi credential management (CJK)
  void handleWifiScan() const;
  void handleWifiSave() const;
  void handleWifiList() const;
  void handleWifiDelete() const;
};
