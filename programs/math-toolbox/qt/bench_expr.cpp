// Desmos离线复刻版 · 双引擎 / 数学库性能基准 (标量 libm vs AVX2+SLEEF vs CUDA)
#include "engine.h"
#include <cstdio>
#include <cmath>
#include <chrono>
#include <vector>
#include <string>
#include <omp.h>

static double now_ms() {
  return std::chrono::duration<double, std::milli>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
}

static double scalarExpr(int id, double x, double y) {
  switch (id) {
    case 0: return std::sin(x) * std::cos(y) + std::exp(-(x*x + y*y) * 0.25);
    case 1: return std::sqrt(x*x + y*y) + std::pow(std::fabs(x) + 0.5, 0.7);
    case 2: return std::exp(-0.5 * x * x) / std::sqrt(2.0 * 3.14159265358979323846);
    default: return 0;
  }
}

int main() {
  const char* exprs[] = {
    "\\sin(x)\\cos(y)+\\exp(-(x^2+y^2)/4)",
    "\\sqrt{x^2+y^2}+(|x|+0.5)^{0.7}",
    "normalpdf(x,0,1)",
  };
  std::vector<mt::Program> progs;
  for (const char* s : exprs) {
    std::string err; auto root = mt::parseLatex(s, &err);
    mt::Program p; mt::compile(root, &p, &err); progs.push_back(p);
  }
  auto cpu = mt::makeCpuEngine();
  auto gpu = mt::makeGpuEngine();
  cpu->setPrograms(&progs);
  if (gpu) gpu->setPrograms(&progs);
  mt::Viewport vp{-10, 10, -10, 10};
  const int W = 1024, H = 1024;
  const double N = (double)W * H;
  printf("engines: CPU=%s GPU=%s  grid=%dx%d (%.2fM samples)\n",
         cpu->name(), gpu ? gpu->name() : "-", W, H, N / 1e6);

  const int REPS = 5;
  auto scalarRun = [&](int idx, std::vector<double>& out) {
    double t0 = now_ms();
    #pragma omp parallel for schedule(static)
    for (int j = 0; j < H; ++j) {
      double y = vp.ymax - j * (vp.ymax - vp.ymin) / (H - 1);
      for (int i = 0; i < W; ++i) {
        double x = vp.xmin + i * (vp.xmax - vp.xmin) / (W - 1);
        out[(size_t)j * W + i] = scalarExpr(idx, x, y);
      }
    }
    return now_ms() - t0;
  };
  printf("OpenMP threads: %d\n", omp_get_max_threads());
  for (int idx = 0; idx < 3; ++idx) {
    std::vector<double> a((size_t)W * H), b((size_t)W * H), c((size_t)W * H);
    double tScalar = 1e9, tCpu = 1e9, tGpu = 1e9;
    for (int r = 0; r < REPS; ++r) {
      tScalar = std::min(tScalar, scalarRun(idx, a));
      double t0 = now_ms(); cpu->evalGrid(idx, vp, W, H, b.data()); tCpu = std::min(tCpu, now_ms() - t0);
      if (gpu) { t0 = now_ms(); gpu->evalGrid(idx, vp, W, H, c.data()); tGpu = std::min(tGpu, now_ms() - t0); }
    }
    double diffS = 0, diffG = 0;
    for (size_t i = 0; i < a.size(); ++i) {
      if (std::isfinite(a[i]) && std::isfinite(b[i])) diffS = std::max(diffS, std::abs(a[i] - b[i]));
      if (gpu && std::isfinite(b[i]) && std::isfinite(c[i])) diffG = std::max(diffG, std::abs(b[i] - c[i]));
    }
    printf("[%d] %-42s scalar=%6.2fms  cpu(SLEEF)=%6.2fms (%.2fx)  gpu=%6.2fms (%.2fx)  |err| cpu=%.1e gpu=%.1e\n",
           idx, exprs[idx], tScalar, tCpu, tScalar / tCpu, tGpu, tGpu < 1e8 ? tScalar / tGpu : 0, diffS, diffG);
  }
  return 0;
}
