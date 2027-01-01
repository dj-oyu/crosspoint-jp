#pragma once

#include <cctype>
#include <string>

namespace FsHelpers {

// ファイル名の並び順。数字は数として比べ（"2" < "10"）、大文字小文字は区別しない。
// ファイル一覧と「次の本」で同じ並びになるよう、両方がこれを使う。
// 表記だけが違う名前（"a1" と "a01" など）も、必ずどちらかを先にする。
inline bool fileNameLess(const std::string& a, const std::string& b) {
  const auto isDigit = [](const char c) { return c >= '0' && c <= '9'; };
  const auto lower = [](const char c) { return std::tolower(static_cast<unsigned char>(c)); };
  const char* s1 = a.c_str();
  const char* s2 = b.c_str();

  while (*s1 && *s2) {
    if (isDigit(*s1) && isDigit(*s2)) {
      while (*s1 == '0') s1++;
      while (*s2 == '0') s2++;
      int len1 = 0, len2 = 0;
      while (isDigit(s1[len1])) len1++;
      while (isDigit(s2[len2])) len2++;
      if (len1 != len2) return len1 < len2;
      for (int i = 0; i < len1; i++) {
        if (s1[i] != s2[i]) return s1[i] < s2[i];
      }
      s1 += len1;
      s2 += len2;
    } else {
      const int c1 = lower(*s1);
      const int c2 = lower(*s2);
      if (c1 != c2) return c1 < c2;
      s1++;
      s2++;
    }
  }

  if (!*s1 && !*s2) return a < b;
  return !*s1;
}

}  // namespace FsHelpers
