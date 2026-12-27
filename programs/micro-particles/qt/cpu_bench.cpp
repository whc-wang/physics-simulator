// micro-particles CPU 引擎基准: 2D 引力 (轻粒子) 与 3D 粒子物理模式
// 用法: cpu_bench [threads]  → 每行一个 JSON
#include "sim.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

static unsigned g_rng = 987654321u;
static float urand() {
  g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
  return (float)(g_rng & 0xFFFFFFu) / 16777216.f;
}

int main(int argc, char** argv) {
  const int threads = argc > 1 ? atoi(argv[1]) : 0;
  sim::init(120000);
  if (threads > 0) sim::set_cpu_threads(threads);
  sim::set_light_merge(false);
  // ---- 2D 引力: 纯力 + 积分 (轻粒子不合并) ----
  struct Grav { const char* name; int n; int steps; };
  const Grav gs[] = { {"grav", 2000, 30}, {"grav", 5000, 20}, {"grav", 20000, 15}, {"grav", 100000, 6} };
  for (const Grav& g : gs) {
    g_rng = 987654321u;
    sim::set_particle_mode(false);
    sim::clear();
    std::vector<float> x(g.n), y(g.n), vx(g.n), vy(g.n), m(g.n);
    for (int i = 0; i < g.n; ++i) {
      const double a = urand() * 6.283185307, r = 1.2 * std::sqrt((double)urand());
      x[i] = (float)(r * std::cos(a)); y[i] = (float)(r * std::sin(a));
      vx[i] = 0.05f * (urand() - 0.5f); vy[i] = 0.05f * (urand() - 0.5f);
      m[i] = 0.2f + 0.8f * urand();
    }
    sim::add_bodies(x.data(), y.data(), vx.data(), vy.data(), m.data(), g.n);
    for (int i = 0; i < 2; ++i) sim::step(0.016f, 0.01f, 0.03f);
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < g.steps; ++i) sim::step(0.016f, 0.01f, 0.03f);
    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count() / g.steps;
    const int n = sim::count();
    std::vector<float> rx(n), ry(n), rvx(n), rvy(n), rm(n);
    sim::fetch_all(rx.data(), ry.data(), rvx.data(), rvy.data(), rm.data(), n);
    double sx = 0, sy = 0, svx = 0, svy = 0, sm = 0;
    for (int i = 0; i < n; ++i) { sx += rx[i]; sy += ry[i]; svx += rvx[i]; svy += rvy[i]; sm += rm[i]; }
    sim::Stats st = sim::stats();
    printf("{\"scenario\":\"%s\",\"n\":%d,\"after\":%d,\"steps\":%d,\"ms_per_step\":%.4f,\"mode\":%d,\"sx\":%.6f,\"sy\":%.6f,\"svx\":%.6f,\"svy\":%.6f,\"sm\":%.6f}\n",
           g.name, g.n, n, g.steps, ms, st.mode, sx, sy, svx, svy, sm);
    fflush(stdout);
  }
  // ---- 3D 粒子物理 (库仑/洛伦兹/强/弱): N×N 标量, 小规模 ----
  const int pn[] = { 400, 1200 };
  const int pSteps[] = { 10, 4 };
  for (int k = 0; k < 2; ++k) {
    g_rng = 424242u;
    sim::set_particle_mode(true);
    sim::clear();
    const int n = pn[k];
    std::vector<float> x(n), y(n), z(n), vx(n), vy(n), vz(n), m(n);
    std::vector<int> sp(n), col(n);
    for (int i = 0; i < n; ++i) {
      x[i] = 2.f * (urand() - 0.5f); y[i] = 2.f * (urand() - 0.5f); z[i] = 2.f * (urand() - 0.5f);
      vx[i] = 0.05f * (urand() - 0.5f); vy[i] = 0.05f * (urand() - 0.5f); vz[i] = 0.05f * (urand() - 0.5f);
      const int s = (int)(urand() * 13.f);
      static const float masses[13] = {0.002f, 0.005f, 0.001f, 0.001f, 0.f, 0.f, 0.f, 1.f, 1.f, 1.f, 1.f, 0.002f, 0.005f};
      m[i] = masses[s];
      sp[i] = s; col[i] = (s == 0 || s == 1 || s == 11 || s == 12) ? (i % 3) : -1;
    }
    sim::add_bodies_full3(x.data(), y.data(), z.data(), vx.data(), vy.data(), vz.data(),
                          m.data(), sp.data(), col.data(), n);
    for (int i = 0; i < 1; ++i) sim::step(0.016f, 0.01f, 0.03f);
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < pSteps[k]; ++i) sim::step(0.016f, 0.01f, 0.03f);
    const auto t1 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count() / pSteps[k];
    const int nAfter = sim::count();
    std::vector<float> rx(nAfter), ry(nAfter), rvx(nAfter), rvy(nAfter), rm(nAfter);
    sim::fetch_all(rx.data(), ry.data(), rvx.data(), rvy.data(), rm.data(), nAfter);
    double sx = 0, sy = 0, svx = 0, svy = 0, sm = 0;
    for (int i = 0; i < nAfter; ++i) { sx += rx[i]; sy += ry[i]; svx += rvx[i]; svy += rvy[i]; sm += rm[i]; }
    printf("{\"scenario\":\"particle\",\"n\":%d,\"after\":%d,\"steps\":%d,\"ms_per_step\":%.4f,\"mode\":2,\"sx\":%.6f,\"sy\":%.6f,\"svx\":%.6f,\"svy\":%.6f,\"sm\":%.6f}\n",
           n, nAfter, pSteps[k], ms, sx, sy, svx, svy, sm);
    fflush(stdout);
  }
  sim::shutdown();
  return 0;
}
