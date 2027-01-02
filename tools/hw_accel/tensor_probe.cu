// Tensor Core 可行性基准: cuBLAS FP32 / TF32 / FP16 + 自定义 mma.sync TF32 物理瓦片
// 编译: nvcc -O3 -arch=sm_86 tensor_probe.cu -lcublas -o tensor_probe.exe
#include <cuda_runtime.h>
#include <cublas_v2.h>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <vector>
#include <chrono>

#define CK(x) do { cudaError_t e=(x); if(e!=cudaSuccess){ fprintf(stderr,"CUDA %s:%d %s\n",__FILE__,__LINE__,cudaGetErrorString(e)); exit(1);} } while(0)
#define CKB(x) do { cublasStatus_t e=(x); if(e!=CUBLAS_STATUS_SUCCESS){ fprintf(stderr,"cuBLAS %s:%d status=%d\n",__FILE__,__LINE__,(int)e); exit(1);} } while(0)

// ---- 自定义 mma.sync.m16n8k8 TF32: 每个 warp 计算 16x8 的 C += A*B ----
// A: 16x8 row-major, B: 8x8 col-major(即 8x8 row-major 的转置), C: 16x8 row-major
__global__ void kMmaTf32(const float* __restrict__ A, const float* __restrict__ B,
                         float* __restrict__ C, int M, int N, int K) {
  const int warp = (blockIdx.x * blockDim.x + threadIdx.x) >> 5;
  const int lane = threadIdx.x & 31;
  const int wM = 4, wN = 8;      // 网格: 4 warps 沿 M, 8 warps 沿 N -> 64x64 每 block
  const int bm = (warp / wN) * 16;
  const int bn = (warp % wN) * 8;
  const int g = lane >> 2, t = lane & 3;
  float d0=0, d1=0, d2=0, d3=0;
  for (int k = 0; k < K; k += 8) {
    unsigned a0 = __float_as_uint(A[(bm + g) * K + k + t]);
    unsigned a1 = __float_as_uint(A[(bm + g) * K + k + t + 4]);
    unsigned a2 = __float_as_uint(A[(bm + g + 8) * K + k + t]);
    unsigned a3 = __float_as_uint(A[(bm + g + 8) * K + k + t + 4]);
    unsigned b0 = __float_as_uint(B[(bn + g) * K + k + t]);
    unsigned b1 = __float_as_uint(B[(bn + g) * K + k + t + 4]);
    asm volatile(
      "mma.sync.aligned.m16n8k8.row.col.f32.tf32.tf32.f32 "
      "{%0,%1,%2,%3}, {%4,%5,%6,%7}, {%8,%9}, {%0,%1,%2,%3};\n"
      : "+f"(d0), "+f"(d1), "+f"(d2), "+f"(d3)
      : "r"(a0), "r"(a1), "r"(a2), "r"(a3), "r"(b0), "r"(b1));
  }
  C[(bm + g) * N + bn + 2 * t] = d0;
  C[(bm + g) * N + bn + 2 * t + 1] = d1;
  C[(bm + g + 8) * N + bn + 2 * t] = d2;
  C[(bm + g + 8) * N + bn + 2 * t + 1] = d3;
}

__global__ void kTileDistanceSimT(const float4* __restrict__ P, float* __restrict__ D, int n) {
  int i = blockIdx.y * blockDim.y + threadIdx.y;
  int j = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= n || j >= n) return;
  float4 a = P[i], b = P[j];
  float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
  D[i * n + j] = dx*dx + dy*dy + dz*dz;
}

static double now_ms() {
  return std::chrono::duration<double, std::milli>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}

int main() {
  cudaDeviceProp prop{};
  CK(cudaGetDeviceProperties(&prop, 0));
  printf("=== DEVICE ===\n");
  int clkKHz = 0;
  cudaDeviceGetAttribute(&clkKHz, cudaDevAttrClockRate, 0);
  printf("name=%s  cc=%d.%d  SMs=%d  clock=%.0f MHz  mem=%lu MB  sharedPerSM=%zu KB\n",
         prop.name, prop.major, prop.minor, prop.multiProcessorCount,
         clkKHz / 1000.0, (unsigned long)(prop.totalGlobalMem >> 20),
         prop.sharedMemPerMultiprocessor >> 10);
  printf("Tensor Core: %s (sm_80+ TF32/FP16 mma.sync)\n", prop.major >= 8 ? "YES" : "NO");
  printf("RT Core:     available via Vulkan rayQuery / DXR (verified separately)\n\n");

  cublasHandle_t h;
  CKB(cublasCreate(&h));
  const int sizes[] = {1024, 2048, 4096};
  for (int N : sizes) {
    const size_t sz = (size_t)N * N;
    std::vector<float> hA(sz), hB(sz);
    for (size_t i = 0; i < sz; ++i) {
      hA[i] = (float)((i * 7 + 13) % 997) / 997.f - 0.5f;
      hB[i] = (float)((i * 11 + 5) % 991) / 991.f - 0.5f;
    }
    float *dA, *dB, *dC;
    CK(cudaMalloc(&dA, sz * sizeof(float)));
    CK(cudaMalloc(&dB, sz * sizeof(float)));
    CK(cudaMalloc(&dC, sz * sizeof(float)));
    CK(cudaMemcpy(dA, hA.data(), sz * sizeof(float), cudaMemcpyHostToDevice));
    CK(cudaMemcpy(dB, hB.data(), sz * sizeof(float), cudaMemcpyHostToDevice));
    const float alpha = 1.f, beta = 0.f;
    const double flops = 2.0 * N * N * N;

    // 1) FP32 CUDA cores
    CKB(cublasSetMathMode(h, CUBLAS_DEFAULT_MATH));
    CKB(cublasSgemm(h, CUBLAS_OP_N, CUBLAS_OP_N, N, N, N, &alpha,
                    dB, N, dA, N, &beta, dC, N));
    CK(cudaDeviceSynchronize());
    double t0 = now_ms();
    for (int r = 0; r < 5; ++r)
      CKB(cublasSgemm(h, CUBLAS_OP_N, CUBLAS_OP_N, N, N, N, &alpha,
                      dB, N, dA, N, &beta, dC, N));
    CK(cudaDeviceSynchronize());
    double tFp32 = (now_ms() - t0) / 5.0;

    // 2) TF32 Tensor Cores
    CKB(cublasSetMathMode(h, CUBLAS_TF32_TENSOR_OP_MATH));
    CKB(cublasSgemm(h, CUBLAS_OP_N, CUBLAS_OP_N, N, N, N, &alpha,
                    dB, N, dA, N, &beta, dC, N));
    CK(cudaDeviceSynchronize());
    t0 = now_ms();
    for (int r = 0; r < 5; ++r)
      CKB(cublasSgemm(h, CUBLAS_OP_N, CUBLAS_OP_N, N, N, N, &alpha,
                      dB, N, dA, N, &beta, dC, N));
    CK(cudaDeviceSynchronize());
    double tTf32 = (now_ms() - t0) / 5.0;

    // 3) FP16 Tensor Cores
    std::vector<__half> hA16(sz), hB16(sz);
    for (size_t i = 0; i < sz; ++i) {
      hA16[i] = __float2half(hA[i]); hB16[i] = __float2half(hB[i]);
    }
    __half *dA16, *dB16, *dC16;
    CK(cudaMalloc(&dA16, sz * sizeof(__half)));
    CK(cudaMalloc(&dB16, sz * sizeof(__half)));
    CK(cudaMalloc(&dC16, sz * sizeof(__half)));
    CK(cudaMemcpy(dA16, hA16.data(), sz * sizeof(__half), cudaMemcpyHostToDevice));
    CK(cudaMemcpy(dB16, hB16.data(), sz * sizeof(__half), cudaMemcpyHostToDevice));
    const __half hAlpha = __float2half(1.f), hBeta = __float2half(0.f);
    CKB(cublasHgemm(h, CUBLAS_OP_N, CUBLAS_OP_N, N, N, N, &hAlpha,
                    dB16, N, dA16, N, &hBeta, dC16, N));
    CK(cudaDeviceSynchronize());
    t0 = now_ms();
    for (int r = 0; r < 5; ++r)
      CKB(cublasHgemm(h, CUBLAS_OP_N, CUBLAS_OP_N, N, N, N, &hAlpha,
                      dB16, N, dA16, N, &hBeta, dC16, N));
    CK(cudaDeviceSynchronize());
    double tFp16 = (now_ms() - t0) / 5.0;

    printf("=== GEMM %dx%d ===\n", N, N);
    printf("  FP32 (CUDA cores) : %6.3f ms  %6.1f GFLOPS\n", tFp32, flops / tFp32 / 1e6);
    printf("  TF32 (Tensor Core): %6.3f ms  %6.1f GFLOPS  (%.2fx)\n", tTf32, flops / tTf32 / 1e6, tFp32 / tTf32);
    printf("  FP16 (Tensor Core): %6.3f ms  %6.1f GFLOPS  (%.2fx)\n", tFp16, flops / tFp16 / 1e6, tFp32 / tFp16);
    cudaFree(dA); cudaFree(dB); cudaFree(dC);
    cudaFree(dA16); cudaFree(dB16); cudaFree(dC16);
  }

  // 自定义 mma.sync TF32 验证 (64x64x1024)
  {
    const int M = 64, N = 64, K = 1024;
    std::vector<float> hA(M * K), hB(N * K);
    for (int i = 0; i < M * K; ++i) hA[i] = (i % 17) / 17.f;
    for (int i = 0; i < N * K; ++i) hB[i] = (i % 19) / 19.f;
    float *dA, *dB, *dC;
    CK(cudaMalloc(&dA, M * K * sizeof(float)));
    CK(cudaMalloc(&dB, N * K * sizeof(float)));
    CK(cudaMalloc(&dC, M * N * sizeof(float)));
    CK(cudaMemcpy(dA, hA.data(), M * K * sizeof(float), cudaMemcpyHostToDevice));
    CK(cudaMemcpy(dB, hB.data(), N * K * sizeof(float), cudaMemcpyHostToDevice));
    kMmaTf32<<<dim3(N / 64, M / 64), 1024>>>(dA, dB, dC, M, N, K);
    CK(cudaDeviceSynchronize());
    std::vector<float> r(M * N);
    CK(cudaMemcpy(r.data(), dC, M * N * sizeof(float), cudaMemcpyDeviceToHost));
    double err = 0;
    for (int i = 0; i < M; ++i) for (int j = 0; j < N; ++j) {
      double ref = 0;
      for (int k = 0; k < K; ++k) ref += (double)hA[i*K+k] * hB[j*K+k];
      err = std::max(err, std::abs(r[i*N+j] - ref) / (1.0 + std::abs(ref)));
    }
    printf("=== custom mma.sync TF32 === max_rel_err=%.2e (TF32 10-bit mantissa)\n", err);
    cudaFree(dA); cudaFree(dB); cudaFree(dC);
  }

  cublasDestroy(h);
  return 0;
}
