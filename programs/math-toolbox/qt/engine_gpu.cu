// Desmos离线复刻版 · NVIDIA CUDA GPU 引擎 (每采样点/网格点一个线程, 含嵌套定积分并行)
#include "engine.h"
#include "eval_device.h"
#include <cuda_runtime.h>
#include <vector>
#include <algorithm>

#define CK(x) do { cudaError_t e=(x); if (e != cudaSuccess) return nullptr; } while (0)

namespace mt {

// 扁平化的程序描述符 (主机组装后一次上传)
struct ProgDesc {
  int codeOff, codeLen, mainLen;
  int paramOff, paramCount;
  int valid;
};

__device__ static bool evalDevice(const Instr* codeAll, const double* paramsAll,
                                  const ProgDesc& d, double x, double y, double t, double& out) {
  if (!d.valid) return false;
  return dev::runCode(codeAll + d.codeOff, 0, d.mainLen,
                      paramsAll + d.paramOff, d.paramCount, x, y, t, 0, -1, out, 0);
}

__global__ void kExplicit(const Instr* codeAll, const double* paramsAll, const ProgDesc* desc,
                          int idx, double xmin, double xmax, int count, double* outY) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i >= count) return;
  double x = count > 1 ? xmin + (xmax - xmin) * i / (count - 1) : xmin;
  double r = NAN;
  evalDevice(codeAll, paramsAll, desc[idx], x, 0.0, x, r);
  outY[i] = r;
}

__global__ void kGrid(const Instr* codeAll, const double* paramsAll, const ProgDesc* desc,
                      int idx, double xmin, double xmax, double ymin, double ymax,
                      int w, int h, double* outField) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  int j = blockIdx.y * blockDim.y + threadIdx.y;
  if (i >= w || j >= h) return;
  double x = w > 1 ? xmin + (xmax - xmin) * i / (w - 1) : xmin;
  double y = h > 1 ? ymax - (ymax - ymin) * j / (h - 1) : ymax;
  double r = NAN;
  evalDevice(codeAll, paramsAll, desc[idx], x, y, 0.0, r);
  outField[(size_t)j * w + i] = r;
}

class GpuEngine : public Engine {
public:
  GpuEngine() = default;
  ~GpuEngine() override { release(); }
  const char* name() const override { return "NVIDIA CUDA"; }
  bool isGpu() const override { return true; }

  void setPrograms(const std::vector<Program>* progs) override {
    progs_ = progs;
    release();
    if (!progs) return;
    std::vector<Instr> code;
    std::vector<double> params;
    std::vector<ProgDesc> desc;
    for (const Program& p : *progs) {
      ProgDesc d{};
      d.codeOff = (int)code.size();
      d.codeLen = (int)p.code.size();
      d.mainLen = p.mainLen;
      d.paramOff = (int)params.size();
      d.paramCount = (int)p.params.size();
      d.valid = p.valid ? 1 : 0;
      code.insert(code.end(), p.code.begin(), p.code.end());
      params.insert(params.end(), p.params.begin(), p.params.end());
      desc.push_back(d);
    }
    nProgs_ = (int)desc.size();
    if (!code.empty()) {
      if (cudaMalloc(&dCode_, code.size() * sizeof(Instr)) != cudaSuccess) { release(); return; }
      if (cudaMemcpy(dCode_, code.data(), code.size() * sizeof(Instr), cudaMemcpyHostToDevice) != cudaSuccess) { release(); return; }
    }
    if (!params.empty()) {
      if (cudaMalloc(&dParams_, params.size() * sizeof(double)) != cudaSuccess) { release(); return; }
      if (cudaMemcpy(dParams_, params.data(), params.size() * sizeof(double), cudaMemcpyHostToDevice) != cudaSuccess) { release(); return; }
    }
    if (!desc.empty()) {
      if (cudaMalloc(&dDesc_, desc.size() * sizeof(ProgDesc)) != cudaSuccess) { release(); return; }
      if (cudaMemcpy(dDesc_, desc.data(), desc.size() * sizeof(ProgDesc), cudaMemcpyHostToDevice) != cudaSuccess) { release(); return; }
    }
    ready_ = true;
  }

  void evalExplicit(int idx, const Viewport& vp, int count, double* outY) override {
    if (!ready_ || idx < 0 || idx >= nProgs_ || count <= 0) return;
    double* dOut = outBuf((size_t)count);
    if (!dOut) return;
    kExplicit<<<(count + 255) / 256, 256>>>(dCode_, dParams_, dDesc_, idx,
                                            vp.xmin, vp.xmax, count, dOut);
    cudaMemcpy(outY, dOut, (size_t)count * sizeof(double), cudaMemcpyDeviceToHost);
  }

  void evalGrid(int idx, const Viewport& vp, int w, int h, double* outField) override {
    if (!ready_ || idx < 0 || idx >= nProgs_ || w <= 0 || h <= 0) return;
    double* dOut = outBuf((size_t)w * h);
    if (!dOut) return;
    dim3 blk(16, 16), grd((w + 15) / 16, (h + 15) / 16);
    kGrid<<<grd, blk>>>(dCode_, dParams_, dDesc_, idx,
                        vp.xmin, vp.xmax, vp.ymin, vp.ymax, w, h, dOut);
    cudaMemcpy(outField, dOut, (size_t)w * h * sizeof(double), cudaMemcpyDeviceToHost);
  }

  double evalScalar(int idx, double x, double y, double t) override {
    if (!ready_ || idx < 0 || idx >= nProgs_) return NAN;
    ProgDesc d{};
    if (cudaMemcpy(&d, dDesc_ + idx, sizeof(d), cudaMemcpyDeviceToHost) != cudaSuccess) return NAN;
    std::vector<Instr> code(d.codeLen);
    std::vector<double> params(d.paramCount);
    if (d.codeLen) cudaMemcpy(code.data(), dCode_ + d.codeOff, d.codeLen * sizeof(Instr), cudaMemcpyDeviceToHost);
    if (d.paramCount) cudaMemcpy(params.data(), dParams_ + d.paramOff, d.paramCount * sizeof(double), cudaMemcpyDeviceToHost);
    double r = NAN;
    dev::runCode(code.data(), 0, d.mainLen, params.data(), d.paramCount, x, y, t, 0, -1, r, 0);
    return r;
  }

private:
  double* outBuf(size_t n) {
    if (n > (size_t)-1 / sizeof(double)) return nullptr;
    if (n > outCap_) {
      if (dOut_) cudaFree(dOut_);
      dOut_ = nullptr; outCap_ = 0;
      if (cudaMalloc(&dOut_, n * sizeof(double)) != cudaSuccess) return nullptr;
      outCap_ = n;
    }
    return dOut_;
  }
  void release() {
    if (dOut_) cudaFree(dOut_);
    dOut_ = nullptr; outCap_ = 0;
    if (dCode_) cudaFree(dCode_);
    if (dParams_) cudaFree(dParams_);
    if (dDesc_) cudaFree(dDesc_);
    dCode_ = nullptr; dParams_ = nullptr; dDesc_ = nullptr;
    ready_ = false; nProgs_ = 0;
  }
  const std::vector<Program>* progs_ = nullptr;
  Instr* dCode_ = nullptr;
  double* dParams_ = nullptr;
  ProgDesc* dDesc_ = nullptr;
  int nProgs_ = 0;
  bool ready_ = false;
  double* dOut_ = nullptr;
  size_t outCap_ = 0;
};

std::unique_ptr<Engine> makeGpuEngine() {
  int dev = 0, cnt = 0;
  if (cudaGetDeviceCount(&cnt) != cudaSuccess || cnt <= 0) return nullptr;
  cudaSetDevice(dev);
  cudaFree(0);
  return std::make_unique<GpuEngine>();
}

} // namespace mt
