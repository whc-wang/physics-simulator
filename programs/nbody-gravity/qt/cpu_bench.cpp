// CPU 引擎优化挡位基准 (构建时用 g++ 直接编译 sim_cpu.cpp)
// 输出 JSON 行: {"scenario":...,"n":...,"steps":...,"ms_per_step":...,"checksum":...}
// 用于比较不同优化挡位的性能与数值一致性 (checksum 应与 -O2 基线一致到误差范围内)。
#include "sim.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static unsigned g_rng = 123456789u;
static float urand() {
  g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
  return (float)(g_rng & 0xFFFFFFu) / 16777216.f;
}

struct Scenario { const char* name; int n; int steps; bool disc; };

int main(int argc, char** argv) {
  int threads = 0;
  if (argc > 1) threads = atoi(argv[1]);
  std::vector<Scenario> scens = {
    {"direct", 2000, 30, true},
    {"direct", 5000, 20, true},
    {"bh", 20000, 15, true},
    {"bh", 100000, 8, true},
  };
  const int maxN = 100000;
  sim::init(maxN);
  if (threads > 0) sim::set_cpu_threads(threads);
  sim::set_light_merge(false);   // 轻粒子不合并: 只测力积分
  for (const Scenario& sc : scens) {
    g_rng = 123456789u;
    sim::clear();
    std::vector<float> x(sc.n), y(sc.n), vx(sc.n), vy(sc.n), m(sc.n);
    for (int i = 0; i < sc.n; ++i) {
      const double a = urand() * 6.283185307, r = 1.2 * std::sqrt((double)urand());
      x[i] = (float)(r * std::cos(a)); y[i] = (float)(r * std::sin(a));
      vx[i] = 0.05f * (urand() - 0.5f); vy[i] = 0.05f * (urand() - 0.5f);
      m[i] = 0.2f + 0.8f * urand();   // 轻粒子: 不参与合并, 只测力与积分
    }
    sim::add_bodies(x.data(), y.data(), vx.data(), vy.data(), m.data(), sc.n);
    for (int i = 0; i < 2; ++i) sim::step(0.016f, 0.01f, 0.03f);
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < sc.steps; ++i) sim::step(0.016f, 0.01f, 0.03f);
    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count() / sc.steps;
    const int n = sim::count();
    std::vector<float> rx(n), ry(n), rvx(n), rvy(n), rm(n);
    sim::fetch_all(rx.data(), ry.data(), rvx.data(), rvy.data(), rm.data(), n);
    double sx = 0, sy = 0, svx = 0, svy = 0, sm = 0;
    for (int i = 0; i < n; ++i) {
      sx += rx[i]; sy += ry[i]; svx += rvx[i]; svy += rvy[i]; sm += rm[i];
    }
    sim::Stats st = sim::stats();
    printf("{\"scenario\":\"%s\",\"n\":%d,\"after\":%d,\"steps\":%d,\"ms_per_step\":%.4f,\"mode\":%d,\"sx\":%.6f,\"sy\":%.6f,\"svx\":%.6f,\"svy\":%.6f,\"sm\":%.6f}\n",
           sc.name, sc.n, n, sc.steps, ms, st.mode, sx, sy, svx, svy, sm);
    fflush(stdout);
  }
  sim::shutdown();
  return 0;
}
