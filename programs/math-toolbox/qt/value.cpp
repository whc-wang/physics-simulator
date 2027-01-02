// Desmos离线复刻版 · AST 级值求值器实现
#include "value.h"
#include "ast_util.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numeric>
#include <functional>
#include <random>

namespace mt {

static const double kPi = 3.14159265358979323846;
static constexpr int kMaxListLen = 100000;

// 分布参数合法性检查: 防止超大循环/内存放大
static bool distParamsValid(const std::string& name, const std::vector<double>& pm) {
  auto fin = [](double v) { return std::isfinite(v); };
  if (name == "normaldist") return pm.size() == 2 && fin(pm[0]) && fin(pm[1]) && pm[1] > 0;
  if (name == "uniformdist") return pm.size() == 2 && fin(pm[0]) && fin(pm[1]) && pm[1] > pm[0];
  if (name == "binomialdist") {
    if (pm.size() != 2 || !fin(pm[0]) || !fin(pm[1])) return false;
    const double n = std::round(pm[0]);
    return n >= 0 && n <= 10000 && pm[1] >= 0 && pm[1] <= 1;
  }
  if (name == "poissondist") return pm.size() == 1 && fin(pm[0]) && pm[0] > 0 && pm[0] <= 10000;
  if (name == "geodist") return pm.size() == 1 && fin(pm[0]) && pm[0] > 0 && pm[0] <= 1;
  if (name == "tdist" || name == "chisqdist") return pm.size() == 1 && fin(pm[0]) && pm[0] > 0 && pm[0] <= 1e6;
  if (name == "discretedist") {
    if (pm.size() < 2 || pm.size() > 200000) return false;
    for (double v : pm) if (!fin(v)) return false;
    return true;
  }
  return false;
}

static NodePtr mkNum(double v) { auto n = std::make_shared<Node>(); n->kind = Kind::Num; n->num = v; return n; }

// ---------------- 特殊函数: 正则化不完全 Beta / Gamma ----------------
static double betacf(double a, double b, double x) {
  const int MAXIT = 200;
  const double EPS = 3e-14, FPMIN = 1e-300;
  double qab = a + b, qap = a + 1, qam = a - 1;
  double c = 1, d = 1 - qab * x / qap;
  if (std::fabs(d) < FPMIN) d = FPMIN;
  d = 1 / d;
  double h = d;
  for (int m = 1; m <= MAXIT; ++m) {
    int m2 = 2 * m;
    double aa = m * (b - m) * x / ((qam + m2) * (a + m2));
    d = 1 + aa * d; if (std::fabs(d) < FPMIN) d = FPMIN;
    c = 1 + aa / c; if (std::fabs(c) < FPMIN) c = FPMIN;
    d = 1 / d; h *= d * c;
    aa = -(a + m) * (qab + m) * x / ((a + m2) * (qap + m2));
    d = 1 + aa * d; if (std::fabs(d) < FPMIN) d = FPMIN;
    c = 1 + aa / c; if (std::fabs(c) < FPMIN) c = FPMIN;
    d = 1 / d; double del = d * c; h *= del;
    if (std::fabs(del - 1) < EPS) break;
  }
  return h;
}

static double betai(double a, double b, double x) {
  if (x <= 0) return 0;
  if (x >= 1) return 1;
  double bt = std::exp(std::lgamma(a + b) - std::lgamma(a) - std::lgamma(b) + a * std::log(x) + b * std::log(1 - x));
  if (x < (a + 1) / (a + b + 2)) return bt * betacf(a, b, x) / a;
  return 1 - bt * betacf(b, a, 1 - x) / b;
}

static double gammp(double a, double x) {
  if (x <= 0) return 0;
  if (x < a + 1) {   // 级数
    double ap = a, sum = 1 / a, del = sum;
    for (int n = 0; n < 500; ++n) {
      ap += 1; del *= x / ap; sum += del;
      if (std::fabs(del) < std::fabs(sum) * 3e-15) break;
    }
    return sum * std::exp(-x + a * std::log(x) - std::lgamma(a));
  }
  // 连分式
  const double FPMIN = 1e-300;
  double b = x + 1 - a, c = 1 / FPMIN, d = 1 / b, h = d;
  for (int i = 1; i <= 500; ++i) {
    double an = -i * (i - a);
    b += 2; d = an * d + b; if (std::fabs(d) < FPMIN) d = FPMIN;
    c = b + an / c; if (std::fabs(c) < FPMIN) c = FPMIN;
    d = 1 / d; double del = d * c; h *= del;
    if (std::fabs(del - 1) < 3e-15) break;
  }
  return 1 - std::exp(-x + a * std::log(x) - std::lgamma(a)) * h;
}

double normCdf(double x) { return 0.5 * (1.0 + std::erf(x / std::sqrt(2.0))); }

double normInv(double p) {
  if (p <= 0) return -INFINITY;
  if (p >= 1) return INFINITY;
  // Acklam 近似 + 一步 Halley 修正
  static const double a[] = {-3.969683028665376e+01, 2.209460984245205e+02, -2.759285104469687e+02,
                             1.383577518672690e+02, -3.066479806614716e+01, 2.506628277459239e+00};
  static const double b[] = {-5.447609879822406e+01, 1.615858368580409e+02, -1.556989798598866e+02,
                             6.680131188771972e+01, -1.328068155288572e+01};
  static const double c[] = {-7.784894002430293e-03, -3.223964580411365e-01, -2.400758277161838e+00,
                             -2.549732539343734e+00, 4.374664141464968e+00, 2.938163982698783e+00};
  static const double d[] = {7.784695709041462e-03, 3.224671290700398e-01, 2.445134137142996e+00,
                             3.754408661907416e+00};
  const double plow = 0.02425, phigh = 1 - plow;
  double q, r, x;
  if (p < plow) {
    q = std::sqrt(-2 * std::log(p));
    x = (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
        ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1);
  } else if (p <= phigh) {
    q = p - 0.5; r = q * q;
    x = (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * q /
        (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1);
  } else {
    q = std::sqrt(-2 * std::log(1 - p));
    x = -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
         ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1);
  }
  const double e = normCdf(x) - p;
  const double u = e * std::sqrt(2 * kPi) * std::exp(x * x / 2);
  x -= u / (1 + x * u / 2);
  return x;
}

// ---------------- 概率分布 ----------------
double distPdf(const std::string& name, const std::vector<double>& pm, double x, bool* ok) {
  if (ok) *ok = true;
  if (!distParamsValid(name, pm)) { if (ok) *ok = false; return NAN; }
  if (name == "normaldist" && pm.size() == 2) {
    const double mu = pm[0], s = pm[1];
    if (s <= 0) { if (ok) *ok = false; return NAN; }
    const double z = (x - mu) / s;
    return std::exp(-0.5 * z * z) / (s * std::sqrt(2 * kPi));
  }
  if (name == "uniformdist" && pm.size() == 2) {
    const double a = pm[0], b = pm[1];
    return (x >= a && x <= b) ? 1.0 / (b - a) : 0.0;
  }
  if (name == "binomialdist" && pm.size() == 2) {
    const double n = std::round(pm[0]), p = pm[1];
    if (x < 0 || x > n || std::fabs(x - std::round(x)) > 1e-9) return 0.0;
    const double k = std::round(x);
    if (p <= 0) return k == 0 ? 1.0 : 0.0;
    if (p >= 1) return k == n ? 1.0 : 0.0;
    const double lg = std::lgamma(n + 1) - std::lgamma(k + 1) - std::lgamma(n - k + 1) +
                      k * std::log(p) + (n - k) * std::log(1 - p);
    return std::exp(lg);
  }
  if (name == "poissondist" && pm.size() == 1) {
    const double lam = pm[0];
    if (x < 0 || std::fabs(x - std::round(x)) > 1e-9) return 0.0;
    return std::exp(-lam + x * std::log(std::max(lam, 1e-300)) - std::lgamma(x + 1));
  }
  if (name == "geodist" && pm.size() == 1) {
    const double p = pm[0];
    if (x < 1 || std::fabs(x - std::round(x)) > 1e-9) return 0.0;
    return p * std::pow(1 - p, x - 1);
  }
  if (name == "tdist" && pm.size() == 1) {
    const double v = pm[0];
    return std::exp(std::lgamma((v + 1) / 2) - std::lgamma(v / 2)) / std::sqrt(v * kPi) *
           std::pow(1 + x * x / v, -(v + 1) / 2);
  }
  if (name == "chisqdist" && pm.size() == 1) {
    const double k = pm[0];
    if (x < 0) return 0.0;
    return std::exp((k / 2 - 1) * std::log(std::max(x, 1e-300)) - x / 2 - (k / 2) * std::log(2) - std::lgamma(k / 2));
  }
  if (name == "discretedist" && pm.size() >= 2) {
    const int half = (int)pm.size() / 2;
    const double k = std::round(x);
    if (k < 1 || k > half || std::fabs(x - k) > 1e-9) return 0.0;
    return pm[(int)k - 1 + half];
  }
  if (ok) *ok = false;
  return NAN;
}

double distCdf(const std::string& name, const std::vector<double>& pm, double x, bool* ok) {
  if (ok) *ok = true;
  if (!distParamsValid(name, pm)) { if (ok) *ok = false; return NAN; }
  if (name == "normaldist" && pm.size() == 2) return normCdf((x - pm[0]) / pm[1]);
  if (name == "uniformdist" && pm.size() == 2) {
    if (x < pm[0]) return 0; if (x > pm[1]) return 1;
    return (x - pm[0]) / (pm[1] - pm[0]);
  }
  if (name == "binomialdist" && pm.size() == 2) {
    const double n = std::round(pm[0]);
    double s = 0;
    for (int k = 0; k <= (int)n && k <= x + 1e-9; ++k) s += distPdf(name, pm, k);
    return s;
  }
  if (name == "poissondist" && pm.size() == 1) {
    const double xf = std::floor(x + 1e-9);
    if (!(xf > 0)) return 0;
    if (xf > 100000.0) return 1.0;
    const int kx = (int)xf;
    double s = 0;
    for (int k = 0; k <= kx; ++k) s += distPdf(name, pm, k);
    return s;
  }
  if (name == "geodist" && pm.size() == 1) {
    const double p = pm[0];
    if (x < 1) return 0;
    return 1 - std::pow(1 - p, std::floor(x + 1e-9));
  }
  if (name == "tdist" && pm.size() == 1) {
    const double v = pm[0];
    const double t = v / (v + x * x);
    const double ib = betai(v / 2, 0.5, t);
    return x >= 0 ? 1 - 0.5 * ib : 0.5 * ib;
  }
  if (name == "chisqdist" && pm.size() == 1) {
    return x <= 0 ? 0 : gammp(pm[0] / 2, x / 2);
  }
  if (name == "discretedist" && pm.size() >= 2) {
    const int half = (int)pm.size() / 2;
    double s = 0;
    for (int k = 1; k <= half && k <= x + 1e-9; ++k) s += pm[k - 1 + half];
    return s;
  }
  if (ok) *ok = false;
  return NAN;
}

double distInv(const std::string& name, const std::vector<double>& pm, double p, bool* ok) {
  if (ok) *ok = true;
  if (!distParamsValid(name, pm)) { if (ok) *ok = false; return NAN; }
  if (p < 0 || p > 1) { if (ok) *ok = false; return NAN; }
  if (name == "normaldist" && pm.size() == 2) return pm[0] + pm[1] * normInv(p);
  if (name == "uniformdist" && pm.size() == 2) return pm[0] + p * (pm[1] - pm[0]);
  if (name == "binomialdist" && pm.size() == 2) {
    const double n = std::round(pm[0]);
    double s = 0;
    for (int k = 0; k <= (int)n; ++k) { s += distPdf(name, pm, k); if (s >= p - 1e-12) return k; }
    return n;
  }
  if (name == "poissondist" && pm.size() == 1) {
    double s = 0;
    for (int k = 0; k < 100000; ++k) { s += distPdf(name, pm, k); if (s >= p - 1e-12) return k; }
    return NAN;
  }
  if (name == "geodist" && pm.size() == 1) {
    return std::ceil(std::log(1 - p) / std::log(1 - pm[0]));
  }
  if (name == "discretedist" && pm.size() >= 2) {
    const int half = (int)pm.size() / 2;
    double s = 0;
    for (int k = 1; k <= half; ++k) { s += pm[k - 1 + half]; if (s >= p - 1e-12) return k; }
    return half;
  }
  // 连续分布 (t, chisq): 二分法
  double lo = (name == "chisqdist") ? 0 : -1e4, hi = 1e4;
  for (int it = 0; it < 200; ++it) {
    const double mid = 0.5 * (lo + hi);
    if (distCdf(name, pm, mid, ok) < p) lo = mid; else hi = mid;
    if (hi - lo < 1e-12 * (1 + std::fabs(mid))) break;
  }
  return 0.5 * (lo + hi);
}

std::string distLabel(const std::string& name, const std::vector<double>& pm) {
  std::string s = name + "(";
  for (size_t i = 0; i < pm.size(); ++i) { if (i) s += ", "; s += std::to_string(pm[i]); }
  return s + ")";
}

// ---------------- 自由变量检测 ----------------
bool hasFreeVar(const NodePtr& n) {
  if (!n) return false;
  if (n->kind == Kind::Var) {
    const std::string& nm = n->name;
    if (nm == "x" || nm == "y" || nm == "t" || nm == "theta") return true;
    return false;
  }
  if (n->kind == Kind::Integral || n->kind == Kind::Sum || n->kind == Kind::Prod || n->kind == Kind::Diff) {
    if (hasFreeVar(n->lo) || hasFreeVar(n->hi)) return true;
    const std::string bv = n->boundVar;
    // 绑定变量本身不算自由变量: 临时屏蔽
    std::function<bool(const NodePtr&)> scan = [&](const NodePtr& m) -> bool {
      if (!m) return false;
      if (m->kind == Kind::Var) {
        if (m->name == bv) return false;
        return m->name == "x" || m->name == "y" || m->name == "t" || m->name == "theta";
      }
      for (const auto& c : m->ch) if (scan(c)) return true;
      if (scan(m->lo) || scan(m->hi)) return true;
      return false;
    };
    return n->ch.empty() ? false : scan(n->ch[0]);
  }
  for (const auto& c : n->ch) if (hasFreeVar(c)) return true;
  if (hasFreeVar(n->lo) || hasFreeVar(n->hi)) return true;
  return false;
}

// ---------------- 求值器 ----------------
namespace {

class Evaluator {
public:
  Evaluator(const EvalCtx& c, int depth = 0) : ctx(c), depth(depth) {}

  Value eval(const NodePtr& n, bool* ok) {
    if (!n || depth > 48) { *ok = false; return Value(); }
    switch (n->kind) {
      case Kind::Num: *ok = true; return Value::number(n->num);
      case Kind::Var: {
        auto it = ctx.globals.find(n->name);
        if (it != ctx.globals.end()) { *ok = true; return it->second; }
        auto iv = ctx.vars.find(n->name);
        if (iv != ctx.vars.end()) { *ok = true; return Value::number(iv->second); }
        if (n->name == "pi") { *ok = true; return Value::number(kPi); }
        if (n->name == "e") { *ok = true; return Value::number(2.71828182845904523536); }
        if (n->name == "tau") { *ok = true; return Value::number(2 * kPi); }
        if (n->name == "inf") { *ok = true; return Value::number(INFINITY); }
        if (n->name == "matrix") { *ok = true; return Value::fromMatrix(Matrix(2, 2, 0.0)); }
        *ok = false; return Value();
      }
      case Kind::Neg: {
        Value a = eval(n->ch[0], ok); if (!*ok) return Value();
        return mapUnary(a, [](double v) { return -v; }, ok);
      }
      case Kind::Add: case Kind::Sub: case Kind::Mul: case Kind::Div: case Kind::Pow:
        return evalBinary(n, ok);
      case Kind::Eq: case Kind::Lt: case Kind::Le: case Kind::Gt: case Kind::Ge: case Kind::And: case Kind::Or:
        return evalCompare(n, ok);
      case Kind::List: {
        if ((int)n->ch.size() > kMaxListLen) { *ok = false; return Value(); }
        std::vector<double> v;
        for (const auto& c : n->ch) {
          bool k = true; Value e = eval(c, &k);
          if (!k || e.type != Value::Num) { *ok = false; return Value(); }
          v.push_back(e.num);
        }
        *ok = true; return Value::fromList(v);
      }
      case Kind::Matrix: {
        if (n->rows <= 0 || n->cols <= 0 || n->rows > kMaxMatrixRows || n->cols > kMaxMatrixCols ||
            (long long)n->rows * n->cols > kMaxMatrixElems || (int)n->ch.size() < n->rows * n->cols) {
          *ok = false; return Value();
        }
        Matrix M(n->rows, n->cols);
        for (int i = 0; i < n->rows * n->cols; ++i) {
          bool k = true; Value e = eval(n->ch[(size_t)i], &k);
          if (!k || e.type != Value::Num) { *ok = false; return Value(); }
          M.a[(size_t)i] = e.num;
        }
        *ok = true; return Value::fromMatrix(M);
      }
      case Kind::Point: {
        // (x,y) 常量点求值 (列表在顶层处理)
        if (n->ch.size() == 2) {
          bool k1 = true, k2 = true;
          Value x = eval(n->ch[0], &k1), y = eval(n->ch[1], &k2);
          if (k1 && k2 && x.type == Value::Num && y.type == Value::Num) {
            *ok = true; std::vector<double> v = {x.num, y.num}; return Value::fromList(v);
          }
        }
        *ok = false; return Value();
      }
      case Kind::Call: return evalCall(n, ok);
      default: *ok = false; return Value();
    }
  }

private:
  const EvalCtx& ctx;
  int depth;

  Value mapUnary(const Value& a, const std::function<double(double)>& f, bool* ok) {
    if (a.type == Value::Num) { *ok = true; return Value::number(f(a.num)); }
    if (a.type == Value::List) {
      std::vector<double> r = a.list;
      for (double& v : r) v = f(v);
      *ok = true; return Value::fromList(r);
    }
    if (a.type == Value::Matrix) {
      Matrix m = a.mat;
      for (double& v : m.a) v = f(v);
      *ok = true; return Value::fromMatrix(m);
    }
    *ok = false; return Value();
  }

  Value mapBinary(const Value& a, const Value& b, const std::function<double(double, double)>& f, bool* ok) {
    if (a.type == Value::Num && b.type == Value::Num) { *ok = true; return Value::number(f(a.num, b.num)); }
    if (a.type == Value::List && b.type == Value::Num) {
      std::vector<double> r = a.list; for (double& v : r) v = f(v, b.num);
      *ok = true; return Value::fromList(r);
    }
    if (a.type == Value::Num && b.type == Value::List) {
      std::vector<double> r = b.list; for (double& v : r) v = f(a.num, v);
      *ok = true; return Value::fromList(r);
    }
    if (a.type == Value::List && b.type == Value::List) {
      if (a.list.size() != b.list.size()) { *ok = false; return Value(); }
      std::vector<double> r(a.list.size());
      for (size_t i = 0; i < r.size(); ++i) r[i] = f(a.list[i], b.list[i]);
      *ok = true; return Value::fromList(r);
    }
    if (a.type == Value::Matrix && b.type == Value::Num) {
      Matrix m = a.mat; for (double& v : m.a) v = f(v, b.num);
      *ok = true; return Value::fromMatrix(m);
    }
    if (a.type == Value::Num && b.type == Value::Matrix) {
      Matrix m = b.mat; for (double& v : m.a) v = f(a.num, v);
      *ok = true; return Value::fromMatrix(m);
    }
    *ok = false; return Value();
  }

  Value evalBinary(const NodePtr& n, bool* ok) {
    // 矩阵转置: A^T
    if (n->kind == Kind::Pow && n->ch.size() == 2 && n->ch[1] && n->ch[1]->kind == Kind::Var && n->ch[1]->name == "T") {
      bool k = true; Value a = eval(n->ch[0], &k);
      if (k && a.type == Value::Matrix) { *ok = true; return Value::fromMatrix(matTranspose(a.mat)); }
      *ok = false; return Value();
    }
    Value a = eval(n->ch[0], ok); if (!*ok) return Value();
    Value b = eval(n->ch[1], ok); if (!*ok) return Value();
    switch (n->kind) {
      case Kind::Add:
        if (a.type == Value::Matrix && b.type == Value::Matrix) {
          bool k = true; Matrix m = matAdd(a.mat, b.mat, &k); *ok = k;
          return k ? Value::fromMatrix(m) : Value();
        }
        return mapBinary(a, b, [](double x, double y) { return x + y; }, ok);
      case Kind::Sub:
        if (a.type == Value::Matrix && b.type == Value::Matrix) {
          bool k = true; Matrix m = matSub(a.mat, b.mat, &k); *ok = k;
          return k ? Value::fromMatrix(m) : Value();
        }
        return mapBinary(a, b, [](double x, double y) { return x - y; }, ok);
      case Kind::Mul:
        if (a.type == Value::Matrix && b.type == Value::Matrix) {
          bool k = true; Matrix m = matMul(a.mat, b.mat, &k); *ok = k;
          return k ? Value::fromMatrix(m) : Value();
        }
        return mapBinary(a, b, [](double x, double y) { return x * y; }, ok);
      case Kind::Div:
        return mapBinary(a, b, [](double x, double y) { return y == 0 ? NAN : x / y; }, ok);
      case Kind::Pow:
        if (a.type == Value::Matrix && b.type == Value::Num) {
          bool k = true;
          if (b.num == -1) { Matrix m = matInverse(a.mat, &k); *ok = k; return k ? Value::fromMatrix(m) : Value(); }
          if (std::isfinite(b.num) && b.num == std::floor(b.num) && std::fabs(b.num) <= 64.0) {
            Matrix m = matPow(a.mat, (int)b.num, &k); *ok = k; return k ? Value::fromMatrix(m) : Value();
          }
          *ok = false; return Value();
        }
        return mapBinary(a, b, [](double x, double y) { return std::pow(x, y); }, ok);
      default: *ok = false; return Value();
    }
  }

  Value evalCompare(const NodePtr& n, bool* ok) {
    if (n->kind == Kind::And || n->kind == Kind::Or) {
      bool k1 = true, k2 = true;
      Value a = eval(n->ch[0], &k1), b = eval(n->ch[1], &k2);
      if (!k1 || !k2 || a.type != Value::Num || b.type != Value::Num) { *ok = false; return Value(); }
      *ok = true;
      return Value::number(n->kind == Kind::And ? ((a.num != 0 && b.num != 0) ? 1 : 0)
                                                : ((a.num != 0 || b.num != 0) ? 1 : 0));
    }
    Value a = eval(n->ch[0], ok); if (!*ok) return Value();
    Value b = eval(n->ch[1], ok); if (!*ok) return Value();
    if (a.type != Value::Num || b.type != Value::Num) { *ok = false; return Value(); }
    *ok = true;
    switch (n->kind) {
      case Kind::Eq: return Value::number(std::fabs(a.num - b.num) < 1e-9 ? 1 : 0);
      case Kind::Lt: return Value::number(a.num < b.num ? 1 : 0);
      case Kind::Le: return Value::number(a.num <= b.num ? 1 : 0);
      case Kind::Gt: return Value::number(a.num > b.num ? 1 : 0);
      case Kind::Ge: return Value::number(a.num >= b.num ? 1 : 0);
      default: return Value::number(0);
    }
  }

  bool numArg(const NodePtr& n, double* out) {
    bool k = true; Value v = eval(n, &k);
    if (!k || v.type != Value::Num) return false;
    *out = v.num; return true;
  }

  Value listArg(const NodePtr& n, bool* ok) {
    Value v = eval(n, ok);
    if (!*ok) return Value();
    if (v.type == Value::Matrix) {
      // 矩阵按行展开为列表
      return Value::fromList(v.mat.a);
    }
    if (v.type != Value::List) { *ok = false; return Value(); }
    return v;
  }

  // 下标/切片: spec 为数值或 __range__(lo,hi)
  struct Spec { int lo = 1, hi = 1; };
  bool evalSpec(const NodePtr& s, Spec* out) {
    auto toIndex = [](double v, int* dst) -> bool {
      if (!std::isfinite(v) || std::fabs(v) > 1e7) return false;
      *dst = (int)std::lround(v); return true;
    };
    if (s && s->kind == Kind::Call && s->name == "__range__" && s->ch.size() == 2) {
      double a, b;
      if (!numArg(s->ch[0], &a) || !numArg(s->ch[1], &b)) return false;
      return toIndex(a, &out->lo) && toIndex(b, &out->hi);
    }
    double v;
    if (!numArg(s, &v)) return false;
    int idx = 0;
    if (!toIndex(v, &idx)) return false;
    out->lo = out->hi = idx;
    return true;
  }

  Value evalIndex(const Value& base, const std::vector<NodePtr>& specs, bool* ok) {
    std::vector<Spec> sp;
    for (const auto& s : specs) { Spec q; if (!evalSpec(s, &q)) { *ok = false; return Value(); } sp.push_back(q); }
    if (base.type == Value::List) {
      if (sp.empty() || sp.size() > 1) { *ok = false; return Value(); }
      const int n = (int)base.list.size();
      Spec s = sp[0];
      if (s.lo < 1 || s.hi > n || s.lo > s.hi) { *ok = false; return Value(); }
      if (s.lo == s.hi) { *ok = true; return Value::number(base.list[s.lo - 1]); }
      std::vector<double> r(base.list.begin() + (s.lo - 1), base.list.begin() + s.hi);
      *ok = true; return Value::fromList(r);
    }
    if (base.type == Value::Matrix) {
      const Matrix& M = base.mat;
      if (sp.size() == 1) {   // A[i] -> 第 i 行 (列表) 或行切片矩阵
        Spec s = sp[0];
        if (s.lo < 1 || s.hi > M.rows || s.lo > s.hi) { *ok = false; return Value(); }
        if (s.lo == s.hi) {
          std::vector<double> row(M.cols);
          for (int j = 0; j < M.cols; ++j) row[j] = M.at(s.lo - 1, j);
          *ok = true; return Value::fromList(row);
        }
        Matrix R(s.hi - s.lo + 1, M.cols);
        for (int i = s.lo; i <= s.hi; ++i) for (int j = 0; j < M.cols; ++j) R.at(i - s.lo, j) = M.at(i - 1, j);
        *ok = true; return Value::fromMatrix(R);
      }
      if (sp.size() == 2) {
        Spec r = sp[0], c = sp[1];
        if (r.lo < 1 || r.hi > M.rows || c.lo < 1 || c.hi > M.cols || r.lo > r.hi || c.lo > c.hi) { *ok = false; return Value(); }
        if (r.lo == r.hi && c.lo == c.hi) { *ok = true; return Value::number(M.at(r.lo - 1, c.lo - 1)); }
        Matrix R(r.hi - r.lo + 1, c.hi - c.lo + 1);
        for (int i = r.lo; i <= r.hi; ++i) for (int j = c.lo; j <= c.hi; ++j) R.at(i - r.lo, j - c.lo) = M.at(i - 1, j - 1);
        *ok = true; return Value::fromMatrix(R);
      }
    }
    *ok = false; return Value();
  }

  Value evalCall(const NodePtr& n, bool* ok) {
    const std::string& fn = n->name;

    // 成员访问: obj.field (如 ztest(...).p)
    if (fn == "__member__") {
      bool k = true; Value base = eval(n->ch[0], &k);
      if (k && base.type == Value::Test) {
        auto it = base.fields.find(n->tag);
        if (it != base.fields.end()) { *ok = true; return Value::number(it->second); }
      }
      *ok = false; return Value();
    }

    // 后缀索引: expr[...] / L[...] (__get__) / A[...]
    if ((fn == "__index__" || fn == "__get__") && !n->ch.empty()) {
      bool k = true; Value base = eval(n->ch[0], &k);
      if (!k) { *ok = false; return Value(); }
      std::vector<NodePtr> specs(n->ch.begin() + 1, n->ch.end());
      return evalIndex(base, specs, ok);
    }
    // 导数 f'(x)
    if (fn == "__deriv__" && n->ch.size() >= 2 && n->ch[0] && n->ch[0]->kind == Kind::Var) {
      auto fit = ctx.funcs.find(n->ch[0]->name);
      if (fit == ctx.funcs.end() || !fit->second) { *ok = false; return Value(); }
      const NodePtr& def = fit->second;
      if (def->args.size() != n->ch.size() - 1) { *ok = false; return Value(); }
      double x0;
      if (!numArg(n->ch[1], &x0)) { *ok = false; return Value(); }
      const double h = 1e-5 * (1 + std::fabs(x0));
      auto evalAt = [&](double xv) -> double {
        NodePtr body = cloneNode(def->ch[0]);
        for (size_t i = 0; i < def->args.size(); ++i) {
          double av = xv;
          if (i > 0 && !numArg(n->ch[i + 1], &av)) return NAN;
          body = substitute(body, def->args[i], mkNum(av));
        }
        Evaluator sub(ctx, depth + 1);
        bool k = true; Value r = sub.eval(body, &k);
        return (k && r.type == Value::Num) ? r.num : NAN;
      };
      *ok = true;
      return Value::number((evalAt(x0 + h) - evalAt(x0 - h)) / (2 * h));
    }

    // 变量索引: L[...] / A[...]
    auto gIt = ctx.globals.find(fn);
    if (gIt != ctx.globals.end() && (gIt->second.type == Value::List || gIt->second.type == Value::Matrix)) {
      std::vector<NodePtr> specs(n->ch.begin(), n->ch.end());
      return evalIndex(gIt->second, specs, ok);
    }

    // 分布方法: dist.pdf(x) / dist.cdf(x) / dist.inversecdf(p) / dist.random()
    if (fn == "pdf" || fn == "cdf" || fn == "inversecdf" || fn == "random") {
      if (!n->ch.empty()) {
        bool k = true; Value d = eval(n->ch[0], &k);
        if (k && d.type == Value::Dist) {
          if (fn == "random") { *ok = true; return Value::number(0.5); }  // 离线确定性占位
          double x;
          if (n->ch.size() < 2 || !numArg(n->ch[1], &x)) { *ok = false; return Value(); }
          bool dok = true;
          double r = fn == "pdf" ? distPdf(d.distName, d.distParams, x, &dok)
                   : fn == "cdf" ? distCdf(d.distName, d.distParams, x, &dok)
                                 : distInv(d.distName, d.distParams, x, &dok);
          *ok = dok; return dok ? Value::number(r) : Value();
        }
        if (fn == "pdf" || fn == "cdf") {
          // 兼容 pdf(dist, x) 之外的函数式调用
        }
      }
    }

    // 分布构造器
    if (fn == "normaldist" || fn == "tdist" || fn == "chisqdist" || fn == "uniformdist" ||
        fn == "binomialdist" || fn == "poissondist" || fn == "geodist") {
      Value d; d.type = Value::Dist; d.distName = fn;
      for (const auto& c : n->ch) { double v; if (!numArg(c, &v)) { *ok = false; return Value(); } d.distParams.push_back(v); }
      *ok = true; return d;
    }
    if (fn == "discretedist" && n->ch.size() == 2) {
      bool k1 = true, k2 = true;
      Value L = eval(n->ch[0], &k1), P = eval(n->ch[1], &k2);
      if (!k1 || !k2 || L.type != Value::List || P.type != Value::List || L.list.size() != P.list.size()) { *ok = false; return Value(); }
      Value d; d.type = Value::Dist; d.distName = fn;
      d.distParams = L.list; d.distParams.insert(d.distParams.end(), P.list.begin(), P.list.end());
      *ok = true; return d;
    }

    // 统计推论
    if (fn == "ztest" || fn == "ttest" || fn == "zproptest" || fn == "chisqtest" || fn == "chisqgof") {
      return evalInference(n, ok);
    }

    // 用户函数
    auto fIt = ctx.funcs.find(fn);
    if (fIt != ctx.funcs.end() && fIt->second) {
      const NodePtr& def = fIt->second;
      if (def->args.size() == n->ch.size()) {
        NodePtr body = cloneNode(def->ch[0]);
        for (size_t i = 0; i < n->ch.size(); ++i) {
          bool k = true; Value a = eval(n->ch[i], &k);
          if (!k || a.type != Value::Num) { *ok = false; return Value(); }
          body = substitute(body, def->args[i], mkNum(a.num));
        }
        Evaluator sub(ctx, depth + 1);
        return sub.eval(body, ok);
      }
    }

    // 列表/统计函数
    if (fn == "join" && n->ch.size() == 2) {
      bool k1 = true, k2 = true;
      Value a = listArg(n->ch[0], &k1), b = listArg(n->ch[1], &k2);
      if (!k1 || !k2 || a.list.size() + b.list.size() > (size_t)kMaxListLen) { *ok = false; return Value(); }
      std::vector<double> r = a.list; r.insert(r.end(), b.list.begin(), b.list.end());
      *ok = true; return Value::fromList(r);
    }
    if (fn == "sort" || fn == "unique" || fn == "shuffle" || fn == "total" || fn == "sum" ||
        fn == "mean" || fn == "median" || fn == "stdev" || fn == "stdevp" || fn == "var" || fn == "varp" ||
        fn == "mad" || fn == "count" || fn == "length" || fn == "stats" || fn == "prod") {
      bool k = true;
      std::vector<double> v;
      if (n->ch.size() == 1) { Value a = listArg(n->ch[0], &k); if (!k) { *ok = false; return Value(); } v = a.list; }
      else {
        for (const auto& c : n->ch) { double x; if (!numArg(c, &x)) { *ok = false; return Value(); } v.push_back(x); }
      }
      if (v.empty()) { *ok = false; return Value(); }
      const int N = (int)v.size();
      const double sum = std::accumulate(v.begin(), v.end(), 0.0);
      const double mean = sum / N;
      auto variance = [&](int ddof) {
        if (N <= ddof) return 0.0;
        double s = 0; for (double x : v) s += (x - mean) * (x - mean);
        return s / (N - ddof);
      };
      auto sorted = v; std::sort(sorted.begin(), sorted.end());
      if (fn == "join") { *ok = false; return Value(); }
      if (fn == "sort") { *ok = true; return Value::fromList(sorted); }
      if (fn == "unique") {
        std::vector<double> r;
        for (double x : sorted) if (r.empty() || std::fabs(r.back() - x) > 1e-12) r.push_back(x);
        *ok = true; return Value::fromList(r);
      }
      if (fn == "shuffle") {
        std::vector<double> r = v;
        static std::mt19937 rng(20270102);
        std::shuffle(r.begin(), r.end(), rng);
        *ok = true; return Value::fromList(r);
      }
      if (fn == "total" || fn == "sum") { *ok = true; return Value::number(sum); }
      if (fn == "prod") { double p = 1; for (double x : v) p *= x; *ok = true; return Value::number(p); }
      if (fn == "count" || fn == "length") { *ok = true; return Value::number(N); }
      if (fn == "mean") { *ok = true; return Value::number(mean); }
      if (fn == "median") { *ok = true; return Value::number(N % 2 ? sorted[N / 2] : 0.5 * (sorted[N / 2 - 1] + sorted[N / 2])); }
      if (fn == "stdev") { *ok = true; return Value::number(std::sqrt(variance(1))); }
      if (fn == "stdevp") { *ok = true; return Value::number(std::sqrt(variance(0))); }
      if (fn == "var") { *ok = true; return Value::number(variance(1)); }
      if (fn == "varp") { *ok = true; return Value::number(variance(0)); }
      if (fn == "mad") { double s = 0; for (double x : v) s += std::fabs(x - mean); *ok = true; return Value::number(s / N); }
      if (fn == "stats") {
        *ok = true;
        std::vector<double> r = {(double)N, sum, mean, sorted.front(), sorted.back(),
                                 std::sqrt(variance(1)), std::sqrt(variance(0))};
        return Value::fromList(r);
      }
      *ok = false; return Value();
    }
    if (fn == "repeat" && n->ch.size() == 2) {
      bool k = true; Value a = listArg(n->ch[0], &k); double times;
      if (!k || !numArg(n->ch[1], &times)) { *ok = false; return Value(); }
      if (!std::isfinite(times) || times < 0 || times > (double)kMaxListLen) { *ok = false; return Value(); }
      if (a.list.empty()) { *ok = true; return Value::fromList({}); }
      const double total = (double)a.list.size() * times;
      if (!std::isfinite(total) || total > (double)kMaxListLen) { *ok = false; return Value(); }
      const int reps = (int)std::round(times);
      std::vector<double> r;
      r.reserve((size_t)reps * a.list.size());
      for (int t = 0; t < reps; ++t) r.insert(r.end(), a.list.begin(), a.list.end());
      *ok = true; return Value::fromList(r);
    }
    if ((fn == "quartile" || fn == "quantile") && n->ch.size() == 2) {
      bool k = true; Value a = listArg(n->ch[0], &k); double q;
      if (!k || !numArg(n->ch[1], &q)) { *ok = false; return Value(); }
      if (a.list.empty()) { *ok = false; return Value(); }
      auto s = a.list; std::sort(s.begin(), s.end());
      const double frac = (fn == "quartile") ? q / 4.0 : q;
      const double pos = frac * (s.size() - 1);
      const int lo = (int)std::floor(pos), hi = std::min((int)s.size() - 1, lo + 1);
      *ok = true; return Value::number(s[lo] + (s[hi] - s[lo]) * (pos - lo));
    }
    if ((fn == "cov" || fn == "corr") && n->ch.size() == 2) {
      bool k1 = true, k2 = true;
      Value a = listArg(n->ch[0], &k1), b = listArg(n->ch[1], &k2);
      if (!k1 || !k2 || a.list.size() != b.list.size() || a.list.empty()) { *ok = false; return Value(); }
      const int N = (int)a.list.size();
      double ma = std::accumulate(a.list.begin(), a.list.end(), 0.0) / N;
      double mb = std::accumulate(b.list.begin(), b.list.end(), 0.0) / N;
      double sab = 0, saa = 0, sbb = 0;
      for (int i = 0; i < N; ++i) {
        sab += (a.list[i] - ma) * (b.list[i] - mb);
        saa += (a.list[i] - ma) * (a.list[i] - ma);
        sbb += (b.list[i] - mb) * (b.list[i] - mb);
      }
      if (fn == "cov") { *ok = true; return Value::number(sab / (N - 1)); }
      *ok = true; return Value::number((saa > 0 && sbb > 0) ? sab / std::sqrt(saa * sbb) : NAN);
    }

    // 矩阵函数
    if (fn == "det" || fn == "trace" || fn == "rref" || fn == "rank" || fn == "transpose" ||
        fn == "rows" || fn == "columns" || fn == "inverse") {
      bool k = true; Value a = eval(n->ch[0], &k);
      if (!k || a.type != Value::Matrix) { *ok = false; return Value(); }
      const Matrix& M = a.mat;
      if (fn == "det") { bool mok = true; double d = matDet(M, &mok); *ok = mok; return mok ? Value::number(d) : Value(); }
      if (fn == "trace") { *ok = true; return Value::number(matTrace(M)); }
      if (fn == "rref") { *ok = true; return Value::fromMatrix(matRref(M)); }
      if (fn == "rank") { *ok = true; return Value::number(matRank(M)); }
      if (fn == "transpose") { *ok = true; return Value::fromMatrix(matTranspose(M)); }
      if (fn == "rows") { *ok = true; return Value::number(M.rows); }
      if (fn == "columns") { *ok = true; return Value::number(M.cols); }
      if (fn == "inverse") { bool mok = true; Matrix R = matInverse(M, &mok); *ok = mok; return mok ? Value::fromMatrix(R) : Value(); }
    }
    // 矩阵创建: matrix(r,c)
    if (fn == "matrix") {
      double r = 2, c = 2;
      if (n->ch.size() >= 1 && !numArg(n->ch[0], &r)) { *ok = false; return Value(); }
      if (n->ch.size() >= 2 && !numArg(n->ch[1], &c)) { *ok = false; return Value(); }
      r = std::max(1.0, std::min(20.0, std::round(r)));
      c = std::max(1.0, std::min(20.0, std::round(c)));
      *ok = true; return Value::fromMatrix(Matrix((int)r, (int)c, 0.0));
    }

    // 逐元素数学函数 (支持列表广播)
    auto unary = [&](const std::function<double(double)>& f) -> Value {
      if (n->ch.size() != 1) { *ok = false; return Value(); }
      bool k = true; Value a = eval(n->ch[0], &k);
      if (!k) { *ok = false; return Value(); }
      return mapUnary(a, f, ok);
    };
    auto binary = [&](const std::function<double(double, double)>& f) -> Value {
      if (n->ch.size() != 2) { *ok = false; return Value(); }
      bool k1 = true; Value a = eval(n->ch[0], &k1); if (!k1) { *ok = false; return Value(); }
      bool k2 = true; Value b = eval(n->ch[1], &k2); if (!k2) { *ok = false; return Value(); }
      return mapBinary(a, b, f, ok);
    };

    if (fn == "sin") return unary([](double x) { return std::sin(x); });
    if (fn == "cos") return unary([](double x) { return std::cos(x); });
    if (fn == "tan") return unary([](double x) { return std::tan(x); });
    if (fn == "sec") return unary([](double x) { return 1.0 / std::cos(x); });
    if (fn == "csc") return unary([](double x) { return 1.0 / std::sin(x); });
    if (fn == "cot") return unary([](double x) { return 1.0 / std::tan(x); });
    if (fn == "asin" || fn == "arcsin") return unary([](double x) { return std::asin(x); });
    if (fn == "acos" || fn == "arccos") return unary([](double x) { return std::acos(x); });
    if (fn == "atan" || fn == "arctan") return unary([](double x) { return std::atan(x); });
    if (fn == "asec" || fn == "arcsec") return unary([](double x) { return std::acos(1.0 / x); });
    if (fn == "acsc" || fn == "arccsc") return unary([](double x) { return std::asin(1.0 / x); });
    if (fn == "acot" || fn == "arccot") return unary([](double x) { return std::atan(1.0 / x); });
    if (fn == "sinh") return unary([](double x) { return std::sinh(x); });
    if (fn == "cosh") return unary([](double x) { return std::cosh(x); });
    if (fn == "tanh") return unary([](double x) { return std::tanh(x); });
    if (fn == "csch") return unary([](double x) { return 1.0 / std::sinh(x); });
    if (fn == "sech") return unary([](double x) { return 1.0 / std::cosh(x); });
    if (fn == "coth") return unary([](double x) { return 1.0 / std::tanh(x); });
    if (fn == "asinh" || fn == "arsinh" || fn == "arcsinh") return unary([](double x) { return std::asinh(x); });
    if (fn == "acosh" || fn == "arcosh" || fn == "arccosh") return unary([](double x) { return std::acosh(x); });
    if (fn == "atanh" || fn == "artanh" || fn == "arctanh") return unary([](double x) { return std::atanh(x); });
    if (fn == "acsch" || fn == "arccsch") return unary([](double x) { return std::asinh(1.0 / x); });
    if (fn == "asech" || fn == "arcsech") return unary([](double x) { return std::acosh(1.0 / x); });
    if (fn == "acoth" || fn == "arccoth") return unary([](double x) { return std::atanh(1.0 / x); });
    if (fn == "ln") return unary([](double x) { return std::log(x); });
    if (fn == "log" || fn == "log10") return unary([](double x) { return std::log10(x); });
    if (fn == "logbase" || fn == "log_b") return binary([](double b, double x) { return std::log(x) / std::log(b); });
    if (fn == "exp") return unary([](double x) { return std::exp(x); });
    if (fn == "abs") return unary([](double x) { return std::fabs(x); });
    if (fn == "sqrt") return unary([](double x) { return std::sqrt(x); });
    if (fn == "cbrt") return unary([](double x) { return std::cbrt(x); });
    if (fn == "floor") return unary([](double x) { return std::floor(x); });
    if (fn == "ceil") return unary([](double x) { return std::ceil(x); });
    if (fn == "round") return unary([](double x) { return std::round(x); });
    if (fn == "sign") return unary([](double x) { return x > 0 ? 1.0 : (x < 0 ? -1.0 : 0.0); });
    if (fn == "fact") return unary([](double x) { return std::tgamma(x + 1); });
    if (fn == "gamma") return unary([](double x) { return std::tgamma(x); });
    if (fn == "pow") return binary([](double a, double b) { return std::pow(a, b); });
    if (fn == "root") return binary([](double a, double b) { return std::pow(a, 1.0 / b); });
    if (fn == "mod") return binary([](double a, double b) { return b == 0 ? NAN : a - b * std::floor(a / b); });
    if (fn == "gcd") return binary([](double a, double b) {
      if (!std::isfinite(a) || !std::isfinite(b) || std::fabs(a) > 1e15 || std::fabs(b) > 1e15) return (double)NAN;
      long long x = std::llabs((long long)std::llround(a)), y = std::llabs((long long)std::llround(b));
      while (y) { long long t = x % y; x = y; y = t; }
      return (double)x;
    });
    if (fn == "lcm") return binary([](double a, double b) {
      if (!std::isfinite(a) || !std::isfinite(b) || std::fabs(a) > 1e15 || std::fabs(b) > 1e15) return (double)NAN;
      long long x = std::llabs((long long)std::llround(a)), y = std::llabs((long long)std::llround(b));
      if (!x || !y) return 0.0;
      long long g = x, h = y; while (h) { long long t = g % h; g = h; h = t; }
      return (double)(x / g) * (double)y;
    });
    if (fn == "min" || fn == "max") {
      const bool isMin = (fn == "min");
      if (n->ch.size() == 1) {
        bool k = true; Value a = eval(n->ch[0], &k);
        if (!k) { *ok = false; return Value(); }
        if (a.type == Value::List) {
          if (a.list.empty()) { *ok = false; return Value(); }
          *ok = true; return Value::number(isMin ? *std::min_element(a.list.begin(), a.list.end())
                                                 : *std::max_element(a.list.begin(), a.list.end()));
        }
        *ok = true; return a;
      }
      double best = 0;
      for (size_t i = 0; i < n->ch.size(); ++i) {
        double v; if (!numArg(n->ch[i], &v)) { *ok = false; return Value(); }
        if (i == 0) best = v; else best = isMin ? std::min(best, v) : std::max(best, v);
      }
      *ok = true; return Value::number(best);
    }
    // 兼容旧分布函数
    if (fn == "normalpdf" && n->ch.size() == 3) {
      double x, mu, s;
      if (!numArg(n->ch[0], &x) || !numArg(n->ch[1], &mu) || !numArg(n->ch[2], &s)) { *ok = false; return Value(); }
      *ok = true; return Value::number(distPdf("normaldist", {mu, s}, x));
    }
    if (fn == "normalcdf" && n->ch.size() == 3) {
      double x, mu, s;
      if (!numArg(n->ch[0], &x) || !numArg(n->ch[1], &mu) || !numArg(n->ch[2], &s)) { *ok = false; return Value(); }
      *ok = true; return Value::number(distCdf("normaldist", {mu, s}, x));
    }
    if (fn == "binomialpmf" && n->ch.size() == 3) {
      double a, b, c;
      if (!numArg(n->ch[0], &a) || !numArg(n->ch[1], &b) || !numArg(n->ch[2], &c)) { *ok = false; return Value(); }
      *ok = true; return Value::number(distPdf("binomialdist", {a, b}, c));
    }
    if (fn == "uniformpdf" && n->ch.size() == 3) {
      double x, a, b;
      if (!numArg(n->ch[0], &x) || !numArg(n->ch[1], &a) || !numArg(n->ch[2], &b)) { *ok = false; return Value(); }
      *ok = true; return Value::number(distPdf("uniformdist", {a, b}, x));
    }
    if (fn == "uniformcdf" && n->ch.size() == 3) {
      double x, a, b;
      if (!numArg(n->ch[0], &x) || !numArg(n->ch[1], &a) || !numArg(n->ch[2], &b)) { *ok = false; return Value(); }
      *ok = true; return Value::number(distCdf("uniformdist", {a, b}, x));
    }
    if (fn == "random") {
      static std::mt19937_64 rng(1234567);
      std::uniform_real_distribution<double> U(0.0, 1.0);
      *ok = true; return Value::number(U(rng));
    }
    *ok = false; return Value();
  }

  Value evalInference(const NodePtr& n, bool* ok) {
    const std::string& fn = n->name;
    Value t; t.type = Value::Test;
    auto listOf = [&](const NodePtr& c, std::vector<double>* out) -> bool {
      bool k = true; Value v = listArg(c, &k);
      if (!k) return false;
      *out = v.list; return true;
    };
    if (fn == "ztest" || fn == "ttest") {
      if (n->ch.size() < 2) { *ok = false; return Value(); }
      std::vector<double> L; double mu0 = 0;
      if (!listOf(n->ch[0], &L) || !numArg(n->ch[1], &mu0) || L.empty()) { *ok = false; return Value(); }
      const int N = (int)L.size();
      const double mean = std::accumulate(L.begin(), L.end(), 0.0) / N;
      double sd = 0;
      for (double x : L) sd += (x - mean) * (x - mean);
      sd = std::sqrt(sd / std::max(1, N - 1));
      double sigma = sd;
      if (fn == "ztest" && n->ch.size() >= 3) { if (!numArg(n->ch[2], &sigma)) { *ok = false; return Value(); } }
      const double stderr_ = sigma / std::sqrt((double)N);
      const double score = stderr_ > 0 ? (mean - mu0) / stderr_ : NAN;
      double p, pleft, pright;
      if (fn == "ztest") {
        pleft = normCdf(score); pright = 1 - pleft;
      } else {
        const double df = N - 1;
        t.fields["dof"] = df;
        pleft = distCdf("tdist", {df}, score); pright = 1 - pleft;
      }
      p = 2 * std::min(pleft, pright);
      t.fields["null"] = mu0;
      t.fields["score"] = score;
      t.fields["p"] = p;
      t.fields["pleft"] = pleft;
      t.fields["pright"] = pright;
      t.fields["stderr"] = stderr_;
      if (fn == "ztest") t.fields["dof"] = (double)N - 1;
      *ok = true; return t;
    }
    if (fn == "zproptest") {
      if (n->ch.size() < 3) { *ok = false; return Value(); }
      double k = 0, N = 0, p0 = 0;
      if (!numArg(n->ch[0], &k) || !numArg(n->ch[1], &N) || !numArg(n->ch[2], &p0) || N <= 0) { *ok = false; return Value(); }
      const double ph = k / N;
      const double se0 = std::sqrt(p0 * (1 - p0) / N);
      const double score = se0 > 0 ? (ph - p0) / se0 : NAN;
      const double pleft = normCdf(score), pright = 1 - pleft;
      t.fields["null"] = p0; t.fields["score"] = score;
      t.fields["p"] = 2 * std::min(pleft, pright);
      t.fields["pleft"] = pleft; t.fields["pright"] = pright;
      t.fields["stderr"] = std::sqrt(ph * (1 - ph) / N);
      t.fields["dof"] = N - 1;
      *ok = true; return t;
    }
    if (fn == "chisqtest" || fn == "chisqgof") {
      if (n->ch.size() < 2) { *ok = false; return Value(); }
      bool k1 = true, k2 = true;
      Value O = eval(n->ch[0], &k1), E = eval(n->ch[1], &k2);
      if (!k1 || !k2) { *ok = false; return Value(); }
      auto flat = [](const Value& v) {
        if (v.type == Value::List) return v.list;
        if (v.type == Value::Matrix) return v.mat.a;
        return std::vector<double>{v.num};
      };
      std::vector<double> o = flat(O), e = flat(E);
      if (o.size() != e.size() || o.empty()) { *ok = false; return Value(); }
      double score = 0;
      for (size_t i = 0; i < o.size(); ++i) { if (e[i] <= 0) { *ok = false; return Value(); } score += (o[i] - e[i]) * (o[i] - e[i]) / e[i]; }
      double df = (double)o.size() - 1;
      if (fn == "chisqtest" && O.type == Value::Matrix && E.type == Value::Matrix && O.mat.rows > 1 && O.mat.cols > 1)
        df = (double)(O.mat.rows - 1) * (O.mat.cols - 1);
      const double pright = 1 - distCdf("chisqdist", {df}, score);
      t.fields["score"] = score; t.fields["dof"] = df;
      t.fields["p"] = pright; t.fields["pleft"] = 1 - pright; t.fields["pright"] = pright;
      t.fields["null"] = 0; t.fields["stderr"] = 0;
      *ok = true; return t;
    }
    *ok = false; return Value();
  }
};

} // namespace

Value evalValue(const NodePtr& n, const EvalCtx& ctx, bool* ok) {
  bool dummy = false;
  if (!ok) ok = &dummy;
  Evaluator ev(ctx, 0);
  return ev.eval(n, ok);
}

bool evalNumber(const NodePtr& n, const EvalCtx& ctx, double* out) {
  bool ok = false;
  Value v = evalValue(n, ctx, &ok);
  if (!ok || v.type != Value::Num) return false;
  if (out) *out = v.num;
  return true;
}

static NodePtr foldImpl(const NodePtr& n, const EvalCtx& ctx, bool* changed, int depth) {
  if (!n || depth > 40) return n;
  if (n->kind == Kind::Num) return n;
  if (n->kind == Kind::Action || n->kind == Kind::With || n->kind == Kind::Slider) return n;
  // 结构化节点: 不对自身求值, 只递归折叠子节点
  const bool structural = (n->kind == Kind::Def || n->kind == Kind::Integral || n->kind == Kind::Sum ||
                           n->kind == Kind::Prod || n->kind == Kind::Diff || n->kind == Kind::Restrict ||
                           n->kind == Kind::Eq || n->kind == Kind::Lt || n->kind == Kind::Le ||
                           n->kind == Kind::Gt || n->kind == Kind::Ge || n->kind == Kind::And ||
                           n->kind == Kind::Or || n->kind == Kind::Point || n->kind == Kind::Matrix ||
                           n->kind == Kind::List);
  if (!structural) {
    bool ok = false;
    Value v = evalValue(n, ctx, &ok);
    if (ok && v.type == Value::Num) {
      if (changed) *changed = true;
      return mkNum(v.num);
    }
    if (ok && v.type != Value::Num) return n;   // 列表/矩阵等保持原样
  }
  auto c = cloneNode(n);
  bool local = false;
  for (auto& x : c->ch) {
    bool ch = false;
    x = foldImpl(x, ctx, &ch, depth + 1);
    if (ch) local = true;
  }
  if (c->lo) { bool ch = false; c->lo = foldImpl(c->lo, ctx, &ch, depth + 1); if (ch) local = true; }
  if (c->hi) { bool ch = false; c->hi = foldImpl(c->hi, ctx, &ch, depth + 1); if (ch) local = true; }
  if (local) { if (changed) *changed = true; return c; }
  return n;
}

NodePtr foldConstants(const NodePtr& n, const EvalCtx& ctx, bool* changed) {
  bool ch = false;
  NodePtr r = foldImpl(n, ctx, &ch, 0);
  if (changed) *changed = ch;
  return r;
}

std::string formatValue(const Value& v) {
  char buf[64];
  auto fmt = [&](double x) {
    if (std::isnan(x)) return std::string("NaN");
    if (std::isinf(x)) return std::string(x > 0 ? "∞" : "-∞");
    std::snprintf(buf, sizeof(buf), "%.10g", x);
    return std::string(buf);
  };
  switch (v.type) {
    case Value::Num: return fmt(v.num);
    case Value::List: {
      std::string s = "列表 (" + std::to_string(v.list.size()) + " 项): [";
      const size_t n = std::min<size_t>(v.list.size(), 20);
      for (size_t i = 0; i < n; ++i) { if (i) s += ", "; s += fmt(v.list[i]); }
      if (v.list.size() > n) s += ", …";
      return s + "]";
    }
    case Value::Matrix: {
      std::string s = "矩阵 " + std::to_string(v.mat.rows) + "×" + std::to_string(v.mat.cols) + ": [";
      for (int i = 0; i < v.mat.rows; ++i) {
        if (i) s += "; ";
        s += "[";
        for (int j = 0; j < v.mat.cols; ++j) { if (j) s += ", "; s += fmt(v.mat.at(i, j)); }
        s += "]";
      }
      return s + "]";
    }
    case Value::Dist: return "分布 " + distLabel(v.distName, v.distParams);
    case Value::Test: {
      std::string s = "推论结果: ";
      bool first = true;
      for (const auto& kv : v.fields) {
        if (!first) s += ", ";
        first = false;
        s += kv.first + " = " + fmt(kv.second);
      }
      return s;
    }
    case Value::Text: return v.text;
  }
  return "";
}

} // namespace mt
