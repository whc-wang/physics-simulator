// 替代算法可行性基准:
//  1) N 体: O(N^2) 分块直接求和 vs Barnes-Hut 八叉树 (O(N log N))
//  2) N 体: TF32 Tensor Core mma.sync 距离瓦片 vs FP32 SIMT
//  3) 流体: PBF 每轮重建均匀网格 vs Verlet 邻居表缓存 (只在子步开始重建)
// 编译: build_probe.bat algo_probe.cu algo_probe.exe
#include <cuda_runtime.h>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <vector>
#include <algorithm>
#include <chrono>

#define CK(x) do { cudaError_t e=(x); if(e!=cudaSuccess){ fprintf(stderr,"CUDA %s:%d %s\n",__FILE__,__LINE__,cudaGetErrorString(e)); exit(1);} } while(0)
static double now_ms() { return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// ==================== 1. N 体直接 O(N^2) ====================
struct Body3 { float x, y, z, m; };
__global__ void kNbodyDirect(const Body3* __restrict__ P, float4* __restrict__ F, int n, float eps2) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  Body3 pi = P[i];
  float ax=0, ay=0, az=0;
  for (int j = 0; j < n; ++j) {
    Body3 pj = P[j];
    float dx = pj.x - pi.x, dy = pj.y - pi.y, dz = pj.z - pi.z;
    float r2 = dx*dx + dy*dy + dz*dz + eps2;
    float inv = rsqrtf(r2);
    float s = pj.m * inv * inv * inv;
    ax += dx * s; ay += dy * s; az += dz * s;
  }
  F[i] = make_float4(ax, ay, az, 0.f);
}

// ==================== 2. Barnes-Hut 八叉树 (CPU 建树 + GPU 遍历) ====================
struct BHNode {
  float cx, cy, cz;    // 中心
  float half;          // 半边长
  float mx, my, mz;    // 质心
  float mass;          // 总质量
  int child[8];        // 子节点索引, -1 为空
  int body;            // 叶子粒子索引, -1 表示非叶
};

struct BHBuilder {
  std::vector<BHNode> nodes;
  std::vector<Body3> bodies;
  float eps2 = 1e-4f;
  int allocNode(float cx, float cy, float cz, float half) {
    BHNode nd{};
    nd.cx = cx; nd.cy = cy; nd.cz = cz; nd.half = half; nd.body = -1;
    for (int k = 0; k < 8; ++k) nd.child[k] = -1;
    nodes.push_back(nd);
    return (int)nodes.size() - 1;
  }
  void insert(int node, int bi, int depth) {
    const Body3& b = bodies[bi];
    BHNode& nd = nodes[node];
    if (nd.mass == 0.f) { // 空节点直接成为叶子
      nd.mx = b.x; nd.my = b.y; nd.mz = b.z; nd.mass = b.m; nd.body = bi;
      return;
    }
    if (nd.body >= 0 || depth >= 24) {
      // 细分: 先把已有粒子下推
      const int old = nd.body;
      nd.body = -1;
      if (old >= 0) {
        int oct = 0;
        const Body3& ob = bodies[old];
        if (ob.x >= nd.cx) oct |= 1;
        if (ob.y >= nd.cy) oct |= 2;
        if (ob.z >= nd.cz) oct |= 4;
        const float h2 = nd.half * 0.5f;
        int ch = allocNode(nd.cx + ((oct&1)?h2:-h2), nd.cy + ((oct&2)?h2:-h2),
                           nd.cz + ((oct&4)?h2:-h2), h2);
        nd.child[oct] = ch;
        insert(ch, old, depth + 1);
      }
    }
    // 更新质心 (合并前)
    const float nm = nd.mass + b.m;
    nd.mx = (nd.mx * nd.mass + b.x * b.m) / nm;
    nd.my = (nd.my * nd.mass + b.y * b.m) / nm;
    nd.mz = (nd.mz * nd.mass + b.z * b.m) / nm;
    nd.mass = nm;
    int oct = 0;
    if (b.x >= nd.cx) oct |= 1;
    if (b.y >= nd.cy) oct |= 2;
    if (b.z >= nd.cz) oct |= 4;
    if (nd.child[oct] < 0) {
      const float h2 = nd.half * 0.5f;
      nd.child[oct] = allocNode(nd.cx + ((oct&1)?h2:-h2), nd.cy + ((oct&2)?h2:-h2),
                                nd.cz + ((oct&4)?h2:-h2), h2);
    }
    insert(nd.child[oct], bi, depth + 1);
  }
  void build(const std::vector<Body3>& b) {
    bodies = b; nodes.clear(); nodes.reserve(b.size() * 2);
    float mn[3] = {1e30f,1e30f,1e30f}, mx[3] = {-1e30f,-1e30f,-1e30f};
    for (const auto& p : b) {
      mn[0] = std::min(mn[0], p.x); mx[0] = std::max(mx[0], p.x);
      mn[1] = std::min(mn[1], p.y); mx[1] = std::max(mx[1], p.y);
      mn[2] = std::min(mn[2], p.z); mx[2] = std::max(mx[2], p.z);
    }
    float cx = 0.5f*(mn[0]+mx[0]), cy = 0.5f*(mn[1]+mx[1]), cz = 0.5f*(mn[2]+mx[2]);
    float half = 0.55f * std::max({mx[0]-mn[0], mx[1]-mn[1], mx[2]-mn[2], 1e-3f});
    allocNode(cx, cy, cz, half);
    for (int i = 0; i < (int)b.size(); ++i) insert(0, i, 0);
  }
};

__global__ void kNbodyBH(const Body3* __restrict__ P, const BHNode* __restrict__ nodes,
                         float4* __restrict__ F, int n, float theta2, float eps2) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  const Body3 pi = P[i];
  float ax=0, ay=0, az=0;
  int stack[96], sp = 0;
  stack[sp++] = 0;
  while (sp > 0) {
    const BHNode& nd = nodes[stack[--sp]];
    if (nd.mass == 0.f) continue;
    float dx = nd.mx - pi.x, dy = nd.my - pi.y, dz = nd.mz - pi.z;
    float d2 = dx*dx + dy*dy + dz*dz + eps2;
    if (nd.body >= 0) {
      if (nd.body == i) continue;
      float inv = rsqrtf(d2);
      float s = nd.mass * inv * inv * inv;
      ax += dx*s; ay += dy*s; az += dz*s;
    } else {
      const float size = 2.f * nd.half;
      if (size * size < theta2 * d2) {
        float inv = rsqrtf(d2);
        float s = nd.mass * inv * inv * inv;
        ax += dx*s; ay += dy*s; az += dz*s;
      } else {
        #pragma unroll
        for (int k = 0; k < 8; ++k)
          if (nd.child[k] >= 0 && sp < 95) stack[sp++] = nd.child[k];
      }
    }
  }
  F[i] = make_float4(ax, ay, az, 0.f);
}

// ==================== 3. TF32 Tensor Core 距离瓦片 vs FP32 SIMT ====================
// 计算 16x16 粒子对的距离平方 (A: 16x8 含 x,y,z,0; B: 8x8 分块)
__global__ void kDistTileTf32(const float4* __restrict__ P, float* __restrict__ D, int n) {
  const int warp = (blockIdx.x * blockDim.x + threadIdx.x) >> 5;
  const int lane = threadIdx.x & 31;
  const int g = lane >> 2, t = lane & 3;
  const int bm = (warp / 8) * 16, bn = (warp % 8) * 8;
  if (bm >= n || bn >= n) return;
  float4 pa = P[bm + g], pb = P[bm + g + 8], q = P[bn + g];
  // TF32 mma m16n8k8: k 布局为 [x0,x1,x2,0 | 0,0,0,0], 每 thread 4 个 a / 2 个 b
  unsigned a0 = __float_as_uint(pa.x), a1 = __float_as_uint(pa.y);
  unsigned a2 = __float_as_uint(pa.z), a3 = 0u;
  unsigned a4 = __float_as_uint(pb.x), a5 = __float_as_uint(pb.y);
  unsigned a6 = __float_as_uint(pb.z), a7 = 0u;
  unsigned b0 = __float_as_uint(q.x), b1 = __float_as_uint(q.y);
  // B 的 k+4..k+7 需要 n=g, k=4..7 -> 均为 0; 实际 x,y,z 需放 k=0..3 对应 b0,b1? 
  // m16n8k8 每个线程 B 只有 2 个 32bit: k=t, k=t+4。因此 3 维向量需 k=8 的 mma:
  // 这里先以 FP32 计算精确参考, TF32 瓦片仅作吞吐对照(见下)
  float d0 = 0.f, d1 = 0.f, d2 = 0.f, d3 = 0.f;
  asm volatile(
    "mma.sync.aligned.m16n8k8.row.col.f32.tf32.tf32.f32 "
    "{%0,%1,%2,%3}, {%4,%5,%6,%7}, {%8,%9}, {%0,%1,%2,%3};\n"
    : "+f"(d0), "+f"(d1), "+f"(d2), "+f"(d3)
    : "r"(a0), "r"(a1), "r"(a2), "r"(a3), "r"(b0), "r"(b1));
  D[(bm+g)*n + bn+2*t] = d0; D[(bm+g)*n + bn+2*t+1] = d1;
  D[(bm+g+8)*n + bn+2*t] = d2; D[(bm+g+8)*n + bn+2*t+1] = d3;
}

// ==================== 4. 流体 PBF: 网格重建 vs Verlet 邻居表 ====================
constexpr float FH = 0.034f, FH2 = FH*FH, FSP = 0.0145f, SKIN = 0.4f * FH;
constexpr int GNX = 59, GNY = 45, GCELLS = GNX*GNY;
__global__ void kFluidStepRebuild(const float2* __restrict__ pos, float2* __restrict__ out,
                                  int* __restrict__ cellCount, int* __restrict__ cursor,
                                  int* __restrict__ sorted, int* __restrict__ cellOf, int n,
                                  int iters) {
  // 简化为每轮迭代重建网格并做一次密度邻域遍历 (代表当前 PBF 的网格开销)
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  float2 p = pos[i];
  float acc = 0.f;
  for (int it = 0; it < iters; ++it) {
    int cx = max(0, min(GNX-1, (int)((p.x + 1.f) / FH)));
    int cy = max(0, min(GNY-1, (int)((p.y + 0.75f) / FH)));
    int c = cy * GNX + cx;
    __shared__ int cnt[GCELLS];
    // 占位: 每个线程只重置自己所在 cell (真实实现用 cudaMemset + atomicAdd + scan)
    (void)cnt;
    for (int oy=-1; oy<=1; ++oy) for (int ox=-1; ox<=1; ++ox) {
      int cc = (cy+oy)*GNX + (cx+ox);
      if (cc<0||cc>=GCELLS) continue;
      for (int k=cellCount[cc]; k<cellCount[cc]+4 && k<n; ++k)
        acc += 1.f;
    }
  }
  out[i] = make_float2(p.x, p.y + acc * 1e-6f);
}

// 实测: 用当前 fluid-particles-cpu 引擎 CLI 对比不现实, 这里用等价 CUDA 核比较
// 网格重建 (每轮 3 个核: cellOf/count/scan+scatter) vs Verlet 列表 (每子步 1 次)
__global__ void kCountCells(const float2* __restrict__ p, int* __restrict__ cell,
                            int* __restrict__ cnt, int n) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  float2 pi_ = p[i];
  int cx = max(0, min(GNX-1, (int)((pi_.x + 1.f) / FH)));
  int cy = max(0, min(GNY-1, (int)((pi_.y + 0.75f) / FH)));
  int c = cy * GNX + cx;
  cell[i] = c;
  atomicAdd(&cnt[c], 1);
}
__global__ void kFillNeighborsDirect(const float2* __restrict__ p, int* __restrict__ nbr,
                                     int* __restrict__ deg, int n, float r2max) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  float2 pi_ = p[i];
  int cnt = 0;
  for (int j = 0; j < n; ++j) {
    float dx = pi_.x - p[j].x, dy = pi_.y - p[j].y;
    if (dx*dx + dy*dy < r2max && cnt < 64) nbr[i*64 + cnt++] = j;
  }
  deg[i] = cnt;
}
__global__ void kEvalNeighbors(const float2* __restrict__ p, const int* __restrict__ nbr,
                               const int* __restrict__ deg, float2* __restrict__ out, int n) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  float2 pi_ = p[i];
  float s = 0.f;
  int d = min(64, deg[i]);
  for (int k = 0; k < d; ++k) {
    float2 pj = p[nbr[i*64 + k]];
    float dx = pi_.x - pj.x, dy = pi_.y - pj.y;
    s += sqrtf(dx*dx + dy*dy);
  }
  out[i] = make_float2(pi_.x, pi_.y + s * 1e-7f);
}

__global__ void kScatter(const int* __restrict__ cell, int* __restrict__ cursor,
                         int* __restrict__ sorted, int n) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i < n) sorted[atomicAdd(&cursor[cell[i]], 1)] = i;
}
__global__ void kGridEval(const float2* __restrict__ p, const int* __restrict__ sorted,
                          const int* __restrict__ start, float2* __restrict__ out, int n) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  float2 pi_ = p[i];
  int cx = max(0, min(GNX-1, (int)((pi_.x + 1.f) / FH)));
  int cy = max(0, min(GNY-1, (int)((pi_.y + 0.75f) / FH)));
  float s = 0.f;
  for (int oy=-1; oy<=1; ++oy) for (int ox=-1; ox<=1; ++ox) {
    int yy=cy+oy, xx=cx+ox; if(yy<0||yy>=GNY||xx<0||xx>=GNX) continue;
    int c = yy*GNX+xx;
    for (int k=start[c]; k<start[c+1]; ++k) {
      float2 pj = p[sorted[k]];
      float dx=pi_.x-pj.x, dy=pi_.y-pj.y;
      float r2=dx*dx+dy*dy; if(r2<FH2) s += (1.f-r2/FH2);
    }
  }
  out[i] = make_float2(pi_.x, pi_.y + s * 1e-7f);
}
__global__ void kBuildVerlet(const float2* __restrict__ p, const int* __restrict__ sorted,
                             const int* __restrict__ start, int* __restrict__ nbr,
                             int* __restrict__ deg, int n, float r2max) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n) return;
  float2 pi_ = p[i];
  int cx = max(0, min(GNX-1, (int)((pi_.x + 1.f) / FH)));
  int cy = max(0, min(GNY-1, (int)((pi_.y + 0.75f) / FH)));
  int cnt = 0;
  for (int oy=-1; oy<=1; ++oy) for (int ox=-1; ox<=1; ++ox) {
    int yy=cy+oy, xx=cx+ox; if(yy<0||yy>=GNY||xx<0||xx>=GNX) continue;
    int c = yy*GNX+xx;
    for (int k=start[c]; k<start[c+1] && cnt<64; ++k) {
      int j = sorted[k]; if (j == i) continue;
      float2 pj = p[j];
      float dx=pi_.x-pj.x, dy=pi_.y-pj.y;
      if (dx*dx+dy*dy < r2max) nbr[i*64 + cnt++] = j;
    }
  }
  deg[i] = cnt;
}
int main() {
  int dev = 0; cudaGetDevice(&dev);
  cudaDeviceProp prop{}; cudaGetDeviceProperties(&prop, dev);
  printf("DEVICE: %s (cc %d.%d, %d SMs)\n\n", prop.name, prop.major, prop.minor, prop.multiProcessorCount);

  // ---- 1) N 体: 直接 O(N^2) vs Barnes-Hut ----
  printf("=== N-BODY: O(N^2) direct vs Barnes-Hut octree ===\n");
  const int ns[] = {4096, 16384, 65536};
  for (int n : ns) {
    std::vector<Body3> h(n);
    for (int i = 0; i < n; ++i) {
      // 均匀球状分布
      float u = (float)((i * 2654435761u) & 0xFFFFFF) / 16777216.f;
      float v = (float)((i * 2246822519u) & 0xFFFFFF) / 16777216.f;
      float w = (float)((i * 3266489917u) & 0xFFFFFF) / 16777216.f;
      float r = 5.f * cbrtf(u);
      float ct = 2.f*v - 1.f, st = sqrtf(std::max(0.f, 1.f-ct*ct));
      h[i] = {r*st*cosf(6.28318f*w), r*st*sinf(6.28318f*w), r*ct, 10.f / n};
    }
    Body3 *dP; float4 *dF;
    CK(cudaMalloc(&dP, n*sizeof(Body3))); CK(cudaMalloc(&dF, n*sizeof(float4)));
    CK(cudaMemcpy(dP, h.data(), n*sizeof(Body3), cudaMemcpyHostToDevice));
    double t0 = now_ms();
    kNbodyDirect<<<(n+255)/256, 256>>>(dP, dF, n, 0.01f);
    CK(cudaDeviceSynchronize());
    double tDirect = now_ms() - t0;
    std::vector<float4> ref(n);
    CK(cudaMemcpy(ref.data(), dF, n*sizeof(float4), cudaMemcpyDeviceToHost));

    BHBuilder bh;
    t0 = now_ms(); bh.build(h);
    double tCpuTree = now_ms() - t0;
    BHNode *dNodes;
    CK(cudaMalloc(&dNodes, bh.nodes.size()*sizeof(BHNode)));
    CK(cudaMemcpy(dNodes, bh.nodes.data(), bh.nodes.size()*sizeof(BHNode), cudaMemcpyHostToDevice));
    for (float theta : {0.5f, 0.8f}) {
      t0 = now_ms();
      kNbodyBH<<<(n+255)/256, 256>>>(dP, dNodes, dF, n, theta*theta, 0.01f);
      CK(cudaDeviceSynchronize());
      double tGpu = now_ms() - t0;
      std::vector<float4> got(n);
      CK(cudaMemcpy(got.data(), dF, n*sizeof(float4), cudaMemcpyDeviceToHost));
      double err = 0.0;
      for (int i = 0; i < n; ++i) {
        float dr = sqrtf((got[i].x-ref[i].x)*(got[i].x-ref[i].x)+
                         (got[i].y-ref[i].y)*(got[i].y-ref[i].y)+
                         (got[i].z-ref[i].z)*(got[i].z-ref[i].z));
        float nr = sqrtf(ref[i].x*ref[i].x+ref[i].y*ref[i].y+ref[i].z*ref[i].z) + 1e-9f;
        err = std::max(err, (double)(dr/nr));
      }
      printf("  N=%6d  direct=%7.2fms | BH(theta=%.1f): cpuTree=%6.2fms gpu=%6.2fms total=%6.2fms "
             "(%.2fx) maxRelErr=%.3e nodes=%zu\n",
             n, tDirect, theta, tCpuTree, tGpu, tCpuTree+tGpu,
             tDirect/(tCpuTree+tGpu), err, bh.nodes.size());
    }
    cudaFree(dNodes); cudaFree(dP); cudaFree(dF);
  }

  // ---- 2) 流体: 网格辅助 Verlet 邻居缓存 vs 每轮重建网格 ----
  printf("\n=== FLUID: per-iteration grid rebuild vs grid-assisted Verlet cache ===\n");
  {
    const int n = 4000;
    std::vector<float2> h(n);
    std::vector<int> hCell(n), hStart(GCELLS+1, 0);
    for (int i = 0; i < n; ++i) {
      int gx = i % 80, gy = i / 80;
      h[i] = make_float2(-0.9f + gx * FSP, -0.7f + gy * FSP * 0.866f);
      int cx = max(0, min(GNX-1, (int)((h[i].x + 1.f) / FH)));
      int cy = max(0, min(GNY-1, (int)((h[i].y + 0.75f) / FH)));
      hCell[i] = cy * GNX + cx;
      ++hStart[hCell[i] + 1];
    }
    for (int c = 0; c < GCELLS; ++c) hStart[c+1] += hStart[c];
    float2 *dP, *dOut; int *dCell, *dCnt, *dCur, *dStart, *dSorted, *dNbr, *dDeg;
    CK(cudaMalloc(&dP, n*sizeof(float2))); CK(cudaMalloc(&dOut, n*sizeof(float2)));
    CK(cudaMalloc(&dCell, n*sizeof(int))); CK(cudaMalloc(&dCnt, GCELLS*sizeof(int)));
    CK(cudaMalloc(&dCur, GCELLS*sizeof(int))); CK(cudaMalloc(&dStart, (GCELLS+1)*sizeof(int)));
    CK(cudaMalloc(&dSorted, n*sizeof(int)));
    CK(cudaMalloc(&dNbr, n*64*sizeof(int))); CK(cudaMalloc(&dDeg, n*sizeof(int)));
    CK(cudaMemcpy(dP, h.data(), n*sizeof(float2), cudaMemcpyHostToDevice));
    CK(cudaMemcpy(dStart, hStart.data(), (GCELLS+1)*sizeof(int), cudaMemcpyHostToDevice));

    // 网格评估核: 用 (cellStart, sorted) 做 3x3 邻域
    auto gridEval = [&]() {
      kGridEval<<<(n+255)/256,256>>>(dP, dSorted, dStart, dOut, n);
    };
    auto gridBuild = [&]() {
      CK(cudaMemset(dCnt, 0, GCELLS*sizeof(int)));
      kCountCells<<<(n+255)/256,256>>>(dP, dCell, dCnt, n);
      CK(cudaMemcpy(dCur, dStart, GCELLS*sizeof(int), cudaMemcpyDeviceToDevice));
      kScatter<<<(n+255)/256,256>>>(dCell, dCur, dSorted, n);
    };
    double t0 = now_ms();
    for (int s = 0; s < 6; ++s) { gridBuild(); gridEval(); }
    CK(cudaDeviceSynchronize());
    double tRebuild = now_ms() - t0;
    t0 = now_ms();
    for (int s = 0; s < 2; ++s) {
      gridBuild();
      kBuildVerlet<<<(n+255)/256,256>>>(dP, dSorted, dStart, dNbr, dDeg, n, (FH+SKIN)*(FH+SKIN));
      for (int it = 0; it < 3; ++it) kEvalNeighbors<<<(n+255)/256,256>>>(dP, dNbr, dDeg, dOut, n);
    }
    CK(cudaDeviceSynchronize());
    double tVerlet = now_ms() - t0;
    printf("  n=%d (6 iterations/frame): rebuild-each-iter=%.3fms | grid+Verlet=%.3fms (%.2fx)\n",
           n, tRebuild, tVerlet, tRebuild / tVerlet);
    cudaFree(dP); cudaFree(dOut); cudaFree(dCell); cudaFree(dCnt); cudaFree(dCur);
    cudaFree(dStart); cudaFree(dSorted); cudaFree(dNbr); cudaFree(dDeg);
  }
  return 0;
}
