// 流体力学（粒子模拟）· CPU 引擎 (PBF 位置动力学 + 均匀网格邻域搜索 + OpenMP)
// 与 sim.h 定义相同的 sim:: API; 由 build.sh / CMake 编译为 fluid-particles-cpu。
#include "sim.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

#include <omp.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

constexpr float PI_F = 3.14159265358979323846f;
constexpr float H = sim::kH;
constexpr float H2 = H * H;
constexpr float H5 = H * H * H * H * H;
constexpr float H8 = H2 * H2 * H2 * H2;
constexpr float POLY6_C = 4.f / (PI_F * H8);        // 2D poly6 核归一化
constexpr float SPIKY_C = 30.f / (PI_F * H5);       // 2D spiky 梯度系数: |∇W| = C·(h-r)²
constexpr float WALL_MARGIN = 0.0035f;              // 墙面留白 (粒子半径量级)
constexpr float PBF_EPS = 100.0f;                   // 拉格朗日乘子正则项 (与 |∇C|² 同量纲)
constexpr float PBF_SCORR_K = 0.0f;                 // 抗拉不稳定修正 (压缩-only 约束无需 s_corr)
constexpr int SUBSTEPS = 2;                         // 每帧子步数
constexpr float MAX_SPEED = 12.0f;                  // 速度安全上限 (防止密集反弹时数值加热)

using Clock = std::chrono::steady_clock;

std::vector<float> X, Y, VX, VY;      // 位置 / 速度
std::vector<float> PX, PY;            // PBF 迭代后的预测位置
std::vector<float> PX0, PY0;          // 本子步含壁面反弹的初始预测位置 (用于速度还原)
std::vector<float> RHO, LAMBDA;       // 密度 / 拉格朗日乘子
std::vector<float> DX, DY;            // 位置修正
std::vector<float> VX2, VY2;          // XSPH 临时缓冲
int g_maxN = 0, g_n = 0;

float g_gravity = 9.8f;
float g_viscosity = 0.08f;
float g_restitution = 0.55f;
int g_iterations = 3;
int g_threads = 0;
bool g_autoThreads = false;
float g_rho0 = 0.f;
float g_stepMs = 0.f;
float g_maxSpeed = 0.f;
int g_bad = 0;

// 均匀网格 (单元边长 = 光滑半径 H)
int g_nx = 0, g_ny = 0, g_cells = 0;
std::vector<int> g_cellStart, g_cellCursor, g_cellOf, g_sorted;

inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

inline float Wpoly(float r2) {
  if (r2 >= H2) return 0.f;
  const float d = H2 - r2;
  return POLY6_C * d * d * d;
}

// ∇W(x_i - x_j): 指向 j 一侧 (W 随 r 递减)
inline void gradW(float dx, float dy, float r2, float& gx, float& gy) {
  gx = 0.f; gy = 0.f;
  if (r2 >= H2 || r2 < 1e-12f) return;
  const float r = std::sqrt(r2);
  const float hr = H - r;
  const float c = -SPIKY_C * hr * hr / r;
  gx = c * dx; gy = c * dy;
}

void ensureThreads() {
  if (g_threads > 0) return;
  int n = omp_get_num_procs();
  if (n < 1) n = 1;
  if (n > 1024) n = 1024;
  g_threads = n;
  omp_set_num_threads(n);
}

// 静止密度: 三角晶格 (间距 kSpacing) 中心粒子的核加权密度
void computeRestDensity() {
  const float S = sim::kSpacing;
  const float rowH = S * 0.8660254037844386f;
  float sum = 0.f;
  for (int j = -4; j <= 4; ++j) {
    const float y = j * rowH;
    const float xoff = (j & 1) ? 0.5f * S : 0.f;
    for (int k = -5; k <= 5; ++k) {
      const float x = k * S + xoff;
      sum += Wpoly(x * x + y * y);
    }
  }
  g_rho0 = sum > 0.f ? sum : 1.f;
}

// 计数排序建格: cellStart[c]..cellStart[c+1] 为该单元粒子在 sorted 中的区间
void buildGrid() {
  g_nx = (int)std::ceil((sim::kXMax - sim::kXMin) / H);
  g_ny = (int)std::ceil((sim::kYMax - sim::kYMin) / H);
  g_cells = g_nx * g_ny;
  g_cellStart.assign((size_t)g_cells + 1, 0);
  for (int i = 0; i < g_n; ++i) {
    int cx = (int)((PX[i] - sim::kXMin) / H);
    int cy = (int)((PY[i] - sim::kYMin) / H);
    if (cx < 0) cx = 0; else if (cx >= g_nx) cx = g_nx - 1;
    if (cy < 0) cy = 0; else if (cy >= g_ny) cy = g_ny - 1;
    const int c = cy * g_nx + cx;
    g_cellOf[i] = c;
    ++g_cellStart[c + 1];
  }
  for (int c = 0; c < g_cells; ++c) g_cellStart[c + 1] += g_cellStart[c];
  g_cellCursor = g_cellStart;
  for (int i = 0; i < g_n; ++i) g_sorted[g_cellCursor[g_cellOf[i]]++] = i;
}

// 一个子步: 预测 -> PBF 密度约束迭代 -> 速度更新 -> XSPH 黏性 -> 提交位置
void substep(float h) {
  // 1) 施加重力并预测位置; 穿过壁面时镜像反射并按弹性系数反弹法向速度
  const float xlo = sim::kXMin + WALL_MARGIN, xhi = sim::kXMax - WALL_MARGIN;
  const float ylo = sim::kYMin + WALL_MARGIN, yhi = sim::kYMax - WALL_MARGIN;
  #pragma omp parallel for schedule(static)
  for (int i = 0; i < g_n; ++i) {
    float vx = VX[i], vy = VY[i] - g_gravity * h;
    float px = X[i] + vx * h;
    float py = Y[i] + vy * h;
    if (px < xlo) { px = 2.f * xlo - px; vx = -vx * g_restitution; }
    else if (px > xhi) { px = 2.f * xhi - px; vx = -vx * g_restitution; }
    if (py < ylo) { py = 2.f * ylo - py; vy = -vy * g_restitution; }
    else if (py > yhi) { py = 2.f * yhi - py; vy = -vy * g_restitution; }
    px = clampf(px, xlo, xhi);
    py = clampf(py, ylo, yhi);
    VX[i] = vx; VY[i] = vy;
    PX[i] = PX0[i] = px; PY[i] = PY0[i] = py;
  }

  const float invRho0 = 1.f / g_rho0;
  const float invRho02 = invRho0 * invRho0;
  const float w0 = Wpoly(0.f);
  const float wq = Wpoly(0.04f * H2);   // Δq = 0.2H 处的核值 (s_corr 归一化)
  const float scorrScale = (wq > 1e-12f) ? (PBF_SCORR_K / (wq * wq * wq * wq)) : 0.f;

  // 2) 位置动力学约束迭代
  for (int iter = 0; iter < g_iterations; ++iter) {
    // 每轮修正都会移动粒子, 重建网格以保证邻域和 cellOf 一致
    buildGrid();
    // 2a) 密度 + 约束梯度平方和 -> lambda
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < g_n; ++i) {
      const float xi = PX[i], yi = PY[i];
      const int ci = g_cellOf[i];
      const int cx = ci % g_nx, cy = ci / g_nx;
      float rho = w0;
      float gsx = 0.f, gsy = 0.f, sg2 = 0.f;
      for (int oy = -1; oy <= 1; ++oy) {
        const int yy = cy + oy;
        if (yy < 0 || yy >= g_ny) continue;
        for (int ox = -1; ox <= 1; ++ox) {
          const int xx = cx + ox;
          if (xx < 0 || xx >= g_nx) continue;
          const int c = yy * g_nx + xx;
          for (int k = g_cellStart[c]; k < g_cellStart[c + 1]; ++k) {
            const int j = g_sorted[k];
            if (j == i) continue;
            const float dx = xi - PX[j], dy = yi - PY[j];
            const float r2 = dx * dx + dy * dy;
            if (r2 >= H2) continue;
            rho += Wpoly(r2);
            float gx, gy;
            gradW(dx, dy, r2, gx, gy);
            gsx += gx; gsy += gy;
            sg2 += gx * gx + gy * gy;
          }
        }
      }
      RHO[i] = rho;
      const float C = rho * invRho0 - 1.f;
      if (C > 0.f) {
        // 仅处理压缩约束 (C>0), 避免自由表面被拉聚; 正则项防止远距离邻居导致乘子爆炸
        const float denom = (gsx * gsx + gsy * gsy + sg2) * invRho02 + PBF_EPS;
        LAMBDA[i] = -C / denom;
      } else {
        LAMBDA[i] = 0.f;
      }
    }

    // 2b) 位置修正 Δp_i = (1/rho0) Σ_j (λ_i + λ_j + s_corr) ∇W_ij
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < g_n; ++i) {
      const float xi = PX[i], yi = PY[i];
      const int ci = g_cellOf[i];
      const int cx = ci % g_nx, cy = ci / g_nx;
      const float li = LAMBDA[i];
      float ddx = 0.f, ddy = 0.f;
      for (int oy = -1; oy <= 1; ++oy) {
        const int yy = cy + oy;
        if (yy < 0 || yy >= g_ny) continue;
        for (int ox = -1; ox <= 1; ++ox) {
          const int xx = cx + ox;
          if (xx < 0 || xx >= g_nx) continue;
          const int c = yy * g_nx + xx;
          for (int k = g_cellStart[c]; k < g_cellStart[c + 1]; ++k) {
            const int j = g_sorted[k];
            if (j == i) continue;
            const float dx = xi - PX[j], dy = yi - PY[j];
            const float r2 = dx * dx + dy * dy;
            if (r2 >= H2) continue;
            float gx, gy;
            gradW(dx, dy, r2, gx, gy);
            const float w = Wpoly(r2);
            // s_corr 为负值 (人工斥力), 防止粒子聚团 (PBF tensile instability)
            const float sc = -scorrScale * w * w * w * w;
            const float coef = li + LAMBDA[j] + sc;
            ddx += coef * gx;
            ddy += coef * gy;
          }
        }
      }
      DX[i] = ddx * invRho0;
      DY[i] = ddy * invRho0;
      // 限制单轮位移, 防止深度重叠时修正过大导致数值爆炸
      const float len2 = DX[i] * DX[i] + DY[i] * DY[i];
      const float maxDp = 0.35f * sim::kSpacing;
      if (len2 > maxDp * maxDp) {
        const float sc = maxDp / std::sqrt(len2);
        DX[i] *= sc; DY[i] *= sc;
      }
    }

    // 2c) 应用修正并约束到容器内
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < g_n; ++i) {
      float px = PX[i] + DX[i];
      float py = PY[i] + DY[i];
      px = clampf(px, sim::kXMin + WALL_MARGIN, sim::kXMax - WALL_MARGIN);
      py = clampf(py, sim::kYMin + WALL_MARGIN, sim::kYMax - WALL_MARGIN);
      PX[i] = px; PY[i] = py;
    }
  }

  // 3) 速度 = 反弹后的预测速度 + PBF 约束带来的修正速度
  //    (未碰壁时 PX0 = X + V*h, 与 (PX - X)/h 完全等价; 碰壁时保留反弹速度)
  #pragma omp parallel for schedule(static)
  for (int i = 0; i < g_n; ++i) {
    float vx = VX[i] + (PX[i] - PX0[i]) / h;
    float vy = VY[i] + (PY[i] - PY0[i]) / h;
    const float v2 = vx * vx + vy * vy;
    if (v2 > MAX_SPEED * MAX_SPEED) {
      const float sc = MAX_SPEED / std::sqrt(v2);
      vx *= sc; vy *= sc;
    }
    VX[i] = vx; VY[i] = vy;
  }

  // 4) XSPH 黏性: v_i += c/rho0 * Σ_j (v_j - v_i) W(r_ij)
  if (g_viscosity > 0.f) {
    buildGrid();   // 用修正后的位置重建网格
    const float kv = g_viscosity * invRho0;
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < g_n; ++i) {
      const float xi = PX[i], yi = PY[i];
      const int ci = g_cellOf[i];
      const int cx = ci % g_nx, cy = ci / g_nx;
      float ax = 0.f, ay = 0.f;
      for (int oy = -1; oy <= 1; ++oy) {
        const int yy = cy + oy;
        if (yy < 0 || yy >= g_ny) continue;
        for (int ox = -1; ox <= 1; ++ox) {
          const int xx = cx + ox;
          if (xx < 0 || xx >= g_nx) continue;
          const int c = yy * g_nx + xx;
          for (int k = g_cellStart[c]; k < g_cellStart[c + 1]; ++k) {
            const int j = g_sorted[k];
            if (j == i) continue;
            const float dx = xi - PX[j], dy = yi - PY[j];
            const float r2 = dx * dx + dy * dy;
            if (r2 >= H2) continue;
            const float w = Wpoly(r2);
            ax += (VX[j] - VX[i]) * w;
            ay += (VY[j] - VY[i]) * w;
          }
        }
      }
      VX2[i] = VX[i] + kv * ax;
      VY2[i] = VY[i] + kv * ay;
    }
    VX.swap(VX2); VY.swap(VY2);
  }

  // 5) 提交位置
  #pragma omp parallel for schedule(static)
  for (int i = 0; i < g_n; ++i) { X[i] = PX[i]; Y[i] = PY[i]; }
}

float max_speed_impl() {
  float m2 = 0.f;
  for (int i = 0; i < g_n; ++i) {
    const float v2 = VX[i] * VX[i] + VY[i] * VY[i];
    if (v2 > m2) m2 = v2;
  }
  return std::sqrt(m2);
}

} // namespace

namespace sim {

void init(int maxN) {
  if (maxN < 1) maxN = 1;
  g_maxN = maxN; g_n = 0;
  X.assign(maxN, 0.f); Y.assign(maxN, 0.f);
  VX.assign(maxN, 0.f); VY.assign(maxN, 0.f);
  PX.assign(maxN, 0.f); PY.assign(maxN, 0.f);
  PX0.assign(maxN, 0.f); PY0.assign(maxN, 0.f);
  RHO.assign(maxN, 0.f); LAMBDA.assign(maxN, 0.f);
  DX.assign(maxN, 0.f); DY.assign(maxN, 0.f);
  VX2.assign(maxN, 0.f); VY2.assign(maxN, 0.f);
  g_cellOf.assign(maxN, 0);
  g_sorted.assign(maxN, 0);
  if (g_rho0 <= 0.f) computeRestDensity();
  ensureThreads();
}

void shutdown() {
  X.clear(); Y.clear(); VX.clear(); VY.clear(); PX.clear(); PY.clear(); PX0.clear(); PY0.clear();
  RHO.clear(); LAMBDA.clear(); DX.clear(); DY.clear(); VX2.clear(); VY2.clear();
  g_cellOf.clear(); g_sorted.clear();
  g_cellStart.clear(); g_cellCursor.clear();
  g_n = 0; g_maxN = 0;
}

void clear() { g_n = 0; g_bad = 0; g_maxSpeed = 0.f; g_stepMs = 0.f; }

int max_bodies() { return g_maxN; }
int count() { return g_n; }

long long engine_max_bodies() {
  long long cap = 200000;
#ifdef _WIN32
  MEMORYSTATUSEX ms{};
  ms.dwLength = sizeof(ms);
  if (GlobalMemoryStatusEx(&ms)) cap = (long long)(ms.ullAvailPhys / 160ULL);
#else
  const long long pages = sysconf(_SC_AVPHYS_PAGES);
  const long long psz = sysconf(_SC_PAGESIZE);
  if (pages > 0 && psz > 0) cap = (pages * psz) / 160;
#endif
  if (cap < 65536) cap = 65536;
  if (cap > 2000000) cap = 2000000;
  return cap;
}

int add_body(float x, float y, float vx, float vy) {
  if (g_n >= g_maxN) return 0;
  if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(vx) || !std::isfinite(vy)) return 0;
  X[g_n] = clampf(x, kXMin + WALL_MARGIN, kXMax - WALL_MARGIN);
  Y[g_n] = clampf(y, kYMin + WALL_MARGIN, kYMax - WALL_MARGIN);
  VX[g_n] = vx; VY[g_n] = vy;
  RHO[g_n] = 0.f;
  ++g_n;
  return 1;
}

int add_bodies(const float* x, const float* y, const float* vx, const float* vy, int count) {
  if (!x || !y || !vx || !vy || count <= 0) return 0;
  int added = 0;
  for (int i = 0; i < count && g_n < g_maxN; ++i) added += add_body(x[i], y[i], vx[i], vy[i]);
  return added;
}

void set_gravity(float g) { g_gravity = std::isfinite(g) ? clampf(g, 0.f, 100.f) : 9.8f; }
float gravity() { return g_gravity; }
void set_viscosity(float v) { g_viscosity = std::isfinite(v) ? clampf(v, 0.f, 1.f) : 0.08f; }
float viscosity() { return g_viscosity; }
void set_restitution(float e) { g_restitution = std::isfinite(e) ? clampf(e, 0.f, 1.f) : 0.55f; }
float restitution() { return g_restitution; }
void set_iterations(int iters) { g_iterations = std::max(1, std::min(8, iters)); }
int iterations() { return g_iterations; }

void set_threads(int threads) {
  if (threads < 1) threads = 1;
  if (threads > 1024) threads = 1024;
  g_threads = threads;
  omp_set_num_threads(threads);
}
int threads() { ensureThreads(); return g_threads; }
void set_auto_threads(bool on) { g_autoThreads = on; }
bool auto_threads() { return g_autoThreads; }
bool cpu_engine() { return true; }

void apply_impulse(float cx, float cy, float dvx, float dvy, float radius) {
  if (g_n <= 0 || !std::isfinite(cx) || !std::isfinite(cy) ||
      !std::isfinite(dvx) || !std::isfinite(dvy) ||
      !std::isfinite(radius) || radius <= 0.f) return;
  const float r2max = radius * radius;
  for (int i = 0; i < g_n; ++i) {
    const float dx = X[i] - cx, dy = Y[i] - cy;
    const float r2 = dx * dx + dy * dy;
    if (r2 >= r2max) continue;
    const float f = 1.f - std::sqrt(r2) / radius;
    VX[i] += dvx * f;
    VY[i] += dvy * f;
  }
}

void step(float dt) {
  if (g_n <= 0) return;
  if (!(dt > 0.f) || !std::isfinite(dt)) return;
  const float frameDt = std::min(dt, 0.05f);
  const auto t0 = Clock::now();
  const float h = frameDt / SUBSTEPS;
  for (int s = 0; s < SUBSTEPS; ++s) substep(h);
  g_stepMs = (float)std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
  g_maxSpeed = max_speed_impl();
}

float kinetic_energy() {
  double e = 0.0;
  for (int i = 0; i < g_n; ++i) e += 0.5 * ((double)VX[i] * VX[i] + (double)VY[i] * VY[i]);
  return (float)e;
}

void zero_momentum() {
  if (g_n <= 0) return;
  double sx = 0.0, sy = 0.0;
  for (int i = 0; i < g_n; ++i) { sx += VX[i]; sy += VY[i]; }
  const float mx = (float)(sx / g_n), my = (float)(sy / g_n);
  for (int i = 0; i < g_n; ++i) { VX[i] -= mx; VY[i] -= my; }
}

int fill_render(float* out, int cap) {
  if (!out || cap <= 0) return 0;
  const int n = std::min(g_n, cap);
  #pragma omp parallel for schedule(static)
  for (int i = 0; i < n; ++i) {
    out[3 * i + 0] = X[i];
    out[3 * i + 1] = Y[i];
    out[3 * i + 2] = std::sqrt(VX[i] * VX[i] + VY[i] * VY[i]);
  }
  return n;
}

int copy_particles(float* out, int cap) {
  if (!out || cap <= 0) return 0;
  const int n = std::min(g_n, cap);
  for (int i = 0; i < n; ++i) {
    out[4 * i + 0] = X[i]; out[4 * i + 1] = Y[i];
    out[4 * i + 2] = VX[i]; out[4 * i + 3] = VY[i];
  }
  return n;
}

Stats stats() {
  Stats s;
  s.n = g_n;
  s.step_ms = g_stepMs;
  s.max_speed = g_maxSpeed;
  double sumRatio = 0.0;
  int bad = 0, cnt = 0;
  const float invRho0 = g_rho0 > 0.f ? 1.f / g_rho0 : 1.f;
  for (int i = 0; i < g_n; ++i) {
    if (!std::isfinite(X[i]) || !std::isfinite(Y[i]) || !std::isfinite(VX[i]) || !std::isfinite(VY[i])) { ++bad; continue; }
    if (X[i] < kXMin - 1e-3f || X[i] > kXMax + 1e-3f || Y[i] < kYMin - 1e-3f || Y[i] > kYMax + 1e-3f) ++bad;
    if (RHO[i] > 0.f && std::isfinite(RHO[i])) { sumRatio += RHO[i] * invRho0; ++cnt; }
  }
  s.bad = bad;
  s.avg_density_ratio = cnt > 0 ? (float)(sumRatio / cnt) : 1.f;
  g_bad = bad;
  return s;
}

} // namespace sim
