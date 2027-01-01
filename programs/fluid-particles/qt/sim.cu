// 流体力学（粒子模拟）· CUDA GPU 引擎 (2D PBF + CUB 均匀网格计数排序)
// 与 sim.h / sim_cpu.cpp 共享同一物理模型与 sim:: API;
// 渲染通过 fill_render() 把 (x,y,speed) 拷贝到主机, 由 QPainter 绘制 (无需 CUDA-GL 互操作)。
#include "sim.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <cuda_runtime.h>
#include <cub/cub.cuh>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#define CK(x) do { cudaError_t _e = (x); if (_e != cudaSuccess) { \
  fprintf(stderr, "CUDA %s:%d %s\n", __FILE__, __LINE__, cudaGetErrorString(_e)); exit(1); } } while (0)

namespace {

constexpr float PI_F = 3.14159265358979323846f;
constexpr float H = sim::kH;
constexpr float H2 = H * H;
constexpr float H5 = H * H * H * H * H;
constexpr float H8 = H2 * H2 * H2 * H2;
constexpr float POLY6_C = 4.f / (PI_F * H8);
constexpr float SPIKY_C = 30.f / (PI_F * H5);
constexpr float WALL_MARGIN = 0.0035f;
constexpr float PBF_EPS = 100.0f;
constexpr int SUBSTEPS = 2;
constexpr float MAX_SPEED = 12.0f;   // 速度安全上限 (防止密集反弹时数值加热)
constexpr int BLOCK = 256;
constexpr int GRID_NX = (int)((sim::kXMax - sim::kXMin) / H) + 1;  // 60
constexpr int GRID_NY = (int)((sim::kYMax - sim::kYMin) / H) + 1;  // 45
constexpr int GRID_CELLS = GRID_NX * GRID_NY;

using Clock = std::chrono::steady_clock;

// 设备数组 (SoA: float2 存储位置/速度/预测/修正)
float2* dPos = nullptr;
float2* dVel = nullptr;
float2* dPred = nullptr;
float2* dPred0 = nullptr;   // 本子步含壁面反弹的初始预测位置
float2* dDelta = nullptr;
float2* dVel2 = nullptr;
float* dRho = nullptr;
float* dLambda = nullptr;
float* dRender = nullptr;       // 3*n: (x, y, speed)
int* dCell = nullptr;
int* dCellCount = nullptr;
int* dCellStart = nullptr;
int* dCursor = nullptr;
int* dSorted = nullptr;
void* dCubTemp = nullptr;
size_t cubTempBytes = 0;

int g_maxN = 0, g_n = 0;
float g_gravity = 9.8f;
float g_viscosity = 0.08f;
float g_restitution = 0.55f;
int g_iterations = 3;
float g_rho0 = 0.f;
float g_stepMs = 0.f;
bool g_dirty = true;            // 主机端有新增粒子, 需在 step/fill_render 前同步到设备

// 主机镜像 (仅用于 add_body 累积与零动量/统计)
std::vector<float> hX, hY, hVX, hVY;

__device__ __forceinline__ float clampf(float v, float lo, float hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

__device__ __forceinline__ float Wpoly(float r2) {
  if (r2 >= H2) return 0.f;
  const float d = H2 - r2;
  return POLY6_C * d * d * d;
}

__device__ __forceinline__ void gradW(float dx, float dy, float r2, float& gx, float& gy) {
  gx = 0.f; gy = 0.f;
  if (r2 >= H2 || r2 < 1e-12f) return;
  const float r = sqrtf(r2);
  const float hr = H - r;
  const float c = -SPIKY_C * hr * hr / r;
  gx = c * dx; gy = c * dy;
}

__device__ __forceinline__ int cellOf(float x, float y) {
  int cx = (int)((x - sim::kXMin) / H);
  int cy = (int)((y - sim::kYMin) / H);
  if (cx < 0) cx = 0; else if (cx >= GRID_NX) cx = GRID_NX - 1;
  if (cy < 0) cy = 0; else if (cy >= GRID_NY) cy = GRID_NY - 1;
  return cy * GRID_NX + cx;
}

float computeRestDensity() {
  const float S = sim::kSpacing;
  const float rowH = S * 0.8660254037844386f;
  float sum = 0.f;
  for (int j = -4; j <= 4; ++j) {
    const float y = j * rowH;
    const float xoff = (j & 1) ? 0.5f * S : 0.f;
    for (int k = -5; k <= 5; ++k) {
      const float x = k * S + xoff;
      const float r2 = x * x + y * y;
      if (r2 < H2) {
        const float d = H2 - r2;
        sum += POLY6_C * d * d * d;
      }
    }
  }
  return sum > 0.f ? sum : 1.f;
}

// ---- 网格构建 ----
__global__ void kCellIndex(const float2* __restrict__ pred, int* __restrict__ cell, int n) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i < n) cell[i] = cellOf(pred[i].x, pred[i].y);
}

__global__ void kCellCount(const int* __restrict__ cell, int* __restrict__ counts, int n) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i < n) atomicAdd(&counts[cell[i]], 1);
}

__global__ void kCellScatter(const int* __restrict__ cell, int* __restrict__ cursor,
                             int* __restrict__ sorted, int n) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i < n) sorted[atomicAdd(&cursor[cell[i]], 1)] = i;
}

// ExclusiveSum 只写前 GRID_CELLS 个元素; 末尾哨兵需显式设为 n 供 cellStart[c+1] 读取
__global__ void kCellEnd(int* __restrict__ cellStart, int n) {
  cellStart[GRID_CELLS] = n;
}

void buildGrid(int n) {
  const int blocks = (n + BLOCK - 1) / BLOCK;
  kCellIndex<<<blocks, BLOCK>>>(dPred, dCell, n);
  CK(cudaMemsetAsync(dCellCount, 0, (size_t)GRID_CELLS * sizeof(int)));
  kCellCount<<<blocks, BLOCK>>>(dCell, dCellCount, n);
  CK(cub::DeviceScan::ExclusiveSum(dCubTemp, cubTempBytes, dCellCount, dCellStart,
                                   GRID_CELLS));
  CK(cudaMemcpyAsync(dCursor, dCellStart, (size_t)GRID_CELLS * sizeof(int),
                     cudaMemcpyDeviceToDevice));
  kCellScatter<<<blocks, BLOCK>>>(dCell, dCursor, dSorted, n);
  kCellEnd<<<1, 1>>>(dCellStart, n);
}

// ---- 预测位置 ----
__global__ void kPredict(float2* __restrict__ vel, const float2* __restrict__ pos,
                         float2* __restrict__ pred, float2* __restrict__ pred0,
                         int n, float g, float h, float restitution) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  float2 v = vel[i], p = pos[i];
  v.y -= g * h;
  float qx = p.x + v.x * h, qy = p.y + v.y * h;
  const float xlo = sim::kXMin + WALL_MARGIN, xhi = sim::kXMax - WALL_MARGIN;
  const float ylo = sim::kYMin + WALL_MARGIN, yhi = sim::kYMax - WALL_MARGIN;
  if (qx < xlo) { qx = 2.f * xlo - qx; v.x = -v.x * restitution; }
  else if (qx > xhi) { qx = 2.f * xhi - qx; v.x = -v.x * restitution; }
  if (qy < ylo) { qy = 2.f * ylo - qy; v.y = -v.y * restitution; }
  else if (qy > yhi) { qy = 2.f * yhi - qy; v.y = -v.y * restitution; }
  float2 q = make_float2(clampf(qx, xlo, xhi), clampf(qy, ylo, yhi));
  vel[i] = v;
  pred[i] = q;
  pred0[i] = q;
}

// ---- PBF 密度 + lambda ----
__global__ void kDensityLambda(const float2* __restrict__ pred,
                               const int* __restrict__ cellStart,
                               const int* __restrict__ sorted,
                               float* __restrict__ rho,
                               float* __restrict__ lambda,
                               int n, float invRho0, float invRho02, float w0) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  const float2 pi = pred[i];
  const int c = cellOf(pi.x, pi.y);
  const int cx = c % GRID_NX, cy = c / GRID_NX;
  float dens = w0, gsx = 0.f, gsy = 0.f, sg2 = 0.f;
  for (int oy = -1; oy <= 1; ++oy) {
    const int yy = cy + oy;
    if (yy < 0 || yy >= GRID_NY) continue;
    for (int ox = -1; ox <= 1; ++ox) {
      const int xx = cx + ox;
      if (xx < 0 || xx >= GRID_NX) continue;
      const int cc = yy * GRID_NX + xx;
      for (int k = cellStart[cc]; k < cellStart[cc + 1]; ++k) {
        const int j = sorted[k];
        if (j == i) continue;
        const float2 pj = pred[j];
        const float dx = pi.x - pj.x, dy = pi.y - pj.y;
        const float r2 = dx * dx + dy * dy;
        if (r2 >= H2) continue;
        dens += Wpoly(r2);
        float gx, gy;
        gradW(dx, dy, r2, gx, gy);
        gsx += gx; gsy += gy;
        sg2 += gx * gx + gy * gy;
      }
    }
  }
  rho[i] = dens;
  const float C = dens * invRho0 - 1.f;
  lambda[i] = (C > 0.f) ? (-C / ((gsx * gsx + gsy * gsy + sg2) * invRho02 + PBF_EPS)) : 0.f;
}

// ---- 位置修正 ----
__global__ void kDelta(const float2* __restrict__ pred,
                       const int* __restrict__ cellStart,
                       const int* __restrict__ sorted,
                       const float* __restrict__ lambda,
                       float2* __restrict__ delta,
                       int n, float invRho0) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  const float2 pi = pred[i];
  const int c = cellOf(pi.x, pi.y);
  const int cx = c % GRID_NX, cy = c / GRID_NX;
  const float li = lambda[i];
  float dx = 0.f, dy = 0.f;
  for (int oy = -1; oy <= 1; ++oy) {
    const int yy = cy + oy;
    if (yy < 0 || yy >= GRID_NY) continue;
    for (int ox = -1; ox <= 1; ++ox) {
      const int xx = cx + ox;
      if (xx < 0 || xx >= GRID_NX) continue;
      const int cc = yy * GRID_NX + xx;
      for (int k = cellStart[cc]; k < cellStart[cc + 1]; ++k) {
        const int j = sorted[k];
        if (j == i) continue;
        const float2 pj = pred[j];
        const float rx = pi.x - pj.x, ry = pi.y - pj.y;
        const float r2 = rx * rx + ry * ry;
        if (r2 >= H2) continue;
        float gx, gy;
        gradW(rx, ry, r2, gx, gy);
        const float coef = li + lambda[j];
        dx += coef * gx;
        dy += coef * gy;
      }
    }
  }
  dx *= invRho0; dy *= invRho0;
  const float maxDp = 0.35f * sim::kSpacing;
  const float len2 = dx * dx + dy * dy;
  if (len2 > maxDp * maxDp) {
    const float sc = maxDp / sqrtf(len2);
    dx *= sc; dy *= sc;
  }
  delta[i] = make_float2(dx, dy);
}

__global__ void kApplyDelta(float2* __restrict__ pred, const float2* __restrict__ delta, int n) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  float2 p = pred[i], d = delta[i];
  p.x = clampf(p.x + d.x, sim::kXMin + WALL_MARGIN, sim::kXMax - WALL_MARGIN);
  p.y = clampf(p.y + d.y, sim::kYMin + WALL_MARGIN, sim::kYMax - WALL_MARGIN);
  pred[i] = p;
}

// ---- 速度 = 反弹后的预测速度 + PBF 约束修正速度 ----
__global__ void kUpdateVel(float2* __restrict__ vel, const float2* __restrict__ pred,
                           const float2* __restrict__ pred0, int n, float invH) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  const float2 v = vel[i], q = pred[i], q0 = pred0[i];
  float vx = v.x + (q.x - q0.x) * invH;
  float vy = v.y + (q.y - q0.y) * invH;
  const float v2 = vx * vx + vy * vy;
  if (v2 > MAX_SPEED * MAX_SPEED) {
    const float sc = MAX_SPEED / sqrtf(v2);
    vx *= sc; vy *= sc;
  }
  vel[i] = make_float2(vx, vy);
}

// ---- XSPH 黏性 ----
__global__ void kXsph(const float2* __restrict__ pred, const float2* __restrict__ vel,
                      const int* __restrict__ cellStart, const int* __restrict__ sorted,
                      float2* __restrict__ out, int n, float kv, float invRho0) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  const float2 pi = pred[i], vi = vel[i];
  const int c = cellOf(pi.x, pi.y);
  const int cx = c % GRID_NX, cy = c / GRID_NX;
  float ax = 0.f, ay = 0.f;
  for (int oy = -1; oy <= 1; ++oy) {
    const int yy = cy + oy;
    if (yy < 0 || yy >= GRID_NY) continue;
    for (int ox = -1; ox <= 1; ++ox) {
      const int xx = cx + ox;
      if (xx < 0 || xx >= GRID_NX) continue;
      const int cc = yy * GRID_NX + xx;
      for (int k = cellStart[cc]; k < cellStart[cc + 1]; ++k) {
        const int j = sorted[k];
        if (j == i) continue;
        const float2 pj = pred[j];
        const float dx = pi.x - pj.x, dy = pi.y - pj.y;
        const float r2 = dx * dx + dy * dy;
        if (r2 >= H2) continue;
        const float w = Wpoly(r2);
        const float2 vj = vel[j];
        ax += (vj.x - vi.x) * w;
        ay += (vj.y - vi.y) * w;
      }
    }
  }
  // kv 已含 g_viscosity, 这里乘 invRho0
  const float s = kv * invRho0;
  out[i] = make_float2(vi.x + s * ax, vi.y + s * ay);
}

__global__ void kCommit(float2* __restrict__ pos, const float2* __restrict__ pred, int n) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i < n) pos[i] = pred[i];
}

__global__ void kImpulse(const float2* __restrict__ pos, float2* __restrict__ vel, int n,
                         float cx, float cy, float dvx, float dvy, float radius) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  const float2 p = pos[i];
  const float dx = p.x - cx, dy = p.y - cy;
  const float r2 = dx * dx + dy * dy;
  if (r2 >= radius * radius) return;
  const float f = 1.f - sqrtf(r2) / radius;
  float2 v = vel[i];
  v.x += dvx * f; v.y += dvy * f;
  vel[i] = v;
}

__global__ void kFillRender(const float2* __restrict__ pos, const float2* __restrict__ vel,
                            float* __restrict__ out, int n) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  const float2 p = pos[i], v = vel[i];
  out[3 * i + 0] = p.x;
  out[3 * i + 1] = p.y;
  out[3 * i + 2] = sqrtf(v.x * v.x + v.y * v.y);
}

int g_syncedN = 0;   // 已上传到设备且与主机 hX/hY 对齐的粒子数

void freeDevice() {
  if (dPos) cudaFree(dPos); if (dVel) cudaFree(dVel);
  if (dPred) cudaFree(dPred); if (dPred0) cudaFree(dPred0); if (dDelta) cudaFree(dDelta);
  if (dVel2) cudaFree(dVel2);
  if (dRho) cudaFree(dRho); if (dLambda) cudaFree(dLambda);
  if (dRender) cudaFree(dRender);
  if (dCell) cudaFree(dCell); if (dCellCount) cudaFree(dCellCount);
  if (dCellStart) cudaFree(dCellStart); if (dCursor) cudaFree(dCursor);
  if (dSorted) cudaFree(dSorted);
  if (dCubTemp) cudaFree(dCubTemp);
  dPos = dVel = dPred = dPred0 = dDelta = dVel2 = nullptr;
  dRho = dLambda = dRender = nullptr;
  dCell = dCellCount = dCellStart = dCursor = dSorted = nullptr;
  dCubTemp = nullptr;
}

void syncToDevice() {
  if (!g_dirty || g_n == g_syncedN) return;
  if (g_n > g_syncedN) {
    const int start = g_syncedN, cnt = g_n - start;
    std::vector<float2> hp(cnt), hv(cnt);
    for (int k = 0; k < cnt; ++k) {
      hp[k] = make_float2(hX[start + k], hY[start + k]);
      hv[k] = make_float2(hVX[start + k], hVY[start + k]);
    }
    CK(cudaMemcpy(dPos + start, hp.data(), (size_t)cnt * sizeof(float2), cudaMemcpyHostToDevice));
    CK(cudaMemcpy(dVel + start, hv.data(), (size_t)cnt * sizeof(float2), cudaMemcpyHostToDevice));
  }
  g_syncedN = g_n;
  g_dirty = false;
}

long long host_mem_available() {
#ifdef _WIN32
  MEMORYSTATUSEX ms{};
  ms.dwLength = sizeof(ms);
  if (GlobalMemoryStatusEx(&ms)) return (long long)ms.ullAvailPhys;
  return 0;
#else
  const long long pages = sysconf(_SC_AVPHYS_PAGES);
  const long long psz = sysconf(_SC_PAGESIZE);
  return pages > 0 && psz > 0 ? (long long)(pages * psz) : 0;
#endif
}

float clampHost(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

} // namespace

namespace sim {

void init(int maxN) {
  int devCount = 0;
  if (cudaGetDeviceCount(&devCount) != cudaSuccess || devCount <= 0) {
    fprintf(stderr, "CUDA GPU engine unavailable: no compatible NVIDIA device/driver. "
                    "Use fluid-particles-cpu.exe or select CPU engine in launcher.\n");
    fflush(stderr);
    exit(2);
  }
  if (maxN < 1) maxN = 1;
  shutdown();
  g_maxN = maxN; g_n = 0; g_syncedN = 0; g_dirty = true;
  hX.assign(maxN, 0.f); hY.assign(maxN, 0.f);
  hVX.assign(maxN, 0.f); hVY.assign(maxN, 0.f);
  if (g_rho0 <= 0.f) g_rho0 = computeRestDensity();
  CK(cudaMalloc(&dPos, (size_t)maxN * sizeof(float2)));
  CK(cudaMalloc(&dVel, (size_t)maxN * sizeof(float2)));
  CK(cudaMalloc(&dPred, (size_t)maxN * sizeof(float2)));
  CK(cudaMalloc(&dPred0, (size_t)maxN * sizeof(float2)));
  CK(cudaMalloc(&dDelta, (size_t)maxN * sizeof(float2)));
  CK(cudaMalloc(&dVel2, (size_t)maxN * sizeof(float2)));
  CK(cudaMalloc(&dRho, (size_t)maxN * sizeof(float)));
  CK(cudaMalloc(&dLambda, (size_t)maxN * sizeof(float)));
  CK(cudaMalloc(&dRender, (size_t)maxN * 3 * sizeof(float)));
  CK(cudaMalloc(&dCell, (size_t)maxN * sizeof(int)));
  CK(cudaMalloc(&dCellCount, (size_t)GRID_CELLS * sizeof(int)));
  CK(cudaMalloc(&dCellStart, (size_t)(GRID_CELLS + 1) * sizeof(int)));
  CK(cudaMalloc(&dCursor, (size_t)GRID_CELLS * sizeof(int)));
  CK(cudaMalloc(&dSorted, (size_t)maxN * sizeof(int)));
  CK(cub::DeviceScan::ExclusiveSum(nullptr, cubTempBytes, dCellCount, dCellStart, GRID_CELLS));
  CK(cudaMalloc(&dCubTemp, cubTempBytes));
  CK(cudaMemset(dRho, 0, (size_t)maxN * sizeof(float)));
}

void shutdown() {
  freeDevice();
  hX.clear(); hY.clear(); hVX.clear(); hVY.clear();
  g_n = 0; g_syncedN = 0; g_maxN = 0; g_dirty = true; g_stepMs = 0.f;
}

void clear() { g_n = 0; g_syncedN = 0; g_dirty = true; g_stepMs = 0.f; }

int max_bodies() { return g_maxN; }
int count() { return g_n; }
bool cpu_engine() { return false; }

long long engine_max_bodies() {
  cudaFree(0);
  size_t freeB = 0, totalB = 0;
  long long capGpu = 200000;
  if (cudaMemGetInfo(&freeB, &totalB) == cudaSuccess)
    capGpu = (long long)(((double)freeB * 0.85) / 350.0);
  const long long hostAvail = host_mem_available();
  long long capHost = hostAvail > 0 ? (long long)(((double)hostAvail * 0.6) / 160.0) : 200000;
  long long cap = capGpu < capHost ? capGpu : capHost;
  if (cap < 65536) cap = 65536;
  if (cap > 2000000) cap = 2000000;
  return cap;
}

int add_body(float x, float y, float vx, float vy) {
  if (g_n >= g_maxN) return 0;
  if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(vx) || !std::isfinite(vy)) return 0;
  hX[g_n] = clampHost(x, kXMin + WALL_MARGIN, kXMax - WALL_MARGIN);
  hY[g_n] = clampHost(y, kYMin + WALL_MARGIN, kYMax - WALL_MARGIN);
  hVX[g_n] = vx; hVY[g_n] = vy;
  ++g_n;
  g_dirty = true;
  return 1;
}

int add_bodies(const float* x, const float* y, const float* vx, const float* vy, int count) {
  if (!x || !y || !vx || !vy || count <= 0) return 0;
  int added = 0;
  for (int i = 0; i < count && g_n < g_maxN; ++i) added += add_body(x[i], y[i], vx[i], vy[i]);
  return added;
}

void set_gravity(float g) { g_gravity = std::isfinite(g) ? clampHost(g, 0.f, 100.f) : 9.8f; }
float gravity() { return g_gravity; }
void set_viscosity(float v) { g_viscosity = std::isfinite(v) ? clampHost(v, 0.f, 1.f) : 0.08f; }
float viscosity() { return g_viscosity; }
void set_restitution(float e) { g_restitution = std::isfinite(e) ? clampHost(e, 0.f, 1.f) : 0.55f; }
float restitution() { return g_restitution; }
void set_iterations(int iters) { g_iterations = std::max(1, std::min(8, iters)); }
int iterations() { return g_iterations; }
void set_threads(int) {}          // GPU 引擎不使用主机 OpenMP 线程数
int threads() { return 1; }
void set_auto_threads(bool) {}
bool auto_threads() { return false; }

void apply_impulse(float cx, float cy, float dvx, float dvy, float radius) {
  if (g_n <= 0 || !std::isfinite(cx) || !std::isfinite(cy) ||
      !std::isfinite(dvx) || !std::isfinite(dvy) ||
      !std::isfinite(radius) || radius <= 0.f) return;
  syncToDevice();
  const int blocks = (g_n + BLOCK - 1) / BLOCK;
  kImpulse<<<blocks, BLOCK>>>(dPos, dVel, g_n, cx, cy, dvx, dvy, radius);
}

void step(float dt) {
  if (g_n <= 0) return;
  if (!(dt > 0.f) || !std::isfinite(dt)) return;
  syncToDevice();
  const float frameDt = std::min(dt, 0.05f);
  const auto t0 = Clock::now();
  const float h = frameDt / SUBSTEPS;
  const float invH = 1.f / h;
  const float invRho0 = 1.f / g_rho0;
  const float invRho02 = invRho0 * invRho0;
  const float w0 = POLY6_C * H2 * H2 * H2;
  const int blocks = (g_n + BLOCK - 1) / BLOCK;
  for (int s = 0; s < SUBSTEPS; ++s) {
    kPredict<<<blocks, BLOCK>>>(dVel, dPos, dPred, dPred0, g_n, g_gravity, h, g_restitution);
    for (int iter = 0; iter < g_iterations; ++iter) {
      buildGrid(g_n);
      kDensityLambda<<<blocks, BLOCK>>>(dPred, dCellStart, dSorted, dRho, dLambda,
                                        g_n, invRho0, invRho02, w0);
      kDelta<<<blocks, BLOCK>>>(dPred, dCellStart, dSorted, dLambda, dDelta, g_n, invRho0);
      kApplyDelta<<<blocks, BLOCK>>>(dPred, dDelta, g_n);
    }
    buildGrid(g_n);
    kUpdateVel<<<blocks, BLOCK>>>(dVel, dPred, dPred0, g_n, invH);
    if (g_viscosity > 0.f) {
      kXsph<<<blocks, BLOCK>>>(dPred, dVel, dCellStart, dSorted, dVel2, g_n, g_viscosity, invRho0);
      std::swap(dVel, dVel2);
    }
    kCommit<<<blocks, BLOCK>>>(dPos, dPred, g_n);
  }
  CK(cudaGetLastError());
  CK(cudaDeviceSynchronize());
  g_stepMs = (float)std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

int fill_render(float* out, int cap) {
  if (!out || cap <= 0 || g_n <= 0) return 0;
  syncToDevice();
  kFillRender<<<(g_n + BLOCK - 1) / BLOCK, BLOCK>>>(dPos, dVel, dRender, g_n);
  CK(cudaMemcpy(out, dRender, (size_t)std::min(g_n, cap) * 3 * sizeof(float), cudaMemcpyDeviceToHost));
  return std::min(g_n, cap);
}

int copy_particles(float* out, int cap) {
  if (!out || cap <= 0 || g_n <= 0) return 0;
  syncToDevice();
  const int n = std::min(g_n, cap);
  std::vector<float2> hp(n), hv(n);
  CK(cudaMemcpy(hp.data(), dPos, (size_t)n * sizeof(float2), cudaMemcpyDeviceToHost));
  CK(cudaMemcpy(hv.data(), dVel, (size_t)n * sizeof(float2), cudaMemcpyDeviceToHost));
  for (int i = 0; i < n; ++i) {
    out[4 * i + 0] = hp[i].x; out[4 * i + 1] = hp[i].y;
    out[4 * i + 2] = hv[i].x; out[4 * i + 3] = hv[i].y;
  }
  return n;
}

float kinetic_energy() {
  if (g_n <= 0) return 0.f;
  syncToDevice();
  std::vector<float2> hv(g_n);
  CK(cudaMemcpy(hv.data(), dVel, (size_t)g_n * sizeof(float2), cudaMemcpyDeviceToHost));
  double e = 0.0;
  for (int i = 0; i < g_n; ++i) e += 0.5 * ((double)hv[i].x * hv[i].x + (double)hv[i].y * hv[i].y);
  return (float)e;
}

void zero_momentum() {
  if (g_n <= 0) return;
  syncToDevice();
  std::vector<float2> hv(g_n);
  CK(cudaMemcpy(hv.data(), dVel, (size_t)g_n * sizeof(float2), cudaMemcpyDeviceToHost));
  double sx = 0.0, sy = 0.0;
  for (int i = 0; i < g_n; ++i) { sx += hv[i].x; sy += hv[i].y; }
  const float mx = (float)(sx / g_n), my = (float)(sy / g_n);
  for (int i = 0; i < g_n; ++i) { hv[i].x -= mx; hv[i].y -= my; }
  CK(cudaMemcpy(dVel, hv.data(), (size_t)g_n * sizeof(float2), cudaMemcpyHostToDevice));
}

Stats stats() {
  Stats s;
  s.n = g_n;
  s.step_ms = g_stepMs;
  if (g_n <= 0) return s;
  syncToDevice();
  std::vector<float2> hp(g_n), hv(g_n);
  std::vector<float> rho(g_n);
  CK(cudaMemcpy(hp.data(), dPos, (size_t)g_n * sizeof(float2), cudaMemcpyDeviceToHost));
  CK(cudaMemcpy(hv.data(), dVel, (size_t)g_n * sizeof(float2), cudaMemcpyDeviceToHost));
  CK(cudaMemcpy(rho.data(), dRho, (size_t)g_n * sizeof(float), cudaMemcpyDeviceToHost));
  double sumRatio = 0.0, maxV2 = 0.0;
  int bad = 0, cnt = 0;
  const float invRho0 = 1.f / g_rho0;
  for (int i = 0; i < g_n; ++i) {
    if (!std::isfinite(hp[i].x) || !std::isfinite(hp[i].y) ||
        !std::isfinite(hv[i].x) || !std::isfinite(hv[i].y)) { ++bad; continue; }
    if (hp[i].x < kXMin - 1e-3f || hp[i].x > kXMax + 1e-3f ||
        hp[i].y < kYMin - 1e-3f || hp[i].y > kYMax + 1e-3f) ++bad;
    const double v2 = (double)hv[i].x * hv[i].x + (double)hv[i].y * hv[i].y;
    if (v2 > maxV2) maxV2 = v2;
    if (rho[i] > 0.f && std::isfinite(rho[i])) { sumRatio += rho[i] * invRho0; ++cnt; }
  }
  s.bad = bad;
  s.max_speed = (float)std::sqrt(maxV2);
  s.avg_density_ratio = cnt > 0 ? (float)(sumRatio / cnt) : 1.f;
  return s;
}

} // namespace sim
