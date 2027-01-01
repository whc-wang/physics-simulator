// N 体引力 · CPU 引擎 (AVX2 + OpenMP, 纯主机实现)
// 与 sim.cu 相同的 sim:: API; 由 build.sh 用 g++ 编译为独立二进制 nbody-gravity-cpu。
#include "sim.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <numeric>
#include <thread>
#include <vector>

#include <immintrin.h>
#include <omp.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

// MSVC 使用 __restrict; 与 GCC/nvcc 的 __restrict__ 写法统一
#if defined(_MSC_VER) && !defined(__CUDACC__)
#define __restrict__ __restrict
#endif

namespace {

using Clock = std::chrono::steady_clock;
constexpr float LIGHT_MASS = 2.0f;
constexpr float BODY_R0 = 0.0032f;
constexpr float BODY_RMIN = 1e-6f;
constexpr int DIRECT_LIMIT = 6000;
constexpr int LEAF_SIZE = 8;
constexpr int MAX_DEPTH = 24;
constexpr int PREVIEW_MAX = 480;

std::vector<float> X, Y, VX, VY, MS, AX, AY;
int g_maxN = 0, g_n = 0, g_heavyCount = 0, g_mode = 0;
bool g_treeValid = false, g_prevExact = false, g_lightMerge = false;
float g_rho = 1.0f, g_step_ms = 0.0f;
int g_cpuThreads = 0;
bool g_autoThreads = false, g_autoTuned = false;

double g_daysValue = 0.0, g_loadedDays = 0.0;
long long g_lastSaveBytes = 0;
sim::PhysicsParams g_saveParams{};
sim::PhysicsParams g_loadedParams{};
bool g_saveParamsSet = false, g_loadHadParams = false;

std::vector<float> g_preview;

// ---------------- 线程 ----------------
void ensureThreads() {
  if (g_cpuThreads > 0) return;
  int n = omp_get_num_procs();
  if (n < 1) n = (int)std::thread::hardware_concurrency();
  if (n < 1) n = 1;
  g_cpuThreads = n;
  omp_set_num_threads(n);
}

// ---------------- AVX2 直和 ----------------
inline float hsum256(__m256 v) {
  __m128 lo = _mm256_castps256_ps128(v);
  __m128 hi = _mm256_extractf128_ps(v, 1);
  lo = _mm_add_ps(lo, hi);
  __m128 shuf = _mm_movehdup_ps(lo);
  __m128 sums = _mm_add_ps(lo, shuf);
  shuf = _mm_movehl_ps(shuf, sums);
  sums = _mm_add_ss(sums, shuf);
  return _mm_cvtss_f32(sums);
}

inline float invSqrt3Scalar(float d2) {
  const float r = 1.0f / std::sqrt(d2);
  return r * r * r;
}

void directAccel(int n, float g, float eps2) {
  const float* __restrict__ x = X.data();
  const float* __restrict__ y = Y.data();
  const float* __restrict__ m = MS.data();
  float* __restrict__ ax = AX.data();
  float* __restrict__ ay = AY.data();
  const __m256 veps = _mm256_set1_ps(eps2);
  const __m256 vg = _mm256_set1_ps(g);
  #pragma omp parallel for schedule(static)
  for (int i = 0; i < n; ++i) {
    const float xi = x[i], yi = y[i];
    const __m256 vxi = _mm256_set1_ps(xi), vyi = _mm256_set1_ps(yi);
    __m256 axv = _mm256_setzero_ps(), ayv = _mm256_setzero_ps();
    int j = 0;
    for (; j + 8 <= n; j += 8) {
      const __m256 dx = _mm256_sub_ps(_mm256_loadu_ps(x + j), vxi);
      const __m256 dy = _mm256_sub_ps(_mm256_loadu_ps(y + j), vyi);
      const __m256 d2 = _mm256_fmadd_ps(dx, dx, _mm256_fmadd_ps(dy, dy, veps));
      __m256 r = _mm256_rsqrt_ps(d2);
      const __m256 t = _mm256_mul_ps(_mm256_mul_ps(d2, r), r);
      r = _mm256_mul_ps(r, _mm256_fnmadd_ps(_mm256_set1_ps(0.5f), t, _mm256_set1_ps(1.5f)));
      const __m256 r3 = _mm256_mul_ps(r, _mm256_mul_ps(r, r));
      const __m256 w = _mm256_mul_ps(_mm256_mul_ps(_mm256_loadu_ps(m + j), r3), vg);
      axv = _mm256_fmadd_ps(dx, w, axv);
      ayv = _mm256_fmadd_ps(dy, w, ayv);
    }
    float sx = hsum256(axv), sy = hsum256(ayv);
    for (; j < n; ++j) {
      const float dx = x[j] - xi, dy = y[j] - yi;
      const float d2 = dx * dx + dy * dy + eps2;
      const float w = g * m[j] * invSqrt3Scalar(d2);
      sx += dx * w; sy += dy * w;
    }
    ax[i] = sx; ay[i] = sy;
  }
}

// ---------------- Barnes-Hut 四叉树 ----------------
struct BhNode {
  float cx = 0, cy = 0, half = 0;
  float mass = 0, comx = 0, comy = 0;
  int child[4] = { -1, -1, -1, -1 };
  int leafStart = 0, leafCount = 0;
};
std::vector<BhNode> g_nodes;
std::vector<int> g_leafBodies, g_order, g_scratch;
int g_nodeCount = 0, g_lastLevel = 0;

int buildNode(int begin, int end, float cx, float cy, float half, int depth, int* src, int* dst) {
  const int count = end - begin;
  const int id = (int)g_nodes.size();
  g_nodes.push_back(BhNode());
  g_nodes[id].cx = cx; g_nodes[id].cy = cy; g_nodes[id].half = half;
  double sm = 0, sx = 0, sy = 0;
  for (int k = begin; k < end; ++k) {
    const int i = src[k];
    const double mi = MS[i];
    sm += mi; sx += mi * X[i]; sy += mi * Y[i];
  }
  g_nodes[id].mass = (float)sm;
  g_nodes[id].comx = sm > 0 ? (float)(sx / sm) : cx;
  g_nodes[id].comy = sm > 0 ? (float)(sy / sm) : cy;
  if (depth > g_lastLevel) g_lastLevel = depth;
  if (count <= LEAF_SIZE || depth >= MAX_DEPTH || half < 1e-9f) {
    g_nodes[id].leafStart = (int)g_leafBodies.size();
    g_nodes[id].leafCount = count;
    g_leafBodies.insert(g_leafBodies.end(), src + begin, src + end);
    return id;
  }
  int cnt[4] = { 0, 0, 0, 0 };
  for (int k = begin; k < end; ++k) {
    const int i = src[k];
    const int q = (X[i] >= cx ? 1 : 0) | (Y[i] >= cy ? 2 : 0);
    ++cnt[q];
  }
  int off[4]; off[0] = begin;
  for (int q = 1; q < 4; ++q) off[q] = off[q - 1] + cnt[q - 1];
  int pos[4] = { off[0], off[1], off[2], off[3] };
  for (int k = begin; k < end; ++k) {
    const int i = src[k];
    const int q = (X[i] >= cx ? 1 : 0) | (Y[i] >= cy ? 2 : 0);
    dst[pos[q]++] = i;
  }
  for (int q = 0; q < 4; ++q) {
    if (cnt[q] == 0) continue;
    const float ncx = cx + ((q & 1) ? half * 0.5f : -half * 0.5f);
    const float ncy = cy + ((q & 2) ? half * 0.5f : -half * 0.5f);
    g_nodes[id].child[q] = buildNode(off[q], off[q] + cnt[q], ncx, ncy, half * 0.5f, depth + 1, dst, src);
  }
  return id;
}

void buildTree(int n) {
  g_nodes.clear(); g_leafBodies.clear();
  g_lastLevel = 0;
  const size_t wantNodes = (size_t)n * 2 + 16;
  if (g_nodes.capacity() < wantNodes) g_nodes.reserve(wantNodes);
  if (g_leafBodies.capacity() < (size_t)n) g_leafBodies.reserve(n);
  g_order.resize(n); std::iota(g_order.begin(), g_order.end(), 0);
  g_scratch.resize(n);
  float xmin = X[0], xmax = X[0], ymin = Y[0], ymax = Y[0];
  for (int i = 1; i < n; ++i) {
    xmin = std::min(xmin, X[i]); xmax = std::max(xmax, X[i]);
    ymin = std::min(ymin, Y[i]); ymax = std::max(ymax, Y[i]);
  }
  const float cx = 0.5f * (xmin + xmax), cy = 0.5f * (ymin + ymax);
  float half = 0.5f * std::max(xmax - xmin, ymax - ymin);
  if (!(half > 0.f) || !std::isfinite(half)) half = 1.f;
  half *= 1.000001f;
  buildNode(0, n, cx, cy, half, 0, g_order.data(), g_scratch.data());
  g_nodeCount = (int)g_nodes.size();
}

void bhAccel(int n, float g, float eps2) {
  buildTree(n);
  const BhNode* nodes = g_nodes.data();
  const int* leaves = g_leafBodies.data();
  const float* __restrict__ x = X.data();
  const float* __restrict__ y = Y.data();
  const float* __restrict__ m = MS.data();
  float* __restrict__ ax = AX.data();
  float* __restrict__ ay = AY.data();
  #pragma omp parallel for schedule(dynamic, 64)
  for (int i = 0; i < n; ++i) {
    const float xi = x[i], yi = y[i];
    float sx = 0.f, sy = 0.f;
    int stack[160];
    int sp = 0;
    stack[sp++] = 0;
    while (sp > 0) {
      const BhNode& nd = nodes[stack[--sp]];
      const float dx = nd.comx - xi, dy = nd.comy - yi;
      const float d2 = dx * dx + dy * dy + eps2;
      if (nd.leafCount > 0) {
        for (int k = 0; k < nd.leafCount; ++k) {
          const int j = leaves[nd.leafStart + k];
          const float ddx = x[j] - xi, ddy = y[j] - yi;
          const float dd2 = ddx * ddx + ddy * ddy + eps2;
          const float w = g * m[j] * invSqrt3Scalar(dd2);
          sx += ddx * w; sy += ddy * w;
        }
      } else {
        const float side = 2.0f * nd.half;
        if (side * side < d2) {
          const float w = g * nd.mass * invSqrt3Scalar(d2);
          sx += dx * w; sy += dy * w;
        } else {
          for (int c = 0; c < 4; ++c) {
            if (nd.child[c] >= 0) stack[sp++] = nd.child[c];
          }
        }
      }
    }
    ax[i] = sx; ay[i] = sy;
  }
}

void computeAccel(float g, float eps2) {
  if (g_n <= DIRECT_LIMIT) {
    g_mode = 0; g_treeValid = false; g_nodeCount = 0; g_lastLevel = 0;
    directAccel(g_n, g, eps2);
  } else {
    g_mode = 1;
    bhAccel(g_n, g, eps2);
    g_treeValid = true;
  }
}

// ---------------- 自动线程数测试 ----------------
void autoTuneThreads(float g, float eps2) {
  ensureThreads();
  const int n = g_n;
  if (n <= 0) return;
  int maxT = omp_get_num_procs();
  if (maxT < 1) maxT = (int)std::thread::hardware_concurrency();
  if (maxT < 1) maxT = 1;
  std::vector<int> cand;
  if (maxT <= 8) {
    for (int t = 1; t <= maxT; ++t) cand.push_back(t);
  } else {
    for (int t = 1; t < maxT; t *= 2) cand.push_back(t);
    cand.push_back(maxT);
  }
  int best = cand.front();
  double bestMs = std::numeric_limits<double>::max();
  for (int t : cand) {
    omp_set_num_threads(t);
    computeAccel(g, eps2);   // 预热 (含建树)
    double tm = std::numeric_limits<double>::max();
    // 多测一会儿: 每档至少 5 次, 且累计测量达到 300 ms (最多 100 次), 取最小值
    const auto tuneStart = Clock::now();
    for (int r = 0; r < 100; ++r) {
      auto t0 = Clock::now();
      computeAccel(g, eps2);
      auto t1 = Clock::now();
      tm = std::min(tm, std::chrono::duration<double, std::milli>(t1 - t0).count());
      if (r + 1 >= 5 &&
          std::chrono::duration<double, std::milli>(Clock::now() - tuneStart).count() >= 300.0)
        break;
    }
    if (tm < bestMs) { bestMs = tm; best = t; }
    fprintf(stderr, "CPU auto: threads=%d  accel=%.4f ms\n", t, tm);
  }
  g_cpuThreads = best;
  omp_set_num_threads(best);
  g_autoTuned = true;
  fprintf(stderr, "CPU auto: selected %d threads (n=%d, %s, %.4f ms)\n",
          best, n, g_mode ? "Barnes-Hut" : "direct", bestMs);
}

inline float bodyRadius(float m, float rho) {
  return std::max(BODY_R0 * std::cbrtf(m / rho), BODY_RMIN);
}

// ---------------- 碰撞合并 ----------------
struct Acc5 { double m = 0, mx = 0, my = 0, mvx = 0, mvy = 0; };
std::vector<int> g_owner, g_alive, g_cellHead, g_cellNext;
std::vector<Acc5> g_acc;
std::vector<float> g_tx, g_ty, g_tvx, g_tvy, g_tm;

inline bool participates(int i) { return g_lightMerge || MS[i] >= LIGHT_MASS; }

void claimNaive(int n) {
  for (int i = 0; i < n; ++i) {
    if (!participates(i)) continue;
    const double xi = X[i], yi = Y[i];
    const double ri = (double)bodyRadius(MS[i], g_rho);
    for (int j = i + 1; j < n; ++j) {
      if (!participates(j) || !g_alive[j]) continue;
      const double dx = (double)X[j] - xi, dy = (double)Y[j] - yi;
      const double rr = ri + (double)bodyRadius(MS[j], g_rho);
      if (dx * dx + dy * dy >= rr * rr) continue;
      g_alive[j] = 0;
      g_owner[j] = i;
    }
  }
}

bool claimGrid(int n) {
  float xmin = 0, xmax = 0, ymin = 0, ymax = 0;
  double rmax = 0;
  bool any = false;
  for (int i = 0; i < n; ++i) {
    if (!participates(i)) continue;
    if (!any) { xmin = xmax = X[i]; ymin = ymax = Y[i]; any = true; }
    xmin = std::min(xmin, X[i]); xmax = std::max(xmax, X[i]);
    ymin = std::min(ymin, Y[i]); ymax = std::max(ymax, Y[i]);
    rmax = std::max(rmax, (double)bodyRadius(MS[i], g_rho));
  }
  if (!any || !(rmax > 0.0) || !std::isfinite(rmax)) return false;
  const double invCell = 1.0 / (2.05 * rmax);
  const long long nx = (long long)std::floor((double)(xmax - xmin) * invCell) + 1;
  const long long ny = (long long)std::floor((double)(ymax - ymin) * invCell) + 1;
  if (nx < 1 || ny < 1 || nx > (1LL << 20) || ny > (1LL << 20)) return false;
  const long long cells = nx * ny;
  if (cells > (1LL << 24)) return false;
  g_cellHead.assign((size_t)cells, -1);
  g_cellNext.assign(n, -1);
  auto cellOf = [&](int i) {
    int cx = (int)(((double)X[i] - xmin) * invCell);
    int cy = (int)(((double)Y[i] - ymin) * invCell);
    cx = std::max(0, std::min((int)nx - 1, cx));
    cy = std::max(0, std::min((int)ny - 1, cy));
    return (long long)cy * nx + cx;
  };
  for (int i = 0; i < n; ++i) {
    if (!participates(i)) continue;
    const long long c = cellOf(i);
    g_cellNext[i] = g_cellHead[(size_t)c];
    g_cellHead[(size_t)c] = i;
  }
  for (int i = 0; i < n; ++i) {
    if (!participates(i)) continue;
    const int cx = (int)(((double)X[i] - xmin) * invCell);
    const int cy = (int)(((double)Y[i] - ymin) * invCell);
    const double xi = X[i], yi = Y[i];
    const double ri = (double)bodyRadius(MS[i], g_rho);
    for (int oy = -1; oy <= 1; ++oy) {
      const int yy = cy + oy;
      if (yy < 0 || yy >= ny) continue;
      for (int ox = -1; ox <= 1; ++ox) {
        const int xx = cx + ox;
        if (xx < 0 || xx >= nx) continue;
        for (int j = g_cellHead[(size_t)((long long)yy * nx + xx)]; j != -1; j = g_cellNext[j]) {
          if (j <= i || !g_alive[j]) continue;
          const double dx = (double)X[j] - xi, dy = (double)Y[j] - yi;
          const double rr = ri + (double)bodyRadius(MS[j], g_rho);
          if (dx * dx + dy * dy >= rr * rr) continue;
          g_alive[j] = 0;
          g_owner[j] = i;
        }
      }
    }
  }
  return true;
}

void merge() {
  if (g_n < 2) return;
  if (!g_lightMerge && g_heavyCount < 2) return;
  g_treeValid = false;
  const int n = g_n;
  g_owner.assign(n, -1);
  g_alive.assign(n, 1);
  int part = 0;
  for (int i = 0; i < n; ++i) if (participates(i)) ++part;
  if (part < 2) return;
  bool grid = n >= 2048 && claimGrid(n);
  if (!grid) claimNaive(n);
  for (int i = 0; i < n; ++i) {
    if (!participates(i)) continue;
    int r = i;
    while (g_owner[r] >= 0) r = g_owner[r];
    int k = i;
    while (g_owner[k] >= 0) { const int nx = g_owner[k]; g_owner[k] = r; k = nx; }
  }
  g_acc.assign(n, Acc5());
  for (int i = 0; i < n; ++i) {
    if (!participates(i)) continue;
    const int r = g_owner[i] >= 0 ? g_owner[i] : i;
    Acc5& a = g_acc[r];
    const double mi = MS[i];
    a.m += mi; a.mx += mi * X[i]; a.my += mi * Y[i];
    a.mvx += mi * VX[i]; a.mvy += mi * VY[i];
  }
  g_tx.clear(); g_ty.clear(); g_tvx.clear(); g_tvy.clear(); g_tm.clear();
  g_tx.reserve(n); g_ty.reserve(n); g_tvx.reserve(n); g_tvy.reserve(n); g_tm.reserve(n);
  int heavy = 0;
  for (int i = 0; i < n; ++i) {
    if (!participates(i)) {
      g_tx.push_back(X[i]); g_ty.push_back(Y[i]);
      g_tvx.push_back(VX[i]); g_tvy.push_back(VY[i]); g_tm.push_back(MS[i]);
      continue;
    }
    const int r = g_owner[i] >= 0 ? g_owner[i] : i;
    if (r != i) continue;
    const Acc5& a = g_acc[i];
    if (!(a.m > 0.0)) continue;
    g_tx.push_back((float)(a.mx / a.m)); g_ty.push_back((float)(a.my / a.m));
    g_tvx.push_back((float)(a.mvx / a.m)); g_tvy.push_back((float)(a.mvy / a.m));
    g_tm.push_back((float)a.m);
    if (a.m >= LIGHT_MASS) ++heavy;
  }
  const int nn = (int)g_tx.size();
  X.assign(g_tx.begin(), g_tx.end());
  Y.assign(g_ty.begin(), g_ty.end());
  VX.assign(g_tvx.begin(), g_tvx.end());
  VY.assign(g_tvy.begin(), g_tvy.end());
  MS.assign(g_tm.begin(), g_tm.end());
  g_n = nn; g_heavyCount = heavy;
}

} // namespace

namespace sim {

bool cpu_engine() { return true; }
void set_cpu_threads(int threads) {
  if (threads < 1) threads = 1;
  if (threads > 1024) threads = 1024;
  g_cpuThreads = threads;
  omp_set_num_threads(threads);
}
int cpu_threads() { ensureThreads(); return g_cpuThreads; }
void set_cpu_auto_threads(bool on) { g_autoThreads = on; g_autoTuned = false; }
bool cpu_auto_threads() { return g_autoThreads; }

long long engine_max_bodies() {
  long long cap = 500000;
#ifdef _WIN32
  // 按可用物理内存估算 (对应 Linux 的 sysconf(_SC_AVPHYS_PAGES) * _SC_PAGESIZE)
  MEMORYSTATUSEX ms{};
  ms.dwLength = sizeof(ms);
  if (GlobalMemoryStatusEx(&ms)) cap = (long long)(ms.ullAvailPhys / 160ULL);
#else
  const long long pages = sysconf(_SC_AVPHYS_PAGES);
  const long long psz = sysconf(_SC_PAGESIZE);
  if (pages > 0 && psz > 0) cap = (pages * psz) / 160;
#endif
  if (cap < 65536) cap = 65536;
  if (cap > 1000000) cap = 1000000;
  return cap;
}

void init(int maxN) {
  if (maxN < 1) maxN = 1;
  g_maxN = maxN; g_n = 0; g_heavyCount = 0; g_mode = 0;
  g_treeValid = false; g_autoTuned = false;
  X.assign(maxN, 0.f); Y.assign(maxN, 0.f);
  VX.assign(maxN, 0.f); VY.assign(maxN, 0.f); MS.assign(maxN, 0.f);
  AX.assign(maxN, 0.f); AY.assign(maxN, 0.f);
  g_preview.assign(PREVIEW_MAX * 2, 0.f);
  g_nodes.clear(); g_leafBodies.clear(); g_order.clear(); g_scratch.clear();
  ensureThreads();
}

void shutdown() {
  X.clear(); Y.clear(); VX.clear(); VY.clear(); MS.clear(); AX.clear(); AY.clear();
  g_preview.clear(); g_nodes.clear(); g_leafBodies.clear();
  g_n = 0; g_maxN = 0;
}

void clear() {
  g_n = 0; g_heavyCount = 0; g_treeValid = false; g_nodeCount = 0; g_lastLevel = 0;
}

int add_bodies(const float* x, const float* y, const float* vx, const float* vy,
               const float* m, int count) {
  const int room = std::min(count, g_maxN - g_n);
  if (room <= 0) return 0;
  for (int i = 0; i < room; ++i) {
    const int k = g_n + i;
    X[k] = x[i]; Y[k] = y[i]; VX[k] = vx[i]; VY[k] = vy[i]; MS[k] = m[i];
    AX[k] = 0.f; AY[k] = 0.f;
    if (m[i] >= LIGHT_MASS) ++g_heavyCount;
  }
  g_n += room; g_treeValid = false;
  return room;
}

int add_body(float x, float y, float vx, float vy, float m) {
  return add_bodies(&x, &y, &vx, &vy, &m, 1);
}

int max_bodies() { return g_maxN; }
int count() { return g_n; }

void zero_momentum() {
  if (g_n == 0) return;
  double px = 0, py = 0, mt = 0;
  for (int i = 0; i < g_n; ++i) { px += (double)VX[i] * MS[i]; py += (double)VY[i] * MS[i]; mt += MS[i]; }
  if (mt <= 0) return;
  const float ax = (float)(px / mt), ay = (float)(py / mt);
  for (int i = 0; i < g_n; ++i) { VX[i] -= ax; VY[i] -= ay; }
}

void remove_outside(float bound) {
  if (g_n == 0) return;
  int w = 0, heavy = 0;
  for (int i = 0; i < g_n; ++i) {
    if (!(std::fabs(X[i]) <= bound && std::fabs(Y[i]) <= bound)) continue;
    if (w != i) { X[w] = X[i]; Y[w] = Y[i]; VX[w] = VX[i]; VY[w] = VY[i]; MS[w] = MS[i]; }
    if (MS[w] >= LIGHT_MASS) ++heavy;
    ++w;
  }
  g_n = w; g_heavyCount = heavy; g_treeValid = false;
}

void step(float dt, float g, float eps) {
  if (g_n == 0) return;
  const auto t0 = Clock::now();
  merge();
  const float e2 = eps * eps;
  if (g_autoThreads && !g_autoTuned) autoTuneThreads(g, e2);
  computeAccel(g, e2);
  #pragma omp parallel for schedule(static)
  for (int i = 0; i < g_n; ++i) {
    VX[i] += AX[i] * dt; VY[i] += AY[i] * dt;
    X[i] += VX[i] * dt; Y[i] += VY[i] * dt;
  }
  g_treeValid = false;
  merge();
  g_step_ms = (float)std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

Stats stats() {
  Stats s;
  s.n = g_n; s.mode = g_mode;
  s.nodes = (g_mode == 1) ? g_nodeCount : 0;
  s.lastLevel = g_lastLevel;
  s.step_ms = g_step_ms;
  return s;
}

float max_speed() {
  const int n = g_n;
  if (n <= 0) return 0.f;
  float m2 = 0.f;
  // 手写 max 归约 (MSVC /openmp 只支持 OpenMP 2.0, 不认 reduction(max:))
  #pragma omp parallel
  {
    float local = 0.f;
    #pragma omp for schedule(static) nowait
    for (int i = 0; i < n; ++i) local = std::max(local, VX[i] * VX[i] + VY[i] * VY[i]);
    #pragma omp critical
    { if (local > m2) m2 = local; }
  }
  return std::sqrt(m2);
}

float speed_percentile(float q) {
  if (g_n == 0 || q <= 0.f) return 0.f;
  const int n = g_n;
  float vmax2 = 0.f, xmin = X[0], xmax = X[0], ymin = Y[0], ymax = Y[0];
  for (int i = 0; i < n; ++i) {
    const float v2 = VX[i] * VX[i] + VY[i] * VY[i];
    if (v2 > vmax2) vmax2 = v2;
    xmin = std::min(xmin, X[i]); xmax = std::max(xmax, X[i]);
    ymin = std::min(ymin, Y[i]); ymax = std::max(ymax, Y[i]);
  }
  const float vmax = std::sqrt(vmax2);
  if (!(vmax > 0.f)) return 0.f;
  float half = 0.5f * std::max(xmax - xmin, ymax - ymin);
  if (!(half > 0.f)) half = 1.f;
  half *= 1.02f;
  const float cx0 = 0.5f * (xmin + xmax) - half;
  const float cy0 = 0.5f * (ymin + ymax) - half;
  int gd = (int)std::lround(std::sqrt((float)n / 16.f));
  gd = std::max(8, std::min(96, gd));
  const float invCell = (float)gd / (2.f * half);
  const int nc = gd * gd;
  std::vector<float> cellsX(nc, 0.f), cellsY(nc, 0.f);
  std::vector<int> cellsN(nc, 0);
  const int stride = n > 131072 ? (n + 131071) / 131072 : 1;
  for (int i = 0; i < n; i += stride) {
    int cx = (int)((X[i] - cx0) * invCell);
    int cy = (int)((Y[i] - cy0) * invCell);
    cx = std::max(0, std::min(gd - 1, cx));
    cy = std::max(0, std::min(gd - 1, cy));
    const int c = cy * gd + cx;
    cellsX[c] += VX[i]; cellsY[c] += VY[i]; cellsN[c]++;
  }
  constexpr int NB = 256;
  unsigned bins[NB] = { 0 };
  const float range = 2.f * vmax;
  const float inv = (float)NB / range;
  for (int i = 0; i < n; ++i) {
    int cx = (int)((X[i] - cx0) * invCell);
    int cy = (int)((Y[i] - cy0) * invCell);
    cx = std::max(0, std::min(gd - 1, cx));
    cy = std::max(0, std::min(gd - 1, cy));
    const int c = cy * gd + cx;
    const float invc = cellsN[c] > 0 ? 1.f / (float)cellsN[c] : 0.f;
    const float a = VX[i] - cellsX[c] * invc, b = VY[i] - cellsY[c] * invc;
    int bin = (int)(std::sqrt(a * a + b * b) * inv);
    if (bin >= NB) bin = NB - 1;
    if (bin < 0) bin = 0;
    ++bins[bin];
  }
  const double target = (double)n * q;
  double cum = 0;
  for (int b = 0; b < NB; ++b) {
    if (cum + (double)bins[b] >= target) {
      const double frac = bins[b] > 0 ? (target - cum) / bins[b] : 0;
      return (float)(((b + frac) / NB) * range);
    }
    cum += bins[b];
  }
  return range;
}

void set_preview_exact(bool on) { g_prevExact = on; }
void set_light_merge(bool on) { g_lightMerge = on; }
bool light_merge() { return g_lightMerge; }
void set_rho(float r) { g_rho = (r > 1e-3f) ? r : 1e-3f; }
float rho() { return g_rho; }

// 单个测试天体在给定状态下的加速度 (CPU 版预览用)
void accelAtPoint(float px, float py, float g, float eps2, bool useTree, float& ox, float& oy) {
  float sx = 0.f, sy = 0.f;
  if (useTree && !g_nodes.empty()) {
    const BhNode* nodes = g_nodes.data();
    const int* leaves = g_leafBodies.data();
    int stack[160];
    int sp = 0;
    stack[sp++] = 0;
    while (sp > 0) {
      const BhNode& nd = nodes[stack[--sp]];
      const float dx = nd.comx - px, dy = nd.comy - py;
      const float d2 = dx * dx + dy * dy + eps2;
      if (nd.leafCount > 0) {
        for (int k = 0; k < nd.leafCount; ++k) {
          const int j = leaves[nd.leafStart + k];
          const float ddx = X[j] - px, ddy = Y[j] - py;
          const float dd2 = ddx * ddx + ddy * ddy + eps2;
          const float w = g * MS[j] * invSqrt3Scalar(dd2);
          sx += ddx * w; sy += ddy * w;
        }
      } else {
        const float side = 2.0f * nd.half;
        if (side * side < d2) {
          const float w = g * nd.mass * invSqrt3Scalar(d2);
          sx += dx * w; sy += dy * w;
        } else {
          for (int c = 0; c < 4; ++c) if (nd.child[c] >= 0) stack[sp++] = nd.child[c];
        }
      }
    }
  } else {
    for (int j = 0; j < g_n; ++j) {
      const float dx = X[j] - px, dy = Y[j] - py;
      const float d2 = dx * dx + dy * dy + eps2;
      const float w = g * MS[j] * invSqrt3Scalar(d2);
      sx += dx * w; sy += dy * w;
    }
  }
  ox = sx; oy = sy;
}

int preview(float x0, float y0, float vx0, float vy0, float dt, int steps, float g, float eps) {
  if (g_n <= 0 || g_preview.size() < 2) return 0;
  const float e2 = eps * eps;
  bool useTree = false;
  if (!g_prevExact && g_n > DIRECT_LIMIT) {
    if (!g_treeValid) { buildTree(g_n); g_treeValid = true; }
    useTree = true;
  }
  int cnt = 0; float px = x0, py = y0, vx = vx0, vy = vy0;
  g_preview[0] = px; g_preview[1] = py; cnt = 1;
  for (int s = 0; s < steps && cnt < PREVIEW_MAX; ++s) {
    float ax = 0.f, ay = 0.f;
    accelAtPoint(px, py, g, e2, useTree, ax, ay);
    vx += ax * dt; vy += ay * dt;
    px += vx * dt; py += vy * dt;
    g_preview[2 * cnt] = px; g_preview[2 * cnt + 1] = py;
    ++cnt;
  }
  return cnt;
}

const float* preview_pts() { return g_preview.data(); }

void fill_render_buffer(float* mapped, int cap) {
  const int n = std::min(g_n, cap);
  for (int i = 0; i < n; ++i) {
    mapped[3 * i] = X[i]; mapped[3 * i + 1] = Y[i]; mapped[3 * i + 2] = MS[i];
  }
}

int fetch_render_buffer(float* host, int cap) {
  const int n = std::min(g_n, cap);
  for (int i = 0; i < n; ++i) {
    host[3 * i] = X[i]; host[3 * i + 1] = Y[i]; host[3 * i + 2] = MS[i];
  }
  return n;
}

int fetch_all(float* x, float* y, float* vx, float* vy, float* m, int cap) {
  const int k = std::min(g_n, cap);
  for (int i = 0; i < k; ++i) { x[i] = X[i]; y[i] = Y[i]; vx[i] = VX[i]; vy[i] = VY[i]; m[i] = MS[i]; }
  return k;
}

void merge_once() { merge(); }

// ---------------- 存档 ----------------
bool valid_physics_params(const sim::PhysicsParams& p) {
  auto pos = [](float v) { return std::isfinite(v) && v > 0.f; };
  auto nonneg = [](float v) { return std::isfinite(v) && v >= 0.f; };
  if (!pos(p.gravity) || !pos(p.softening) || !pos(p.timeScale) || !pos(p.bound) ||
      !pos(p.rho) || !pos(p.cloudMass) || !pos(p.cloudDensity)) return false;
  if (!nonneg(p.pkE) || !nonneg(p.pkB) || !nonneg(p.pAlphaS) || !nonneg(p.pSigma) ||
      !nonneg(p.pkW) || !pos(p.prConf) || !pos(p.prWeak) || !pos(p.latticeBeta)) return false;
  if (p.massSlider < 0 || p.massSlider > 100) return false;
  if (p.preset < -1 || p.preset > 15) return false;
  if (p.cloudCount < 1 || p.cloudCount > 1000000) return false;
  if (p.nebulaN < 0 || p.universeN < 0 || p.nebulaN > 100000000 || p.universeN > 100000000) return false;
  if (p.particleN < 1 || p.particleN > 100000000) return false;
  if (p.fireSpecies < 0 || p.fireSpecies > 12) return false;
  if (p.fireCount < 0 || p.fireCount > 100000) return false;
  if (p.fireRU < 0 || p.fireRU > 100 || p.fireRD < 0 || p.fireRD > 100 || p.fireRE < 0 || p.fireRE > 100) return false;
  if (p.nucZ < 1 || p.nucZ > 118 || p.nucN < 0 || p.nucN > 300 || p.nucQ < -10 || p.nucQ > 118) return false;
  if (p.latticeSweeps < 1 || p.latticeSweeps > 1000) return false;
  if (p.daysFrac < -500000 || p.daysFrac > 500000) return false;
  return true;
}

sim::PhysicsParams default_physics_params() {
  sim::PhysicsParams p{};
  p.gravity = 0.01f; p.softening = 0.03f; p.timeScale = 1.f; p.bound = 200.f;
  p.rho = 1.f; p.cloudMass = 1.f; p.cloudDensity = 1.f;
  p.pkE = 0.05f; p.pkB = 0.005f; p.pAlphaS = 0.05f; p.pSigma = 0.5f;
  p.pkW = 0.0002f; p.prConf = 0.16f; p.prWeak = 0.05f; p.latticeBeta = 2.3f;
  p.massSlider = 59; p.preset = 0; p.flags = PHYS_FLAG_AUTOSPEED;
  p.cloudCount = 200; p.nebulaN = 6000; p.universeN = 20000;
  p.particleN = 400; p.fireSpecies = 0; p.fireCount = 60;
  p.fireRU = 45; p.fireRD = 30; p.fireRE = 25;
  p.nucZ = 6; p.nucN = 6; p.nucQ = 0; p.latticeSweeps = 2; p.daysFrac = 0;
  return p;
}
void set_save_params(const sim::PhysicsParams& p) { g_saveParams = p; g_saveParamsSet = true; }
sim::PhysicsParams get_save_params() { return g_saveParamsSet ? g_saveParams : default_physics_params(); }
const sim::PhysicsParams& loaded_params() { return g_loadedParams; }
bool last_load_had_params() { return g_loadHadParams; }
void sim_set_days(double d) { g_daysValue = (std::isfinite(d) && d >= 0.0) ? d : 0.0; }
double loaded_days() { return g_loadedDays; }
long long last_save_bytes() { return g_lastSaveBytes; }

int save_state(FILE* fp) {
  g_lastSaveBytes = 0;
  sim::PhysicsParams pp = g_saveParamsSet ? g_saveParams : default_physics_params();
  if (!g_saveParamsSet) {
    pp.rho = g_rho;
    if (g_lightMerge) pp.flags |= PHYS_FLAG_LIGHTMERGE; else pp.flags &= ~PHYS_FLAG_LIGHTMERGE;
  }
  int days = (int)std::floor(g_daysValue + 0.5);
  pp.daysFrac = (int)std::lround((g_daysValue - (double)days) * 1e6);
  pp.daysFrac = std::max(-500000, std::min(500000, pp.daysFrac));
  if (!valid_physics_params(pp)) return -1;
  char magic[4] = { 'N', 'B', 'S', 'V' };
  int ver = 4, stride = 20, metaBytes = (int)sizeof(sim::PhysicsParams);
  if (fwrite(magic, 1, 4, fp) != 4) return -1;
  if (fwrite(&ver, 4, 1, fp) != 1) return -1;
  if (fwrite(&days, 4, 1, fp) != 1) return -1;
  if (fwrite(&stride, 4, 1, fp) != 1) return -1;
  if (fwrite(&metaBytes, 4, 1, fp) != 1) return -1;
  if (fwrite(&pp, sizeof(pp), 1, fp) != 1) return -1;
  const long long header = 20 + (long long)sizeof(pp);
  if (g_n == 0) { g_lastSaveBytes = header; return days; }
  std::vector<float> buf((size_t)g_n * 5);
  for (int i = 0; i < g_n; ++i) {
    float* p = buf.data() + (size_t)5 * i;
    p[0] = X[i]; p[1] = Y[i]; p[2] = VX[i]; p[3] = VY[i]; p[4] = MS[i];
  }
  if (fwrite(buf.data(), 4, (size_t)g_n * 5, fp) != (size_t)g_n * 5) return -1;
  g_lastSaveBytes = header + (long long)g_n * 20;
  return days;
}

int load_state(FILE* fp) {
  char magic[4];
  if (fread(magic, 1, 4, fp) != 4 || std::memcmp(magic, "NBSV", 4) != 0) return -1;
  int ver = 0, days = 0;
  if (fread(&ver, 4, 1, fp) != 1 || fread(&days, 4, 1, fp) != 1) return -1;
  sim::PhysicsParams pp{};
  bool hadParams = false;
  double exactDays = (double)days;
  if (ver == 1) {
  } else if (ver == 4) {
    int st = 0, mb = 0;
    if (fread(&st, 4, 1, fp) != 1 || fread(&mb, 4, 1, fp) != 1) return -1;
    if (st != 20 || mb < (int)sizeof(sim::PhysicsParams)) return -1;
    if (fread(&pp, sizeof(pp), 1, fp) != 1) return -1;
    if (mb > (int)sizeof(pp) && fseek(fp, mb - (int)sizeof(pp), SEEK_CUR) != 0) return -1;
    if (!valid_physics_params(pp)) return -1;
    exactDays = (double)days + (double)pp.daysFrac * 1e-6;
    hadParams = true;
  } else return -1;
  const long cur = ftell(fp);
  if (cur < 0) return -1;
  if (fseek(fp, 0, SEEK_END) != 0) return -1;
  const long end = ftell(fp);
  if (end < 0 || fseek(fp, cur, SEEK_SET) != 0) return -1;
  const long nbytes = end - cur;
  if (nbytes < 0 || nbytes % 20 != 0) return -1;
  const long long count = (long long)(nbytes / 20);
  if (count > (long long)g_maxN) return -1;
  const int n = (int)count;
  std::vector<float> xs(n), ys(n), vxs(n), vys(n), ms(n);
  for (int i = 0; i < n; ++i) {
    float f[5];
    if (fread(f, 4, 5, fp) != 5) return -1;
    const float LIM = 1e12f, MMAX = 1e18f;
    if (!std::isfinite(f[0]) || !std::isfinite(f[1]) || !std::isfinite(f[2]) ||
        !std::isfinite(f[3]) || !std::isfinite(f[4])) return -1;
    if (std::fabs(f[0]) > LIM || std::fabs(f[1]) > LIM || std::fabs(f[2]) > LIM ||
        std::fabs(f[3]) > LIM || f[4] <= 0.f || f[4] > MMAX) return -1;
    xs[i] = f[0]; ys[i] = f[1]; vxs[i] = f[2]; vys[i] = f[3]; ms[i] = f[4];
  }
  int heavy = 0;
  for (int i = 0; i < n; ++i) {
    X[i] = xs[i]; Y[i] = ys[i]; VX[i] = vxs[i]; VY[i] = vys[i]; MS[i] = ms[i];
    if (ms[i] >= LIGHT_MASS) ++heavy;
  }
  g_n = n; g_heavyCount = heavy;
  g_daysValue = exactDays; g_loadedDays = exactDays;
  g_treeValid = false;
  if (hadParams) {
    g_loadedParams = pp; g_loadHadParams = true;
    g_saveParams = pp; g_saveParamsSet = true;
    set_rho(pp.rho); set_light_merge((pp.flags & PHYS_FLAG_LIGHTMERGE) != 0);
  } else {
    g_loadHadParams = false;
  }
  return days;
}

int gl_register(unsigned, void** res) { if (res) *res = nullptr; return -1; }
void gl_unregister(void*) {}
int gl_map(void*, void** ptr, size_t* size) { if (ptr) *ptr = nullptr; if (size) *size = 0; return -1; }
int gl_unmap(void*) { return 0; }

} // namespace sim
