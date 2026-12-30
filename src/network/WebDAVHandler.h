#pragma once

#include <HalStorage.h>
#include "EspHttpServer.h"

class WebDAVHandler : public RequestHandler {
 public:
  // RequestHandler interface
  bool canHandle(EspHttpServer& server, HTTPMethod method, const String& uri) override;
  bool canRaw(EspHttpServer& server, const String& uri) override;
  void raw(EspHttpServer& server, const String& uri, HTTPRaw& raw) override;
  bool handle(EspHttpServer& server, HTTPMethod method, const String& uri) override;

 private:
  // PUT streaming state (raw() is called in chunks)
  FsFile _putFile;
  String _putPath;
  bool _putOk = false;
  bool _putExisted = false;

  // WebDAV method handlers
  void handleOptions(EspHttpServer& s);
  void handlePropfind(EspHttpServer& s);
  void handleGet(EspHttpServer& s);
  void handleHead(EspHttpServer& s);
  void handlePut(EspHttpServer& s);
  void handleDelete(EspHttpServer& s);
  void handleMkcol(EspHttpServer& s);
  void handleMove(EspHttpServer& s);
  void handleCopy(EspHttpServer& s);
  void handleLock(EspHttpServer& s);
  void handleUnlock(EspHttpServer& s);

  // Utilities
  String getRequestPath(EspHttpServer& s) const;
  String getDestinationPath(EspHttpServer& s) const;
  void urlEncodePath(const String& path, String& out) const;
  bool isProtectedPath(const String& path) const;
  int getDepth(EspHttpServer& s) const;
  bool getOverwrite(EspHttpServer& s) const;
  void clearEpubCacheIfNeeded(const String& path) const;
  void sendPropEntry(EspHttpServer& s, const String& href, bool isDir, size_t size, const String& lastModified) const;
  String getMimeType(const String& path) const;
};
