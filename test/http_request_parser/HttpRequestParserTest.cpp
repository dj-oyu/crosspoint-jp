#include "../../src/network/HttpRequestParser.h"

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {
int failures = 0;
void check(bool cond, const char* name) {
  if (!cond) {
    std::cerr << "FAIL: " << name << '\n';
    ++failures;
  }
}
void checkStr(const std::string& got, const std::string& want, const char* name) {
  if (got != want) {
    std::cerr << "FAIL: " << name << " got='" << got << "' want='" << want << "'\n";
    ++failures;
  }
}
using HttpRequestParser::StreamingMultipartParser;

std::string collect(const std::string& body, const std::string& boundary, size_t chunkSize) {
  StreamingMultipartParser parser(boundary);
  std::string filename;
  std::string data;
  int starts = 0, ends = 0;
  parser.onFileStart = [&](const std::string& fn) { filename = fn; ++starts; };
  parser.onFileData = [&](const uint8_t* d, size_t len) { data.append(reinterpret_cast<const char*>(d), len); };
  parser.onFileEnd = [&] { ++ends; };
  if (chunkSize == 0) {
    parser.feed(body.data(), body.size());
  } else {
    for (size_t i = 0; i < body.size(); i += chunkSize) {
      parser.feed(body.data() + i, std::min(chunkSize, body.size() - i));
    }
  }
  parser.finish();
  if (starts != 1 || ends != 1) {
    std::cerr << "FAIL: multipart callback counts starts=" << starts << " ends=" << ends << '\n';
    ++failures;
  }
  return data + '\x1f' + filename;
}
}  // namespace

int main() {
  using HttpRequestParser::extractMultipartBoundary;
  using HttpRequestParser::parseQueryArgs;
  using HttpRequestParser::urlDecode;

  checkStr(urlDecode("hello%20world"), "hello world", "urlDecode %20");
  checkStr(urlDecode("a+b"), "a b", "urlDecode plus to space");
  checkStr(urlDecode("a+b", false), "a+b", "urlDecode path plus preserved");
  checkStr(urlDecode("%41%42"), "AB", "urlDecode %41%42");
  checkStr(urlDecode("100%"), "100%", "urlDecode trailing %");
  checkStr(urlDecode("x%2"), "x%2", "urlDecode incomplete %");
  checkStr(urlDecode(""), "", "urlDecode empty");

  auto args = parseQueryArgs("a=1&b=hello%20world&c");
  check(args.size() == 3, "parseQueryArgs size");
  if (args.size() == 3) {
    check(args[0] == std::make_pair(std::string("a"), std::string("1")), "parseQueryArgs a=1");
    check(args[1] == std::make_pair(std::string("b"), std::string("hello world")), "parseQueryArgs b decoded");
    check(args[2] == std::make_pair(std::string("c"), std::string("")), "parseQueryArgs bare key");
  }
  check(parseQueryArgs("").empty(), "parseQueryArgs empty");
  check(parseQueryArgs("a=1&a=2").size() == 2, "parseQueryArgs duplicate keys kept");

  checkStr(extractMultipartBoundary("multipart/form-data; boundary=----WebKitFormBoundary"), "----WebKitFormBoundary", "boundary unquoted");
  checkStr(extractMultipartBoundary("multipart/form-data; boundary=\"abc123\""), "abc123", "boundary quoted");
  checkStr(extractMultipartBoundary("multipart/form-data; charset=utf-8; boundary=xyz"), "xyz", "boundary after other params");
  checkStr(extractMultipartBoundary("text/plain"), "", "boundary absent");

  const std::string body =
      "--BOUNDARY\r\n"
      "Content-Disposition: form-data; name=\"file\"; filename=\"hello.txt\"\r\n"
      "Content-Type: text/plain\r\n"
      "\r\n"
      "line1\r\nline2\r\n--BOUNDARY--\r\n";
  for (size_t chunk : {static_cast<size_t>(0), static_cast<size_t>(1), static_cast<size_t>(7), static_cast<size_t>(64)}) {
    std::string result = collect(body, "BOUNDARY", chunk);
    checkStr(result, "line1\r\nline2\x1fhello.txt", chunk == 0 ? "multipart single chunk" : "multipart chunked");
  }

  // CRLF preservation inside file content, including a fake boundary prefix.
  const std::string body2 = "--B\r\nContent-Disposition: form-data; name=\"f\"; filename=\"x.bin\"\r\n\r\nabc\r\n--BXdef\r\n--B--";
  for (size_t chunk : {static_cast<size_t>(0), static_cast<size_t>(1), static_cast<size_t>(3)}) {
    checkStr(collect(body2, "B", chunk), "abc\r\n--BXdef\x1fx.bin", "multipart CRLF preserved");
  }

  // Non-file field before the file part.
  const std::string body3 =
      "--B\r\nContent-Disposition: form-data; name=\"field\"\r\n\r\nvalue\r\n"
      "--B\r\nContent-Disposition: form-data; name=\"file\"; filename=\"second.txt\"\r\n\r\nDATA\r\n--B--";
  checkStr(collect(body3, "B", 0), "DATA\x1fsecond.txt", "multipart skips non-file field");
  checkStr(collect(body3, "B", 1), "DATA\x1fsecond.txt", "multipart skips non-file field 1-byte");

  if (failures == 0) std::cout << "All HttpRequestParser tests passed\n";
  return failures == 0 ? 0 : 1;
}
