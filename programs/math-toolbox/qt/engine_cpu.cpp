// Desmos离线复刻版 · CPU 引擎 (AVX2 + OpenMP, 可选 SLEEF 向量数学库)
#include "engine.h"
#include "eval_device.h"
#include <omp.h>
#include <cstring>
#include <algorithm>
#ifdef PS_HAVE_SLEEF
#include <immintrin.h>
#include "sleef.h"
#endif

namespace mt {

namespace {

// 判断程序是否可由 4 路 AVX2 向量解释器执行 (纯算术 + 初等函数, 无积分/关系/掩码)
bool isSimdProgram(const Program& p) {
  if (!p.valid || p.mainLen <= 0 || p.mainLen != (int)p.code.size()) return false;
  for (const Instr& in : p.code) {
    switch (in.op) {
      case Op::Const: case Op::VarX: case Op::VarY: case Op::VarT: case Op::Param:
      case Op::Add: case Op::Sub: case Op::Mul: case Op::Div: case Op::Pow: case Op::Neg:
      case Op::Sin: case Op::Cos: case Op::Tan: case Op::Asin: case Op::Acos: case Op::Atan:
      case Op::Sinh: case Op::Cosh: case Op::Tanh:
      case Op::Ln: case Op::Log10: case Op::Exp: case Op::Abs: case Op::Sqrt:
      case Op::Floor: case Op::Ceil: case Op::Round: case Op::Sign: case Op::Min: case Op::Max:
        break;
      default:
        return false;
    }
  }
  return true;
}

#ifdef PS_HAVE_SLEEF
// 4 路 double 向量字节码解释器: 超越函数走 SLEEF (AVX2, 1 ULP), 其余走 AVX2 内联
__forceinline bool evalSimd(const Program& p, __m256d vx, __m256d vy, __m256d vt, __m256d& out) {
  __m256d st[48];
  int sp = 0;
  const __m256d one = _mm256_set1_pd(1.0);
  const __m256d zero = _mm256_setzero_pd();
  const __m256d signMask = _mm256_set1_pd(-0.0);
  const int nParams = (int)p.params.size();
  for (int k = 0; k < p.mainLen; ++k) {
    const Instr& in = p.code[k];
    switch (in.op) {
      case Op::Const: if (sp >= 48) return false; st[sp++] = _mm256_set1_pd(in.imm); break;
      case Op::VarX:  if (sp >= 48) return false; st[sp++] = vx; break;
      case Op::VarY:  if (sp >= 48) return false; st[sp++] = vy; break;
      case Op::VarT:  if (sp >= 48) return false; st[sp++] = vt; break;
      case Op::Param: {
        if (sp >= 48) return false;
        const int slot = (int)in.imm;
        if (slot == 0) st[sp++] = vx;
        else if (slot == 1) st[sp++] = vy;
        else if (slot == 2) st[sp++] = vt;
        else { int i = slot - 3; st[sp++] = _mm256_set1_pd((i >= 0 && i < nParams) ? p.params[i] : 1.0); }
        break;
      }
      case Op::Add: case Op::Sub: case Op::Mul: case Op::Div: case Op::Pow:
      case Op::Min: case Op::Max: {
        if (sp < 2) return false;
        __m256d a = st[--sp], b = st[--sp], r;
        switch (in.op) {
          case Op::Add: r = _mm256_add_pd(b, a); break;
          case Op::Sub: r = _mm256_sub_pd(b, a); break;
          case Op::Mul: r = _mm256_mul_pd(b, a); break;
          case Op::Div: {
            __m256d z = _mm256_cmp_pd(a, zero, _CMP_EQ_OQ);
            r = _mm256_div_pd(b, a);
            r = _mm256_blendv_pd(r, _mm256_set1_pd(NAN), z);  // 与标量语义一致: 除零 -> NaN
            break;
          }
          case Op::Pow: r = Sleef_powd4_u10avx2(b, a); break;
          case Op::Min: r = _mm256_min_pd(b, a); break;
          default: r = _mm256_max_pd(b, a); break;
        }
        st[sp++] = r;
        break;
      }
      case Op::Neg: if (sp < 1) return false; st[sp-1] = _mm256_xor_pd(st[sp-1], signMask); break;
      case Op::Sin: if (sp < 1) return false; st[sp-1] = Sleef_sind4_u35avx2(st[sp-1]); break;
      case Op::Cos: if (sp < 1) return false; st[sp-1] = Sleef_cosd4_u35avx2(st[sp-1]); break;
      case Op::Tan: if (sp < 1) return false; st[sp-1] = Sleef_tand4_u35avx2(st[sp-1]); break;
      case Op::Asin: if (sp < 1) return false; st[sp-1] = Sleef_asind4_u35avx2(st[sp-1]); break;
      case Op::Acos: if (sp < 1) return false; st[sp-1] = Sleef_acosd4_u35avx2(st[sp-1]); break;
      case Op::Atan: if (sp < 1) return false; st[sp-1] = Sleef_atand4_u35avx2(st[sp-1]); break;
      case Op::Sinh: if (sp < 1) return false; st[sp-1] = Sleef_sinhd4_u35avx2(st[sp-1]); break;
      case Op::Cosh: if (sp < 1) return false; st[sp-1] = Sleef_coshd4_u35avx2(st[sp-1]); break;
      case Op::Tanh: if (sp < 1) return false; st[sp-1] = Sleef_tanhd4_u35avx2(st[sp-1]); break;
      case Op::Ln: if (sp < 1) return false; st[sp-1] = Sleef_logd4_u35avx2(st[sp-1]); break;
      case Op::Log10: if (sp < 1) return false;
        st[sp-1] = _mm256_mul_pd(Sleef_logd4_u35avx2(st[sp-1]), _mm256_set1_pd(0.43429448190325182765)); break;
      case Op::Exp: if (sp < 1) return false; st[sp-1] = Sleef_expd4_u10avx2(st[sp-1]); break;
      case Op::Abs: if (sp < 1) return false; st[sp-1] = Sleef_fabsd4_avx2(st[sp-1]); break;
      case Op::Sqrt: if (sp < 1) return false; st[sp-1] = _mm256_sqrt_pd(st[sp-1]); break;
      case Op::Floor: if (sp < 1) return false; st[sp-1] = Sleef_floord4_avx2(st[sp-1]); break;
      case Op::Ceil: if (sp < 1) return false; st[sp-1] = Sleef_ceild4_avx2(st[sp-1]); break;
      case Op::Round: if (sp < 1) return false; st[sp-1] = Sleef_roundd4_avx2(st[sp-1]); break;
      case Op::Sign: if (sp < 1) return false; {
        __m256d v = st[sp-1];
        __m256d pos = _mm256_and_pd(_mm256_cmp_pd(v, zero, _CMP_GT_OQ), one);
        __m256d neg = _mm256_and_pd(_mm256_cmp_pd(v, zero, _CMP_LT_OQ), _mm256_set1_pd(-1.0));
        st[sp-1] = _mm256_add_pd(pos, neg);
        break;
      }
      default: return false;   // Fact 等走标量路径 (isSimdProgram 未放行)
    }
  }
  if (sp < 1) return false;
  out = st[sp-1];
  return true;
}
#endif

} // namespace

class CpuEngine : public Engine {
public:
  const char* name() const override {
#ifdef PS_HAVE_SLEEF
    return "CPU (AVX2 + SLEEF + OpenMP)";
#else
    return "CPU (AVX2 + OpenMP)";
#endif
  }
  bool isGpu() const override { return false; }
  void setPrograms(const std::vector<Program>* progs) override { progs_ = progs; }

  void evalExplicit(int idx, const Viewport& vp, int count, double* outY) override {
    if (!progs_ || idx < 0 || idx >= (int)progs_->size() || count <= 0) return;
    const Program& p = (*progs_)[idx];
    if (!p.valid) { std::fill(outY, outY + count, NAN); return; }
    const double dx = (vp.xmax - vp.xmin) / (count > 1 ? count - 1 : 1);
#ifdef PS_HAVE_SLEEF
    if (isSimdProgram(p)) {
      const int nBlk = (count + 3) / 4;
      #pragma omp parallel for schedule(static)
      for (int b = 0; b < nBlk; ++b) {
        const int i0 = b * 4;
        const double x0 = vp.xmin + i0 * dx;
        __m256d vx = _mm256_set_pd(x0 + 3 * dx, x0 + 2 * dx, x0 + dx, x0), r;
        if (evalSimd(p, vx, _mm256_setzero_pd(), vx, r)) {
          if (i0 + 4 <= count) _mm256_storeu_pd(outY + i0, r);
          else { double tmp[4]; _mm256_storeu_pd(tmp, r); for (int j = 0; i0 + j < count; ++j) outY[i0 + j] = tmp[j]; }
        } else {
          for (int j = 0; j < 4 && i0 + j < count; ++j) outY[i0 + j] = NAN;
        }
      }
      return;
    }
#endif
    #pragma omp parallel for schedule(static)
    for (int i = 0; i < count; ++i) {
      double r = NAN;
      if (!dev::evalSample(&p, vp.xmin + i * dx, 0.0, vp.xmin + i * dx, r)) r = NAN;
      outY[i] = r;
    }
  }

  void evalGrid(int idx, const Viewport& vp, int w, int h, double* outField) override {
    if (!progs_ || idx < 0 || idx >= (int)progs_->size() || w <= 0 || h <= 0) return;
    const Program& p = (*progs_)[idx];
    if (!p.valid) { std::fill(outField, outField + (size_t)w * h, NAN); return; }
    const double dx = (vp.xmax - vp.xmin) / (w > 1 ? w - 1 : 1);
    const double dy = (vp.ymax - vp.ymin) / (h > 1 ? h - 1 : 1);
#ifdef PS_HAVE_SLEEF
    if (isSimdProgram(p)) {
      #pragma omp parallel for schedule(static)
      for (int j = 0; j < h; ++j) {
        const double y = vp.ymax - j * dy;
        double* row = outField + (size_t)j * w;
        const __m256d vy = _mm256_set1_pd(y);
        const __m256d vt = _mm256_setzero_pd();
        __m256d vx = _mm256_set_pd(vp.xmin + 3 * dx, vp.xmin + 2 * dx, vp.xmin + dx, vp.xmin);
        const __m256d vstep = _mm256_set1_pd(4 * dx);
        for (int i = 0; i < w; i += 4, vx = _mm256_add_pd(vx, vstep)) {
          __m256d r;
          if (evalSimd(p, vx, vy, vt, r)) {
            if (i + 4 <= w) _mm256_storeu_pd(row + i, r);
            else { double tmp[4]; _mm256_storeu_pd(tmp, r); for (int k = 0; k < w - i; ++k) row[i + k] = tmp[k]; }
          } else {
            for (int k = 0; k < 4 && i + k < w; ++k) row[i + k] = NAN;
          }
        }
      }
      return;
    }
#endif
    #pragma omp parallel for schedule(dynamic, 8)
    for (int j = 0; j < h; ++j) {
      const double y = vp.ymax - j * dy;
      double* row = outField + (size_t)j * w;
      for (int i = 0; i < w; ++i) {
        double r = NAN;
        if (!dev::evalSample(&p, vp.xmin + i * dx, y, 0.0, r)) r = NAN;
        row[i] = r;
      }
    }
  }

  double evalScalar(int idx, double x, double y, double t) override {
    if (!progs_ || idx < 0 || idx >= (int)progs_->size()) return NAN;
    double r = NAN;
    return dev::evalSample(&(*progs_)[idx], x, y, t, r) ? r : NAN;
  }

private:
  const std::vector<Program>* progs_ = nullptr;
};

std::unique_ptr<Engine> makeCpuEngine() { return std::make_unique<CpuEngine>(); }

} // namespace mt
