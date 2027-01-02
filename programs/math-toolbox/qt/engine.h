#pragma once
// Desmos离线复刻版 · 双引擎抽象接口 (CPU AVX2+OpenMP / NVIDIA CUDA)
#include "latex.h"
#include <memory>
#include <vector>

namespace mt {

struct Viewport {
  double xmin = -10, xmax = 10, ymin = -6.5, ymax = 6.5;
};

class Engine {
public:
  virtual ~Engine() = default;
  virtual const char* name() const = 0;
  virtual bool isGpu() const = 0;
  // 绑定已编译的表达式程序列表 (指针需在引擎生命周期内有效)
  virtual void setPrograms(const std::vector<Program>* progs) = 0;
  // 显式函数 y=f(x): 在 [xmin,xmax] 上并行采样 count 点, 写入 outY
  virtual void evalExplicit(int idx, const Viewport& vp, int count, double* outY) = 0;
  // 隐式方程 / 不等式 / 含积分的二维场: 在视口上并行求值 w*h 网格
  virtual void evalGrid(int idx, const Viewport& vp, int w, int h, double* outField) = 0;
  // 标量求值 (常量/参数/滑杆)
  virtual double evalScalar(int idx, double x = 0, double y = 0, double t = 0) = 0;
};

std::unique_ptr<Engine> makeCpuEngine();
std::unique_ptr<Engine> makeGpuEngine();  // 无 CUDA 时返回 nullptr

} // namespace mt
