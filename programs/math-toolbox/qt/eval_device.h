#pragma once
// Desmos离线复刻版 · CPU / CUDA 共享的字节码求值器
// 相同源码在 MSVC(AVX2+OpenMP) 与 nvcc 上编译, 保证两套引擎数值语义一致。
#include "latex.h"
#include <cmath>

#ifdef __CUDACC__
#define MT_HD __host__ __device__ __forceinline__
#define MT_CONST static constexpr
#else
#define MT_HD inline
#define MT_CONST static const
#endif

namespace mt {
namespace dev {

constexpr int kStack = 48;
constexpr double kPi = 3.14159265358979323846;

// 32 点 Gauss-Legendre 节点与权重 (区间 [-1,1]), 精确至 63 次多项式
MT_CONST double kGlX[32] = {
-0.99726386184948157,-0.98561151154526838,-0.96476225558750639,-0.93490607593773967,
-0.89632115576605209,-0.84936761373256997,-0.79448379596794239,-0.73218211874028971,
-0.66304426693021523,-0.5877157572407623,-0.50689990893222936,-0.42135127613063533,
-0.33186860228212767,-0.23928736225213706,-0.14447196158279649,-0.04830766568773831,
 0.04830766568773831, 0.14447196158279649, 0.23928736225213706, 0.33186860228212767,
 0.42135127613063533, 0.50689990893222936, 0.5877157572407623, 0.66304426693021523,
 0.73218211874028971, 0.79448379596794239, 0.84936761373256997, 0.89632115576605209,
 0.93490607593773967, 0.96476225558750639, 0.98561151154526838, 0.99726386184948157
};
MT_CONST double kGlW[32] = {
 0.0070186100094701363,0.016274394730905709,0.025392065309262142,0.034273862913021418,
 0.042835898022226697,0.050998059262376147,0.058684093478535579,0.065822222776361947,
 0.072345794108848616,0.078193895787070436,0.083311924226946721,0.087652093004403742,
 0.091173878695763905,0.093844399080804553,0.095638720079274861,0.096540088514727854,
 0.096540088514727854,0.095638720079274861,0.093844399080804553,0.091173878695763905,
 0.087652093004403742,0.083311924226946721,0.078193895787070436,0.072345794108848616,
 0.065822222776361947,0.058684093478535579,0.050998059262376147,0.042835898022226697,
 0.034273862913021418,0.025392065309262142,0.016274394730905709,0.0070186100094701363
};
#ifdef __CUDACC__
// 设备端常量表 (主机端常量表在 host pass 使用, 设备 pass 只引用此表)
__device__ __constant__ double kGlXD[32] = {
-0.99726386184948157,-0.98561151154526838,-0.96476225558750639,-0.93490607593773967,
-0.89632115576605209,-0.84936761373256997,-0.79448379596794239,-0.73218211874028971,
-0.66304426693021523,-0.5877157572407623,-0.50689990893222936,-0.42135127613063533,
-0.33186860228212767,-0.23928736225213706,-0.14447196158279649,-0.04830766568773831,
 0.04830766568773831, 0.14447196158279649, 0.23928736225213706, 0.33186860228212767,
 0.42135127613063533, 0.50689990893222936, 0.5877157572407623, 0.66304426693021523,
 0.73218211874028971, 0.79448379596794239, 0.84936761373256997, 0.89632115576605209,
 0.93490607593773967, 0.96476225558750639, 0.98561151154526838, 0.99726386184948157
};
__device__ __constant__ double kGlWD[32] = {
 0.0070186100094701363,0.016274394730905709,0.025392065309262142,0.034273862913021418,
 0.042835898022226697,0.050998059262376147,0.058684093478535579,0.065822222776361947,
 0.072345794108848616,0.078193895787070436,0.083311924226946721,0.087652093004403742,
 0.091173878695763905,0.093844399080804553,0.095638720079274861,0.096540088514727854,
 0.096540088514727854,0.095638720079274861,0.093844399080804553,0.091173878695763905,
 0.087652093004403742,0.083311924226946721,0.078193895787070436,0.072345794108848616,
 0.065822222776361947,0.058684093478535579,0.050998059262376147,0.042835898022226697,
 0.034273862913021418,0.025392065309262142,0.016274394730905709,0.0070186100094701363
};
#endif

// 将字节码段 [off, off+len) 执行, 结果写入 out; 返回 false 表示栈溢出/非法指令
// boundSlot >= 0 表示该段为积分/求和子程序, 变量槽 boundSlot 由绑定变量值提供
// 使用显式帧栈迭代实现 (设备端不支持递归调用), 最多嵌套 4 层。
MT_HD bool runCode(const Instr* code, int off, int len,
                   const double* params, int nParams,
                   double x, double y, double t, double boundVal, int boundSlot,
                   double& out, int depth = 0) {
  constexpr int kMaxFrames = 4;
  double st[kStack];
  int sp = 0;
  struct Frame {
    int off, len, k, spBase;
    int kind;       // 0 普通指令段 / 1 定积分 / 2 求和
    int slot;       // 绑定变量槽
    int q;          // 子区间/求和下标
    int depth;      // 嵌套深度
    int cnt;        // 求和上限 (Sum 有效)
    double bval;    // 绑定变量当前值
    double lo, mid, half, acc;
  };
  Frame fr[kMaxFrames];
  int nf = 0;
  auto getVar = [&](int slot, double bv, int bs) -> double {
    if (slot == bs) return bv;   // 子程序绑定变量优先于外层 x/y/t
    if (slot == 0) return x;
    if (slot == 1) return y;
    if (slot == 2) return t;
    int i = slot - 3;
    return (i >= 0 && i < nParams) ? params[i] : 1.0;
  };
  Frame root{};
  root.off = off; root.len = len; root.k = 0; root.spBase = 0; root.kind = 0;
  root.slot = boundSlot; root.q = 0; root.depth = depth; root.cnt = 0; root.bval = boundVal;
  root.lo = root.mid = root.half = root.acc = 0.0;
  fr[nf++] = root;

  while (nf > 0) {
    Frame& f = fr[nf - 1];
    // 积分/求和帧: 驱动子区间迭代
    if (f.kind != 0) {
      const bool done = (f.kind == 1) ? (f.q >= 32) : (f.q > f.cnt);
      if (done) {
        if (f.spBase < 0 || f.spBase >= kStack) return false;
        st[f.spBase] = f.acc;
        sp = f.spBase + 1;
        --nf;
        continue;
      }
      double u;
      if (f.kind == 1) {
#ifdef __CUDA_ARCH__
        const double* gx = kGlXD;
#else
        const double* gx = kGlX;
#endif
        u = f.mid + f.half * gx[f.q];
      } else {
        u = f.lo + (double)f.q;
      }
      ++f.q;
      if (nf >= kMaxFrames) return false;
      Frame c{};
      c.off = f.off; c.len = f.len; c.k = 0; c.spBase = sp;
      c.kind = 0; c.slot = f.slot; c.q = 0; c.depth = f.depth + 1; c.cnt = 0;
      c.bval = u; c.lo = c.mid = c.half = c.acc = 0.0;
      fr[nf++] = c;
      continue;
    }
    if (f.k >= f.len) {
      const double r = (sp > f.spBase) ? st[sp - 1] : 0.0;
      sp = f.spBase;
      if (nf == 1) { out = r; return true; }
      Frame& p = fr[nf - 2];
      if (p.kind == 1) {
#ifdef __CUDA_ARCH__
        const double* gw = kGlWD;
#else
        const double* gw = kGlW;
#endif
        p.acc += gw[p.q - 1] * r * p.half;
      } else {
        p.acc += r;
      }
      --nf;
      continue;
    }
    const Instr& in = code[f.off + f.k];
    ++f.k;
    switch (in.op) {
      case Op::Const: if (sp >= kStack) return false; st[sp++] = in.imm; break;
      case Op::VarX:  if (sp >= kStack) return false; st[sp++] = x; break;
      case Op::VarY:  if (sp >= kStack) return false; st[sp++] = y; break;
      case Op::VarT:  if (sp >= kStack) return false; st[sp++] = t; break;
      case Op::Param: if (sp >= kStack) return false; st[sp++] = getVar((int)in.imm, f.bval, f.slot); break;
      case Op::Add: case Op::Sub: case Op::Mul: case Op::Div: case Op::Pow:
      case Op::Eq: case Op::Lt: case Op::Le: case Op::Gt: case Op::Ge:
      case Op::And: case Op::Or: case Op::Min: case Op::Max: {
        if (sp - f.spBase < 2) return false;
        double a = st[--sp], b = st[--sp];
        double r = 0;
        switch (in.op) {
          case Op::Add: r = b + a; break;
          case Op::Sub: r = b - a; break;
          case Op::Mul: r = b * a; break;
          case Op::Div: r = (a == 0.0) ? NAN : (b / a); break;
          case Op::Pow: r = pow(b, a); break;
          case Op::Eq:  r = (fabs(b - a) < 1e-9) ? 1.0 : 0.0; break;
          case Op::Lt:  r = (b < a) ? 1.0 : 0.0; break;
          case Op::Le:  r = (b <= a) ? 1.0 : 0.0; break;
          case Op::Gt:  r = (b > a) ? 1.0 : 0.0; break;
          case Op::Ge:  r = (b >= a) ? 1.0 : 0.0; break;
          case Op::And: r = (b != 0.0 && a != 0.0) ? 1.0 : 0.0; break;
          case Op::Or:  r = (b != 0.0 || a != 0.0) ? 1.0 : 0.0; break;
          case Op::Min: r = (b < a) ? b : a; break;
          case Op::Max: r = (b > a) ? b : a; break;
          default: break;
        }
        st[sp++] = r;
        break;
      }
      case Op::Neg: if (sp - f.spBase < 1) return false; st[sp-1] = -st[sp-1]; break;
      case Op::Sin: if (sp - f.spBase < 1) return false; st[sp-1] = sin(st[sp-1]); break;
      case Op::Cos: if (sp - f.spBase < 1) return false; st[sp-1] = cos(st[sp-1]); break;
      case Op::Tan: if (sp - f.spBase < 1) return false; st[sp-1] = tan(st[sp-1]); break;
      case Op::Asin: if (sp - f.spBase < 1) return false; st[sp-1] = asin(st[sp-1]); break;
      case Op::Acos: if (sp - f.spBase < 1) return false; st[sp-1] = acos(st[sp-1]); break;
      case Op::Atan: if (sp - f.spBase < 1) return false; st[sp-1] = atan(st[sp-1]); break;
      case Op::Sinh: if (sp - f.spBase < 1) return false; st[sp-1] = sinh(st[sp-1]); break;
      case Op::Cosh: if (sp - f.spBase < 1) return false; st[sp-1] = cosh(st[sp-1]); break;
      case Op::Tanh: if (sp - f.spBase < 1) return false; st[sp-1] = tanh(st[sp-1]); break;
      case Op::Ln: if (sp - f.spBase < 1) return false; st[sp-1] = log(st[sp-1]); break;
      case Op::Log10: if (sp - f.spBase < 1) return false; st[sp-1] = log10(st[sp-1]); break;
      case Op::Exp: if (sp - f.spBase < 1) return false; st[sp-1] = exp(st[sp-1]); break;
      case Op::Abs: if (sp - f.spBase < 1) return false; st[sp-1] = fabs(st[sp-1]); break;
      case Op::Sqrt: if (sp - f.spBase < 1) return false; st[sp-1] = sqrt(st[sp-1]); break;
      case Op::Floor: if (sp - f.spBase < 1) return false; st[sp-1] = floor(st[sp-1]); break;
      case Op::Ceil: if (sp - f.spBase < 1) return false; st[sp-1] = ceil(st[sp-1]); break;
      case Op::Round: if (sp - f.spBase < 1) return false; st[sp-1] = round(st[sp-1]); break;
      case Op::Sign: if (sp - f.spBase < 1) return false; st[sp-1] = (st[sp-1] > 0) ? 1.0 : ((st[sp-1] < 0) ? -1.0 : 0.0); break;
      case Op::Fact: {
        if (sp - f.spBase < 1) return false;
        double v = st[sp-1];
        // 阶乘按 Gamma 函数解析延拓: x! = Gamma(x+1) (负整数为极点 -> NaN)
        if (v < 0 && floor(v) == v) { st[sp-1] = NAN; break; }
        if (v > 170) { st[sp-1] = INFINITY; break; }
        st[sp-1] = tgamma(v + 1.0); break;
      }
      case Op::NormalPdf: {
        if (sp - f.spBase < 3) return false;
        double s = st[--sp], mu = st[--sp], v = st[--sp];
        st[sp++] = (s > 0) ? exp(-0.5*((v-mu)/s)*((v-mu)/s)) / (s*sqrt(2.0*kPi)) : NAN;
        break;
      }
      case Op::NormalCdf: {
        if (sp - f.spBase < 3) return false;
        double s = st[--sp], mu = st[--sp], v = st[--sp];
        st[sp++] = (s > 0) ? 0.5*(1.0 + erf((v-mu)/(s*sqrt(2.0)))) : NAN;
        break;
      }
      case Op::BinomialPmf: {
        if (sp - f.spBase < 3) return false;
        double kk = st[--sp], pp = st[--sp], nn = st[--sp];
        if (nn < 0 || nn > 170 || kk < 0 || kk > nn || pp < 0 || pp > 1) { st[sp++] = 0; break; }
        double lg = lgamma(nn+1) - lgamma(kk+1) - lgamma(nn-kk+1)
                  + kk*log(fmax(pp,1e-300)) + (nn-kk)*log(fmax(1.0-pp,1e-300));
        st[sp++] = exp(lg);
        break;
      }
      case Op::Sec: if (sp - f.spBase < 1) return false; st[sp-1] = 1.0 / cos(st[sp-1]); break;
      case Op::Csc: if (sp - f.spBase < 1) return false; st[sp-1] = 1.0 / sin(st[sp-1]); break;
      case Op::Cot: if (sp - f.spBase < 1) return false; st[sp-1] = 1.0 / tan(st[sp-1]); break;
      case Op::Asec: if (sp - f.spBase < 1) return false; st[sp-1] = acos(1.0 / st[sp-1]); break;
      case Op::Acsc: if (sp - f.spBase < 1) return false; st[sp-1] = asin(1.0 / st[sp-1]); break;
      case Op::Acot: if (sp - f.spBase < 1) return false; st[sp-1] = atan(1.0 / st[sp-1]); break;
      case Op::Csch: if (sp - f.spBase < 1) return false; st[sp-1] = 1.0 / sinh(st[sp-1]); break;
      case Op::Sech: if (sp - f.spBase < 1) return false; st[sp-1] = 1.0 / cosh(st[sp-1]); break;
      case Op::Coth: if (sp - f.spBase < 1) return false; st[sp-1] = 1.0 / tanh(st[sp-1]); break;
      case Op::Asinh: if (sp - f.spBase < 1) return false; st[sp-1] = asinh(st[sp-1]); break;
      case Op::Acosh: if (sp - f.spBase < 1) return false; st[sp-1] = acosh(st[sp-1]); break;
      case Op::Atanh: if (sp - f.spBase < 1) return false; st[sp-1] = atanh(st[sp-1]); break;
      case Op::Acsch: if (sp - f.spBase < 1) return false; st[sp-1] = asinh(1.0 / st[sp-1]); break;
      case Op::Asech: if (sp - f.spBase < 1) return false; st[sp-1] = acosh(1.0 / st[sp-1]); break;
      case Op::Acoth: if (sp - f.spBase < 1) return false; st[sp-1] = atanh(1.0 / st[sp-1]); break;
      case Op::Mod: case Op::Gcd: case Op::Lcm: case Op::LogBase: {
        if (sp - f.spBase < 2) return false;
        double a = st[--sp], b = st[--sp];
        if (in.op == Op::Mod) st[sp++] = (a == 0.0) ? NAN : (b - a * floor(b / a));
        else if (in.op == Op::LogBase) st[sp++] = log(b) / log(a);
        else {
          if (!(fabs(a) <= 1e15) || !(fabs(b) <= 1e15)) { st[sp++] = NAN; break; }
          long long x = (long long)llround(fabs(b)), y = (long long)llround(fabs(a));
          if (in.op == Op::Gcd) {
            while (y) { long long t = x % y; x = y; y = t; }
            st[sp++] = (double)x;
          } else {
            if (!x || !y) { st[sp++] = 0.0; break; }
            long long g = x, h = y;
            while (h) { long long t = g % h; g = h; h = t; }
            st[sp++] = (double)(x / g) * (double)y;
          }
        }
        break;
      }
      case Op::Integral: case Op::Sum: {
        if (sp - f.spBase < 2) return false;
        if (f.depth >= 2 || nf >= kMaxFrames) return false;
        double hi = st[--sp], lo = st[--sp];
        Frame c{};
        c.off = in.a; c.len = in.b; c.k = 0; c.spBase = sp;
        c.kind = (in.op == Op::Integral) ? 1 : 2;
        c.slot = (int)in.imm; c.q = 0; c.depth = f.depth + 1; c.cnt = 0;
        c.bval = 0.0; c.acc = 0.0;
        if (c.kind == 1) {
          c.mid = 0.5*(hi + lo); c.half = 0.5*(hi - lo); c.lo = lo;
        } else {
          const double span = floor(hi - lo + 1e-9);
          int cnt;
          if (!(span >= 0.0)) cnt = -1;        // 负数 / NaN
          else if (span > 10000.0) cnt = 10000;
          else cnt = (int)span;
          c.cnt = cnt; c.lo = lo; c.mid = c.half = 0.0;
        }
        fr[nf++] = c;
        break;
      }
      case Op::Mask: {
        if (sp - f.spBase < 2) return false;
        double cond = st[--sp], val = st[--sp];
        st[sp++] = (cond > 0.5) ? val : NAN;
        break;
      }
      case Op::ListAt:
      default: return false;
    }
  }
  out = 0.0;
  return true;
}

inline bool evalSample(const Program* p, double x, double y, double t, double& out) {
  if (!p || !p->valid || p->mainLen <= 0) return false;
  return runCode(p->code.data(), 0, p->mainLen, p->params.data(), (int)p->params.size(),
                 x, y, t, 0, -1, out, 0);
}

} // namespace dev
} // namespace mt
