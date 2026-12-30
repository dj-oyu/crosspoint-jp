#define HOST_TEST 1

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "network/CaptiveDns.h"

namespace {
int failures = 0;
void check(const bool ok, const std::string& what) {
  if (!ok) {
    std::printf("  FAIL: %s\n", what.c_str());
    ++failures;
  }
}
uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }

std::vector<uint8_t> makeQuery() {
  std::vector<uint8_t> q;
  q.push_back(0x12);
  q.push_back(0x34);  // transaction ID
  q.push_back(0x01);  // flags: RD=1
  q.push_back(0x00);
  q.push_back(0x00);
  q.push_back(0x01);  // QDCOUNT=1
  q.insert(q.end(), {0, 0, 0, 0, 0, 0});  // AN/NS/AR
  const char* labels[] = {"example", "com", nullptr};
  for (const char** l = labels; *l != nullptr; ++l) {
    q.push_back(static_cast<uint8_t>(std::strlen(*l)));
    q.insert(q.end(), *l, *l + std::strlen(*l));
  }
  q.push_back(0);  // root
  q.push_back(0x00);
  q.push_back(0x01);  // QTYPE=A
  q.push_back(0x00);
  q.push_back(0x01);  // QCLASS=IN
  return q;
}
}  // namespace

int main() {
  const auto req = makeQuery();
  uint8_t out[512];
  const size_t n = buildCaptiveDnsResponse(req.data(), req.size(), 192, 168, 4, 1, out, sizeof(out));
  check(n == req.size() + 16, "valid response length");
  if (n == req.size() + 16) {
    check(out[0] == 0x12 && out[1] == 0x34, "transaction ID preserved");
    check((out[2] & 0x80U) != 0, "QR=1");
    check((out[2] & 0x04U) != 0, "AA=1");
    check((out[2] & 0x01U) != 0, "RD copied");
    check((out[2] & 0x02U) == 0, "RA=0");
    check(out[3] == 0x00, "RCODE=0");
    check(rd16(out + 4) == 1, "QDCOUNT=1");
    check(rd16(out + 6) == 1, "ANCOUNT=1");
    check(rd16(out + 8) == 0 && rd16(out + 10) == 0, "NS/AR counts 0");
    check(std::memcmp(out + 12, req.data() + 12, req.size() - 12) == 0, "QNAME/question echoed");
    const uint8_t* ans = out + req.size();
    check(ans[0] == 0xC0 && ans[1] == 0x0C, "pointer compression 0xC0 0x0C");
    check(rd16(ans + 2) == 1 && rd16(ans + 4) == 1, "answer TYPE=A CLASS=IN");
    check(ans[6] == 0 && ans[7] == 0 && ans[8] == 0 && ans[9] == 60, "answer TTL=60");
    check(rd16(ans + 10) == 4, "answer RDLENGTH=4");
    check(ans[12] == 192 && ans[13] == 168 && ans[14] == 4 && ans[15] == 1, "IP bytes");
  }

  // Malformed: QR bit set (a response, not a query).
  auto bad = req;
  bad[2] |= 0x80;
  check(buildCaptiveDnsResponse(bad.data(), bad.size(), 10, 0, 0, 1, out, sizeof(out)) == 0, "QR=1 rejected");
  // Malformed: QDCOUNT=0.
  bad = req;
  bad[4] = 0;
  bad[5] = 0;
  check(buildCaptiveDnsResponse(bad.data(), bad.size(), 10, 0, 0, 1, out, sizeof(out)) == 0, "QDCOUNT=0 rejected");
  // Truncated: header only / cut QNAME / cut QTYPE+QCLASS.
  check(buildCaptiveDnsResponse(req.data(), 12, 10, 0, 0, 1, out, sizeof(out)) == 0, "header-only rejected");
  check(buildCaptiveDnsResponse(req.data(), 15, 10, 0, 0, 1, out, sizeof(out)) == 0, "truncated QNAME rejected");
  check(buildCaptiveDnsResponse(req.data(), req.size() - 1, 10, 0, 0, 1, out, sizeof(out)) == 0,
        "truncated QCLASS rejected");
  check(buildCaptiveDnsResponse(req.data(), 5, 10, 0, 0, 1, out, sizeof(out)) == 0, "short packet rejected");
  check(buildCaptiveDnsResponse(req.data(), req.size(), 10, 0, 0, 1, out, 10) == 0, "small outCap rejected");

  if (failures == 0) {
    std::printf("CaptiveDnsTest: all checks passed\n");
    return 0;
  }
  std::printf("CaptiveDnsTest: %d failure(s)\n", failures);
  return 1;
}
