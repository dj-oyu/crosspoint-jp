#pragma once

#include <cstddef>
#include <cstdint>

inline size_t buildCaptiveDnsResponse(const uint8_t* req, size_t reqLen, uint8_t ip0, uint8_t ip1, uint8_t ip2,
                                       uint8_t ip3, uint8_t* out, size_t outCap) {
  if (req == nullptr || out == nullptr || reqLen < 12) {
    return 0;
  }
  // QR bit must be 0 (query).
  if ((req[2] & 0x80U) != 0U) {
    return 0;
  }
  const uint16_t qdCount = static_cast<uint16_t>((req[4] << 8) | req[5]);
  if (qdCount < 1) {
    return 0;
  }
  // Validate QNAME label sequence and locate QTYPE/QCLASS (4 bytes).
  size_t pos = 12;
  while (true) {
    if (pos >= reqLen) {
      return 0;
    }
    const uint8_t labelLen = req[pos];
    if (labelLen == 0) {
      ++pos;
      break;
    }
    if ((labelLen & 0xC0U) != 0U) {
      return 0;  // Compression pointers are not valid in a query.
    }
    if (pos + 1 + labelLen > reqLen) {
      return 0;
    }
    pos += 1 + labelLen;
  }
  if (pos + 4 > reqLen) {
    return 0;
  }
  const size_t questionEnd = pos + 4;

  const size_t answerLen = 16;
  if (outCap < questionEnd + answerLen) {
    return 0;
  }

  out[0] = req[0];
  out[1] = req[1];
  // Flags: QR(1) OPCODE(4) AA(1) TC(1) RD(1) RA(1) Z(3) RCODE(4).
  // Preserve OPCODE (0x78) and RD (0x01), set QR (0x80) and AA (0x04),
  // clear TC/RA/Z/RCODE.
  out[2] = static_cast<uint8_t>((req[2] & 0x79U) | 0x84U);
  out[3] = 0x00;
  out[4] = 0x00;
  out[5] = 0x01;  // QDCOUNT=1
  out[6] = 0x00;
  out[7] = 0x01;  // ANCOUNT=1
  out[8] = 0x00;
  out[9] = 0x00;  // NSCOUNT=0
  out[10] = 0x00;
  out[11] = 0x00;  // ARCOUNT=0

  // Echo the Question section verbatim.
  for (size_t i = 12; i < questionEnd; ++i) {
    out[i] = req[i];
  }

  size_t p = questionEnd;
  out[p++] = 0xC0;  // Name pointer -> offset 12 (question).
  out[p++] = 0x0C;
  out[p++] = 0x00;
  out[p++] = 0x01;  // TYPE=A
  out[p++] = 0x00;
  out[p++] = 0x01;  // CLASS=IN
  out[p++] = 0x00;
  out[p++] = 0x00;
  out[p++] = 0x00;
  out[p++] = 0x3C;  // TTL=60
  out[p++] = 0x00;
  out[p++] = 0x04;  // RDLENGTH=4
  out[p++] = ip0;
  out[p++] = ip1;
  out[p++] = ip2;
  out[p++] = ip3;
  return p;
}

#if !defined(HOST_TEST)
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>

class CaptiveDnsServer {
 public:
  CaptiveDnsServer() = default;
  ~CaptiveDnsServer() { stop(); }

  CaptiveDnsServer(const CaptiveDnsServer&) = delete;
  CaptiveDnsServer& operator=(const CaptiveDnsServer&) = delete;

  bool start(uint16_t port, uint8_t ip0, uint8_t ip1, uint8_t ip2, uint8_t ip3) {
    if (_sock >= 0) {
      return true;
    }
    _port = port;
    _ip[0] = ip0;
    _ip[1] = ip1;
    _ip[2] = ip2;
    _ip[3] = ip3;

    const int sock = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
      return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (::bind(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
      ::close(sock);
      return false;
    }
    // Non-blocking so processNextRequest() never stalls the main loop.
    const int flags = ::fcntl(sock, F_GETFL, 0);
    if (flags >= 0) {
      ::fcntl(sock, F_SETFL, flags | O_NONBLOCK);
    }
    _sock = sock;
    return true;
  }

  void processNextRequest() {
    if (_sock < 0) {
      return;
    }
    uint8_t req[512];
    sockaddr_in from{};
    socklen_t fromLen = sizeof(from);
    const ssize_t n = ::recvfrom(_sock, req, sizeof(req), 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
    if (n <= 0) {
      return;
    }
    uint8_t out[512];
    const size_t outLen = buildCaptiveDnsResponse(req, static_cast<size_t>(n), _ip[0], _ip[1], _ip[2], _ip[3], out,
                                                   sizeof(out));
    if (outLen == 0) {
      return;
    }
    ::sendto(_sock, out, outLen, 0, reinterpret_cast<const sockaddr*>(&from), fromLen);
  }

  void stop() {
    if (_sock >= 0) {
      ::close(_sock);
      _sock = -1;
    }
  }

 private:
  int _sock = -1;
  uint16_t _port = 53;
  uint8_t _ip[4] = {0, 0, 0, 0};
};
#endif  // !defined(HOST_TEST)
