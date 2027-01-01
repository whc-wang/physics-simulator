// 微观粒子 · CPU 引擎 (AVX2 + OpenMP, 纯主机实现)
// 与 sim.cu 相同的 sim:: API; 由 build.sh 用 g++ 编译为独立二进制 micro-particles-cpu。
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

std::vector<float> X, Y, Z, VX, VY, VZ, MS, AX, AY, AZ;
std::vector<int> SP, COLOR;
int g_maxN = 0, g_n = 0, g_heavyCount = 0, g_mode = 0;
bool g_treeValid = false, g_prevExact = false, g_lightMerge = false;
float g_rho = 1.0f, g_step_ms = 0.0f;
int g_cpuThreads = 0;
bool g_autoThreads = false, g_autoTuned = false;
bool g_particleMode = false;
float g_pkE = 1.0f, g_pkB = 0.15f, g_pAlphaS = 1.0f, g_pSigma = 2.0f, g_pkW = 0.02f;
float g_prConf = 0.35f, g_prWeak = 0.02f;

double g_daysValue = 0.0, g_loadedDays = 0.0;
long long g_lastSaveBytes = 0;
sim::PhysicsParams g_saveParams{};
sim::PhysicsParams g_loadedParams{};
bool g_saveParamsSet = false, g_loadHadParams = false;

std::vector<float> g_preview;
std::vector<unsigned char> g_claim;
std::vector<float> g_pQ;
std::vector<int> g_pCol;
std::vector<unsigned char> g_pHasCol, g_pNuc;

// ---------------- 粒子种类 ----------------
inline float spQ(int s) {
  switch (s) {
    case 0: return 2.f / 3.f;
    case 1: return -1.f / 3.f;
    case 2: return -1.f;
    case 3: return 1.f;
    case 7: return 1.f;
    case 8: return 0.f;
    case 9: return -1.f;
    case 10: return 0.f;
    case 11: return -2.f / 3.f;
    case 12: return 1.f / 3.f;
    default: return 0.f;
  }
}
inline float spCol(int s) {
  return (s == 0 || s == 1 || s == 11 || s == 12 || s == 5) ? 1.f : 0.f;
}
inline bool colorAttract(int ci, int cj) {
  const bool qi = (ci >= 0 && ci <= 2), qj = (cj >= 0 && cj <= 2);
  const bool ai = (ci >= 3 && ci <= 5), aj = (cj >= 3 && cj <= 5);
  if (qi && qj) return ci != cj;
  if (ai && aj) return ci != cj;
  if (qi && aj) return (cj - 3) == ci;
  if (ai && qj) return (ci - 3) == cj;
  return false;
}

// ---------------- 线程 ----------------
void ensureThreads() {
  if (g_cpuThreads > 0) return;
  int n = omp_get_num_procs();
  if (n < 1) n = (int)std::thread::hardware_concurrency();
  if (n < 1) n = 1;
  g_cpuThreads = n;
  omp_set_num_threads(n);
}

// ---------------- AVX2 直和 (2D 引力) ----------------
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
          for (int c = 0; c < 4; ++c) if (nd.child[c] >= 0) stack[sp++] = nd.child[c];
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

// ---------------- 粒子物理模式 (3D 直和四力 + 核力) ----------------
void computeParticleForces(float eps2) {
  const int n = g_n;
  if (n <= 0) return;
  g_pQ.resize(n); g_pCol.resize(n); g_pHasCol.resize(n); g_pNuc.resize(n);
  for (int i = 0; i < n; ++i) {
    const int s = SP[i];
    g_pQ[i] = spQ(s);
    g_pCol[i] = COLOR[i];
    g_pHasCol[i] = spCol(s) != 0.f ? 1 : 0;
    g_pNuc[i] = (s >= 7 && s <= 10) ? 1 : 0;
  }
  const float kE = g_pkE, kB = g_pkB, alphaS = g_pAlphaS, sigma = g_pSigma;
  const float kW = g_pkW, rConf = g_prConf, rWeak = g_prWeak;
  const float* __restrict__ x = X.data();
  const float* __restrict__ y = Y.data();
  const float* __restrict__ z = Z.data();
  const float* __restrict__ vx = VX.data();
  const float* __restrict__ vy = VY.data();
  const float* __restrict__ vz = VZ.data();
  const float* __restrict__ m = MS.data();
  #pragma omp parallel for schedule(static)
  for (int i = 0; i < n; ++i) {
    const float xi = x[i], yi = y[i], zi = z[i];
    const float vxi = vx[i], vyi = vy[i], vzi = vz[i];
    const float qi = g_pQ[i];
    const int ci = g_pCol[i];
    const unsigned char hasColi = g_pHasCol[i];
    const unsigned char nucI = g_pNuc[i];
    float fx = 0.f, fy = 0.f, fz = 0.f;
    for (int j = 0; j < n; ++j) {
      const float dx = x[j] - xi, dy = y[j] - yi, dz = z[j] - zi;
      const float d2 = dx * dx + dy * dy + dz * dz + eps2;
      const float invr = 1.0f / std::sqrt(d2);
      const float invr3 = invr * invr * invr;
      const float r = d2 * invr;
      const float qj = g_pQ[j];
      if (qi * qj != 0.f) {
        const float w = -kE * qi * qj * invr3;
        fx += dx * w; fy += dy * w; fz += dz * w;
      }
      if (qj != 0.f) {
        const float cx = vy[j] * dz - vz[j] * dy;
        const float cy = vz[j] * dx - vx[j] * dz;
        const float cz = vx[j] * dy - vy[j] * dx;
        const float Bx = -kB * qj * cx * invr3;
        const float By = -kB * qj * cy * invr3;
        const float Bz = -kB * qj * cz * invr3;
        fx += qi * (vyi * Bz - vzi * By);
        fy += qi * (vzi * Bx - vxi * Bz);
        fz += qi * (vxi * By - vyi * Bx);
      }
      if (hasColi && g_pHasCol[j] && r < rConf) {
        float fmag;
        const bool attract = colorAttract(ci, g_pCol[j]);
        if (!attract) fmag = -50.f;
        else if (r > 0.07f) fmag = alphaS * invr * invr + sigma;
        else fmag = -30.f * (0.07f - r) / 0.07f;
        fx += fmag * dx / r; fy += fmag * dy / r; fz += fmag * dz / r;
      }
      if (kW != 0.f && r < rWeak) {
        const float f = kW * std::exp(-r / rWeak) * invr3;
        fx += dx * f; fy += dy * f; fz += dz * f;
      }
      if (nucI && g_pNuc[j] && r < 0.12f) {
        float fmag;
        if (r < 0.04f) fmag = -200.f * (0.04f - r) / 0.04f;
        else fmag = 40.f * (0.12f - r) / 0.08f;
        fx += fmag * dx / r; fy += fmag * dy / r; fz += fmag * dz / r;
      }
    }
    const float mi = m[i];
    const float invm = mi > 1e-9f ? 1.f / mi : 0.f;
    AX[i] = fx * invm; AY[i] = fy * invm; AZ[i] = fz * invm;
  }
}

void annihilate() {
  const int n = g_n;
  g_claim.assign(n, 0);
  for (int i = 0; i < n; ++i) {
    const int si = SP[i];
    if (si != 2 && si != 3) continue;
    if (g_claim[i]) continue;
    for (int j = i + 1; j < n; ++j) {
      const int sj = SP[j];
      if (!((si == 2 && sj == 3) || (si == 3 && sj == 2))) continue;
      if (g_claim[j]) continue;
      const float dx = X[j] - X[i], dy = Y[j] - Y[i], dz = Z[j] - Z[i];
      const float d2 = dx * dx + dy * dy + dz * dz;
      if (d2 > 0.0025f) continue;
      g_claim[i] = 1; g_claim[j] = 1;
      const float r = std::sqrt(d2) + 1e-6f;
      const float nx = dx / r, ny = dy / r, nz = dz / r;
      const float vcx = 0.5f * (VX[i] + VX[j]), vcy = 0.5f * (VY[i] + VY[j]), vcz = 0.5f * (VZ[i] + VZ[j]);
      SP[i] = 4; SP[j] = 4;
      VX[i] = vcx + 1.2f * nx; VY[i] = vcy + 1.2f * ny; VZ[i] = vcz + 1.2f * nz;
      VX[j] = vcx - 1.2f * nx; VY[j] = vcy - 1.2f * ny; VZ[j] = vcz - 1.2f * nz;
      break;
    }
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
  const bool pm = g_particleMode;
  auto compute = [&]() { if (pm) computeParticleForces(eps2); else computeAccel(g, eps2); };
  for (int t : cand) {
    omp_set_num_threads(t);
    compute();
    double tm = std::numeric_limits<double>::max();
    // 多测一会儿: 每档至少 5 次, 且累计测量达到 300 ms (最多 100 次), 取最小值
    const auto tuneStart = Clock::now();
    for (int r = 0; r < 100; ++r) {
      const auto t0 = Clock::now();
      compute();
      const auto t1 = Clock::now();
      tm = std::min(tm, std::chrono::duration<double, std::milli>(t1 - t0).count());
      if (r + 1 >= 5 &&
          std::chrono::duration<double, std::milli>(Clock::now() - tuneStart).count() >= 300.0)
        break;
    }
    if (tm < bestMs) { bestMs = tm; best = t; }
    fprintf(stderr, "CPU auto: threads=%d  force=%.4f ms\n", t, tm);
  }
  g_cpuThreads = best;
  omp_set_num_threads(best);
  g_autoTuned = true;
  fprintf(stderr, "CPU auto: selected %d threads (n=%d, %s, %.4f ms)\n",
          best, n, pm ? "particle" : (g_mode ? "Barnes-Hut" : "direct"), bestMs);
}

inline float bodyRadius(float m, float rho) {
  return std::max(BODY_R0 * std::cbrtf(m / rho), BODY_RMIN);
}

// ---------------- 碰撞合并 ----------------
struct Acc5 { double m = 0, mx = 0, my = 0, mvx = 0, mvy = 0; };
std::vector<int> g_owner, g_alive, g_cellHead, g_cellNext;
std::vector<Acc5> g_acc;
std::vector<float> g_tx, g_ty, g_tz, g_tvx, g_tvy, g_tm;
std::vector<int> g_tsp, g_tcol;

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
      g_alive[j] = 0; g_owner[j] = i;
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
          g_alive[j] = 0; g_owner[j] = i;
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
  g_tx.clear(); g_ty.clear(); g_tz.clear(); g_tvx.clear(); g_tvy.clear(); g_tm.clear();
  g_tsp.clear(); g_tcol.clear();
  g_tx.reserve(n); g_ty.reserve(n); g_tz.reserve(n); g_tvx.reserve(n); g_tvy.reserve(n); g_tm.reserve(n);
  g_tsp.reserve(n); g_tcol.reserve(n);
  int heavy = 0;
  for (int i = 0; i < n; ++i) {
    if (!participates(i)) {
      g_tx.push_back(X[i]); g_ty.push_back(Y[i]); g_tz.push_back(Z[i]);
      g_tvx.push_back(VX[i]); g_tvy.push_back(VY[i]); g_tm.push_back(MS[i]);
      g_tsp.push_back(SP[i]); g_tcol.push_back(COLOR[i]);
      continue;
    }
    const int r = g_owner[i] >= 0 ? g_owner[i] : i;
    if (r != i) continue;
    const Acc5& a = g_acc[i];
    if (!(a.m > 0.0)) continue;
    g_tx.push_back((float)(a.mx / a.m)); g_ty.push_back((float)(a.my / a.m));
    g_tz.push_back(Z[i]);
    g_tvx.push_back((float)(a.mvx / a.m)); g_tvy.push_back((float)(a.mvy / a.m));
    g_tm.push_back((float)a.m);
    g_tsp.push_back(SP[i]); g_tcol.push_back(COLOR[i]);
    if (a.m >= LIGHT_MASS) ++heavy;
  }
  const int nn = (int)g_tx.size();
  X.assign(g_tx.begin(), g_tx.end()); Y.assign(g_ty.begin(), g_ty.end());
  Z.assign(g_tz.begin(), g_tz.end());
  VX.assign(g_tvx.begin(), g_tvx.end()); VY.assign(g_tvy.begin(), g_tvy.end());
  MS.assign(g_tm.begin(), g_tm.end());
  SP.assign(g_tsp.begin(), g_tsp.end()); COLOR.assign(g_tcol.begin(), g_tcol.end());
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
  g_treeValid = false; g_autoTuned = false; g_particleMode = false;
  X.assign(maxN, 0.f); Y.assign(maxN, 0.f); Z.assign(maxN, 0.f);
  VX.assign(maxN, 0.f); VY.assign(maxN, 0.f); VZ.assign(maxN, 0.f);
  MS.assign(maxN, 0.f);
  AX.assign(maxN, 0.f); AY.assign(maxN, 0.f); AZ.assign(maxN, 0.f);
  SP.assign(maxN, 0); COLOR.assign(maxN, -1);
  g_preview.assign(PREVIEW_MAX * 2, 0.f);
  g_nodes.clear(); g_leafBodies.clear(); g_order.clear(); g_scratch.clear();
  ensureThreads();
}

void shutdown() {
  X.clear(); Y.clear(); Z.clear(); VX.clear(); VY.clear(); VZ.clear(); MS.clear();
  AX.clear(); AY.clear(); AZ.clear(); SP.clear(); COLOR.clear();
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
    Z[k] = 0.f; VZ[k] = 0.f; SP[k] = 0; COLOR[k] = -1;
    AX[k] = 0.f; AY[k] = 0.f; AZ[k] = 0.f;
    if (m[i] >= LIGHT_MASS) ++g_heavyCount;
  }
  g_n += room; g_treeValid = false;
  return room;
}

int add_bodies_full(const float* x, const float* y, const float* vx, const float* vy,
                    const float* m, const int* species, const int* color, int count) {
  const int room = add_bodies(x, y, vx, vy, m, count);
  if (room > 0) {
    const int base = g_n - room;
    if (species) for (int i = 0; i < room; ++i) SP[base + i] = species[i];
    if (color) for (int i = 0; i < room; ++i) COLOR[base + i] = color[i];
  }
  return room;
}

int add_bodies_kind(const float* x, const float* y, const float* vx, const float* vy,
                    const float* m, const int* species, int count) {
  return add_bodies_full(x, y, vx, vy, m, species, nullptr, count);
}

int add_bodies_full3(const float* x, const float* y, const float* z,
                     const float* vx, const float* vy, const float* vz,
                     const float* m, const int* species, const int* color, int count) {
  const int room = add_bodies(x, y, vx, vy, m, count);
  if (room > 0) {
    const int base = g_n - room;
    if (z) for (int i = 0; i < room; ++i) Z[base + i] = z[i];
    if (vz) for (int i = 0; i < room; ++i) VZ[base + i] = vz[i];
    if (species) for (int i = 0; i < room; ++i) SP[base + i] = species[i];
    if (color) for (int i = 0; i < room; ++i) COLOR[base + i] = color[i];
  }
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
    if (w != i) {
      X[w] = X[i]; Y[w] = Y[i]; Z[w] = Z[i];
      VX[w] = VX[i]; VY[w] = VY[i]; VZ[w] = VZ[i]; MS[w] = MS[i];
      SP[w] = SP[i]; COLOR[w] = COLOR[i];
    }
    if (MS[w] >= LIGHT_MASS) ++heavy;
    ++w;
  }
  g_n = w; g_heavyCount = heavy; g_treeValid = false;
}

void set_particle_mode(bool on) {
  if (g_particleMode != on) { g_particleMode = on; g_autoTuned = false; }
}
bool particle_mode() { return g_particleMode; }
void set_particle_params(float kE, float kB, float alphaS, float sigma, float kW,
                         float rConf, float rWeak) {
  g_pkE = kE; g_pkB = kB; g_pAlphaS = alphaS; g_pSigma = sigma; g_pkW = kW;
  g_prConf = rConf; g_prWeak = rWeak;
}

void step(float dt, float g, float eps) {
  if (g_n == 0) return;
  const auto t0 = Clock::now();
  const float e2 = eps * eps;
  if (g_autoThreads && !g_autoTuned) autoTuneThreads(g, e2);
  if (g_particleMode) {
    g_mode = 2; g_treeValid = false;
    computeParticleForces(e2);
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < g_n; ++i) {
      VX[i] += AX[i] * dt; VY[i] += AY[i] * dt; VZ[i] += AZ[i] * dt;
      X[i] += VX[i] * dt; Y[i] += VY[i] * dt; Z[i] += VZ[i] * dt;
    }
    annihilate();
  } else {
    computeAccel(g, e2);
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < g_n; ++i) {
      VX[i] += AX[i] * dt; VY[i] += AY[i] * dt;
      X[i] += VX[i] * dt; Y[i] += VY[i] * dt;
    }
    g_treeValid = false;
    merge();
  }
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
    mapped[4 * i] = X[i]; mapped[4 * i + 1] = Y[i]; mapped[4 * i + 2] = Z[i]; mapped[4 * i + 3] = MS[i];
  }
}

int fetch_render_buffer(float* host, int cap) {
  const int n = std::min(g_n, cap);
  for (int i = 0; i < n; ++i) {
    host[4 * i] = X[i]; host[4 * i + 1] = Y[i]; host[4 * i + 2] = Z[i]; host[4 * i + 3] = MS[i];
  }
  return n;
}

int fetch_all(float* x, float* y, float* vx, float* vy, float* m, int cap) {
  const int k = std::min(g_n, cap);
  for (int i = 0; i < k; ++i) { x[i] = X[i]; y[i] = Y[i]; vx[i] = VX[i]; vy[i] = VY[i]; m[i] = MS[i]; }
  return k;
}

int fetch_species(int* sp, int cap) {
  const int k = std::min(g_n, cap);
  for (int i = 0; i < k; ++i) sp[i] = SP[i];
  return k;
}

int build_flux(float* hostOut, int capSeg) {
  if (g_n == 0 || g_n > MAX_PARTICLE_BODIES) return 0;
  const int cap = std::min(capSeg, 65536);
  const double rConf2 = (double)g_prConf * g_prConf;
  int cnt = 0;
  for (int i = 0; i < g_n; ++i) {
    if (spCol(SP[i]) == 0.f) continue;
    const int ci = COLOR[i];
    for (int j = i + 1; j < g_n; ++j) {
      if (spCol(SP[j]) == 0.f) continue;
      const double dx = (double)X[j] - X[i], dy = (double)Y[j] - Y[i], dz = (double)Z[j] - Z[i];
      if (dx * dx + dy * dy + dz * dz > rConf2) continue;
      if (!colorAttract(ci, COLOR[j])) continue;
      if (cnt >= cap) return cnt;
      float* o = hostOut + 6 * cnt;
      o[0] = X[i]; o[1] = Y[i]; o[2] = Z[i];
      o[3] = X[j]; o[4] = Y[j]; o[5] = Z[j];
      ++cnt;
    }
  }
  return cnt;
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
  if (p.latticeSweeps < 1 || p.latticeSweeps > 20) return false;   // 与 UI 上限一致, 防存档放大计算量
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
  if (g_particleMode) pp.flags |= PHYS_FLAG_PARTICLEMODE; else pp.flags &= ~PHYS_FLAG_PARTICLEMODE;
  int days = (int)std::floor(g_daysValue + 0.5);
  pp.daysFrac = (int)std::lround((g_daysValue - (double)days) * 1e6);
  pp.daysFrac = std::max(-500000, std::min(500000, pp.daysFrac));
  if (!valid_physics_params(pp)) return -1;
  char magic[4] = { 'N', 'B', 'S', 'V' };
  int ver = 4, stride = 32, metaBytes = (int)sizeof(sim::PhysicsParams);
  if (fwrite(magic, 1, 4, fp) != 4) return -1;
  if (fwrite(&ver, 4, 1, fp) != 1) return -1;
  if (fwrite(&days, 4, 1, fp) != 1) return -1;
  if (fwrite(&stride, 4, 1, fp) != 1) return -1;
  if (fwrite(&metaBytes, 4, 1, fp) != 1) return -1;
  if (fwrite(&pp, sizeof(pp), 1, fp) != 1) return -1;
  const long long header = 20 + (long long)sizeof(pp);
  if (g_n == 0) { g_lastSaveBytes = header; return days; }
  std::vector<char> rec((size_t)g_n * 32);
  for (int i = 0; i < g_n; ++i) {
    char* p = rec.data() + (size_t)32 * i;
    float* f = reinterpret_cast<float*>(p);
    f[0] = X[i]; f[1] = Y[i]; f[2] = Z[i];
    f[3] = VX[i]; f[4] = VY[i]; f[5] = VZ[i]; f[6] = MS[i];
    *reinterpret_cast<int*>(p + 28) = SP[i];
  }
  if (fwrite(rec.data(), 1, (size_t)g_n * 32, fp) != (size_t)g_n * 32) return -1;
  g_lastSaveBytes = header + (long long)g_n * 32;
  return days;
}

int load_state(FILE* fp) {
  char magic[4];
  if (fread(magic, 1, 4, fp) != 4 || std::memcmp(magic, "NBSV", 4) != 0) return -1;
  int ver = 0, days = 0;
  if (fread(&ver, 4, 1, fp) != 1 || fread(&days, 4, 1, fp) != 1) return -1;
  int stride = 32;
  int bodyKind = 3;
  sim::PhysicsParams pp{};
  bool hadParams = false;
  double exactDays = (double)days;
  if (ver == 1) { stride = 20; bodyKind = 1; }
  else if (ver == 2) { stride = 24; bodyKind = 2; }
  else if (ver == 3) { stride = 32; bodyKind = 3; }
  else if (ver == 4) {
    int st = 0, mb = 0;
    if (fread(&st, 4, 1, fp) != 1 || fread(&mb, 4, 1, fp) != 1) return -1;
    if ((st != 32 && st != 20) || mb < (int)sizeof(sim::PhysicsParams)) return -1;
    if (fread(&pp, sizeof(pp), 1, fp) != 1) return -1;
    if (mb > (int)sizeof(pp) && fseek(fp, mb - (int)sizeof(pp), SEEK_CUR) != 0) return -1;
    if (!valid_physics_params(pp)) return -1;
    stride = st;
    bodyKind = (st == 32) ? 3 : 1;
    exactDays = (double)days + (double)pp.daysFrac * 1e-6;
    hadParams = true;
  } else return -1;
  const long cur = ftell(fp);
  if (cur < 0 || fseek(fp, 0, SEEK_END) != 0) return -1;
  const long end = ftell(fp);
  if (end < 0 || fseek(fp, cur, SEEK_SET) != 0) return -1;
  const long nbytes = end - cur;
  if (nbytes < 0 || nbytes % stride != 0) return -1;
  const long long count = (long long)(nbytes / stride);
  if (count > (long long)g_maxN) return -1;
  const int n = (int)count;
  const bool particleAfterLoad = hadParams ? ((pp.flags & PHYS_FLAG_PARTICLEMODE) != 0) : g_particleMode;
  if (particleAfterLoad && n > MAX_PARTICLE_BODIES) return -1;
  auto applyParams = [&]() {
    if (hadParams) {
      g_loadedParams = pp; g_loadHadParams = true;
      g_saveParams = pp; g_saveParamsSet = true;
      set_rho(pp.rho);
      set_light_merge((pp.flags & PHYS_FLAG_LIGHTMERGE) != 0);
      set_particle_mode((pp.flags & PHYS_FLAG_PARTICLEMODE) != 0);
      set_particle_params(pp.pkE, pp.pkB, pp.pAlphaS, pp.pSigma, pp.pkW, pp.prConf, pp.prWeak);
    } else {
      g_loadHadParams = false;
    }
  };
  if (n == 0) {
    g_n = 0; g_heavyCount = 0; g_daysValue = exactDays; g_loadedDays = exactDays; g_treeValid = false;
    applyParams(); return days;
  }
  if (n > g_maxN) return -1;
  std::vector<char> rec((size_t)n * stride);
  if (fread(rec.data(), 1, rec.size(), fp) != rec.size()) return -1;
  std::vector<float> xs(n), ys(n), zs(n), vxs(n), vys(n), vzs(n), ms(n);
  std::vector<int> sps(n), cols(n);
  int heavy = 0, qcol = 0;
  for (int k = 0; k < n; ++k) {
    const char* p = rec.data() + (size_t)k * stride;
    const float* f = reinterpret_cast<const float*>(p);
    float x0 = 0, y0 = 0, z0 = 0, vx0 = 0, vy0 = 0, vz0 = 0, m0 = 0;
    int sp0 = 0;
    if (bodyKind == 3) {
      x0 = f[0]; y0 = f[1]; z0 = f[2]; vx0 = f[3]; vy0 = f[4]; vz0 = f[5]; m0 = f[6];
      sp0 = *reinterpret_cast<const int*>(p + 28);
    } else if (bodyKind == 2) {
      x0 = f[0]; y0 = f[1]; vx0 = f[2]; vy0 = f[3]; m0 = f[4];
      sp0 = *reinterpret_cast<const int*>(p + 20);
    } else {
      x0 = f[0]; y0 = f[1]; vx0 = f[2]; vy0 = f[3]; m0 = f[4];
    }
    const float LIM = 1e12f, MMAX = 1e18f;
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(z0) ||
        !std::isfinite(vx0) || !std::isfinite(vy0) || !std::isfinite(vz0) ||
        !std::isfinite(m0)) return -1;
    if (std::fabs(x0) > LIM || std::fabs(y0) > LIM || std::fabs(z0) > LIM ||
        std::fabs(vx0) > LIM || std::fabs(vy0) > LIM || std::fabs(vz0) > LIM ||
        m0 <= 0.f || m0 > MMAX) return -1;
    xs[k] = x0; ys[k] = y0; zs[k] = z0; vxs[k] = vx0; vys[k] = vy0; vzs[k] = vz0; ms[k] = m0;
    sps[k] = sp0;
    if (m0 >= LIGHT_MASS) ++heavy;
    if (sp0 == 0 || sp0 == 1) cols[k] = (qcol++) % 3; else cols[k] = -1;
  }
  for (int i = 0; i < n; ++i) {
    X[i] = xs[i]; Y[i] = ys[i]; Z[i] = zs[i];
    VX[i] = vxs[i]; VY[i] = vys[i]; VZ[i] = vzs[i]; MS[i] = ms[i];
    SP[i] = sps[i]; COLOR[i] = cols[i];
  }
  g_n = n; g_heavyCount = heavy;
  g_daysValue = exactDays; g_loadedDays = exactDays;
  g_treeValid = false;
  applyParams();
  return days;
}

int gl_register(unsigned, void** res) { if (res) *res = nullptr; return -1; }
void gl_unregister(void*) {}
int gl_map(void*, void** ptr, size_t* size) { if (ptr) *ptr = nullptr; if (size) *size = 0; return -1; }
int gl_unmap(void*) { return 0; }

} // namespace sim
