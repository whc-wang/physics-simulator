#pragma once
// 统一的安全输入解析辅助 (避免 strtod/atoi/lround 溢出与 NaN/Inf 输入 UB)
#include <cerrno>
#include <cmath>
#include <cstdlib>

namespace ps {

inline bool parse_finite_double(const char* s, double& out) {
  if (!s || !*s) return false;
  errno = 0;
  char* endp = nullptr;
  const double v = strtod(s, &endp);
  if (errno == ERANGE || endp == s || *endp != '\0' || !std::isfinite(v)) return false;
  out = v;
  return true;
}

inline bool parse_bounded_arg(const char* s, double lo, double hi, double& out) {
  double v = 0;
  if (!parse_finite_double(s, v) || v < lo || v > hi) return false;
  out = v;
  return true;
}

} // namespace ps
