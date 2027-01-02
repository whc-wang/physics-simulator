// Desmos离线复刻版 · 稠密矩阵运算实现
#include "matrix.h"
#include "ast_util.h"
#include <cmath>
#include <algorithm>

namespace mt {

Matrix matIdentity(int n) {
  Matrix I(n, n, 0.0);
  for (int i = 0; i < n; ++i) I.at(i, i) = 1.0;
  return I;
}

Matrix matAdd(const Matrix& A, const Matrix& B, bool* ok) {
  if (A.rows != B.rows || A.cols != B.cols) { if (ok) *ok = false; return Matrix(); }
  Matrix C(A.rows, A.cols);
  for (size_t i = 0; i < A.a.size(); ++i) C.a[i] = A.a[i] + B.a[i];
  if (ok) *ok = true;
  return C;
}

Matrix matSub(const Matrix& A, const Matrix& B, bool* ok) {
  if (A.rows != B.rows || A.cols != B.cols) { if (ok) *ok = false; return Matrix(); }
  Matrix C(A.rows, A.cols);
  for (size_t i = 0; i < A.a.size(); ++i) C.a[i] = A.a[i] - B.a[i];
  if (ok) *ok = true;
  return C;
}

Matrix matMul(const Matrix& A, const Matrix& B, bool* ok) {
  if (A.cols != B.rows) { if (ok) *ok = false; return Matrix(); }
  Matrix C(A.rows, B.cols, 0.0);
  for (int i = 0; i < A.rows; ++i)
    for (int k = 0; k < A.cols; ++k) {
      const double aik = A.at(i, k);
      if (aik == 0.0) continue;
      for (int j = 0; j < B.cols; ++j) C.at(i, j) += aik * B.at(k, j);
    }
  if (ok) *ok = true;
  return C;
}

Matrix matScale(const Matrix& A, double s) {
  Matrix C = A;
  for (double& v : C.a) v *= s;
  return C;
}

Matrix matTranspose(const Matrix& A) {
  Matrix C(A.cols, A.rows);
  for (int i = 0; i < A.rows; ++i)
    for (int j = 0; j < A.cols; ++j) C.at(j, i) = A.at(i, j);
  return C;
}

Matrix matRref(const Matrix& A, int* rankOut) {
  Matrix M = A;
  const int r = M.rows, c = M.cols;
  int row = 0, rank = 0;
  for (int col = 0; col < c && row < r; ++col) {
    int piv = row;
    for (int i = row + 1; i < r; ++i)
      if (std::fabs(M.at(i, col)) > std::fabs(M.at(piv, col))) piv = i;
    if (std::fabs(M.at(piv, col)) < 1e-12) continue;
    for (int j = 0; j < c; ++j) std::swap(M.at(row, j), M.at(piv, j));
    const double pv = M.at(row, col);
    for (int j = 0; j < c; ++j) M.at(row, j) /= pv;
    for (int i = 0; i < r; ++i) {
      if (i == row) continue;
      const double f = M.at(i, col);
      if (f == 0.0) continue;
      for (int j = 0; j < c; ++j) M.at(i, j) -= f * M.at(row, j);
    }
    ++row; ++rank;
  }
  if (rankOut) *rankOut = rank;
  return M;
}

int matRank(const Matrix& A) { int r = 0; matRref(A, &r); return r; }

double matTrace(const Matrix& A) {
  double t = 0; int n = std::min(A.rows, A.cols);
  for (int i = 0; i < n; ++i) t += A.at(i, i);
  return t;
}

double matDet(const Matrix& A, bool* ok) {
  if (A.rows != A.cols) { if (ok) *ok = false; return NAN; }
  Matrix M = A;
  const int n = M.rows;
  double det = 1.0;
  for (int col = 0; col < n; ++col) {
    int piv = col;
    for (int i = col + 1; i < n; ++i)
      if (std::fabs(M.at(i, col)) > std::fabs(M.at(piv, col))) piv = i;
    if (std::fabs(M.at(piv, col)) < 1e-14) { if (ok) *ok = true; return 0.0; }
    if (piv != col) { for (int j = 0; j < n; ++j) std::swap(M.at(col, j), M.at(piv, j)); det = -det; }
    const double pv = M.at(col, col);
    det *= pv;
    for (int i = col + 1; i < n; ++i) {
      const double f = M.at(i, col) / pv;
      for (int j = col; j < n; ++j) M.at(i, j) -= f * M.at(col, j);
    }
  }
  if (ok) *ok = true;
  return det;
}

Matrix matInverse(const Matrix& A, bool* ok) {
  if (A.rows != A.cols) { if (ok) *ok = false; return Matrix(); }
  const int n = A.rows;
  Matrix M(n, 2 * n, 0.0);
  for (int i = 0; i < n; ++i) {
    for (int j = 0; j < n; ++j) M.at(i, j) = A.at(i, j);
    M.at(i, n + i) = 1.0;
  }
  for (int col = 0; col < n; ++col) {
    int piv = col;
    for (int i = col + 1; i < n; ++i)
      if (std::fabs(M.at(i, col)) > std::fabs(M.at(piv, col))) piv = i;
    if (std::fabs(M.at(piv, col)) < 1e-12) { if (ok) *ok = false; return Matrix(); }
    for (int j = 0; j < 2 * n; ++j) std::swap(M.at(col, j), M.at(piv, j));
    const double pv = M.at(col, col);
    for (int j = 0; j < 2 * n; ++j) M.at(col, j) /= pv;
    for (int i = 0; i < n; ++i) {
      if (i == col) continue;
      const double f = M.at(i, col);
      if (f == 0.0) continue;
      for (int j = 0; j < 2 * n; ++j) M.at(i, j) -= f * M.at(col, j);
    }
  }
  Matrix inv(n, n);
  for (int i = 0; i < n; ++i)
    for (int j = 0; j < n; ++j) inv.at(i, j) = M.at(i, n + j);
  if (ok) *ok = true;
  return inv;
}

Matrix matPow(const Matrix& A, int e, bool* ok) {
  if (e == -1) return matInverse(A, ok);
  if (A.rows != A.cols || e < 0 || e > 64 || A.rows > kMaxMatrixRows) { if (ok) *ok = false; return Matrix(); }
  Matrix R = matIdentity(A.rows), B = A;
  while (e > 0) {
    if (e & 1) R = matMul(R, B);
    e >>= 1;
    if (e) B = matMul(B, B);
  }
  if (ok) *ok = true;
  return R;
}

Matrix matSolve(const Matrix& A, const Matrix& B, bool* ok) {
  bool invOk = false;
  Matrix inv = matInverse(A, &invOk);
  if (!invOk) { if (ok) *ok = false; return Matrix(); }
  return matMul(inv, B, ok);
}

// ---------------- 矩阵表达式求值 ----------------
namespace {

double evalScalarNode(const NodePtr& n, const std::map<std::string, double>& vars, bool* ok);

double evalScalarNode(const NodePtr& n, const std::map<std::string, double>& vars, bool* ok) {
  if (!n) { *ok = false; return NAN; }
  switch (n->kind) {
    case Kind::Num: return n->num;
    case Kind::Var: {
      auto it = vars.find(n->name);
      if (it != vars.end()) return it->second;
      if (n->name == "pi") return 3.14159265358979323846;
      if (n->name == "e") return 2.71828182845904523536;
      *ok = false; return NAN;
    }
    case Kind::Neg: return -evalScalarNode(n->ch[0], vars, ok);
    case Kind::Add: return evalScalarNode(n->ch[0], vars, ok) + evalScalarNode(n->ch[1], vars, ok);
    case Kind::Sub: return evalScalarNode(n->ch[0], vars, ok) - evalScalarNode(n->ch[1], vars, ok);
    case Kind::Mul: return evalScalarNode(n->ch[0], vars, ok) * evalScalarNode(n->ch[1], vars, ok);
    case Kind::Div: { double d = evalScalarNode(n->ch[1], vars, ok); return d == 0 ? NAN : evalScalarNode(n->ch[0], vars, ok) / d; }
    case Kind::Pow: return std::pow(evalScalarNode(n->ch[0], vars, ok), evalScalarNode(n->ch[1], vars, ok));
    default: *ok = false; return NAN;
  }
}

MatEvalResult evalNode(const NodePtr& n, const std::map<std::string, Matrix>& env,
                       const std::map<std::string, double>& vars, int depth) {
  MatEvalResult r;
  if (!n || depth > 16) { r.error = "矩阵表达式过深"; return r; }
  auto fromScalar = [&](double v) { MatEvalResult x; x.isMatrix = false; x.scalar = v; x.ok = true; return x; };
  auto fromMatrix = [&](const Matrix& m) { MatEvalResult x; x.isMatrix = true; x.m = m; x.ok = true; return x; };
  switch (n->kind) {
    case Kind::Matrix: {
      if (n->rows <= 0 || n->cols <= 0 || n->rows > kMaxMatrixRows || n->cols > kMaxMatrixCols ||
          (long long)n->rows * n->cols > kMaxMatrixElems || (int)n->ch.size() < n->rows * n->cols) {
        r.error = "矩阵规模过大"; return r;
      }
      Matrix M(n->rows, n->cols);
      for (int i = 0; i < n->rows * n->cols; ++i) {
        bool ok = true;
        double v = evalScalarNode(n->ch[(size_t)i], vars, &ok);
        if (!ok) { r.error = "矩阵元素需为数值"; return r; }
        M.a[(size_t)i] = v;
      }
      return fromMatrix(M);
    }
    case Kind::Var: {
      auto it = env.find(n->name);
      if (it != env.end()) return fromMatrix(it->second);
      bool ok = true;
      double v = evalScalarNode(n, vars, &ok);
      if (!ok) { r.error = "未知矩阵/变量: " + n->name; return r; }
      return fromScalar(v);
    }
    case Kind::Neg: {
      auto a = evalNode(n->ch[0], env, vars, depth + 1);
      if (!a.ok) return a;
      return a.isMatrix ? fromMatrix(matScale(a.m, -1.0)) : fromScalar(-a.scalar);
    }
    case Kind::Add: case Kind::Sub: case Kind::Mul: {
      auto a = evalNode(n->ch[0], env, vars, depth + 1);
      if (!a.ok) return a;
      auto b = evalNode(n->ch[1], env, vars, depth + 1);
      if (!b.ok) return b;
      bool ok = true;
      if (n->kind == Kind::Add) {
        if (a.isMatrix && b.isMatrix) return fromMatrix(matAdd(a.m, b.m, &ok));
        if (!a.isMatrix && !b.isMatrix) return fromScalar(a.scalar + b.scalar);
        r.error = "矩阵加法维度/类型不匹配"; return r;
      }
      if (n->kind == Kind::Sub) {
        if (a.isMatrix && b.isMatrix) return fromMatrix(matSub(a.m, b.m, &ok));
        if (!a.isMatrix && !b.isMatrix) return fromScalar(a.scalar - b.scalar);
        r.error = "矩阵减法维度/类型不匹配"; return r;
      }
      // Mul
      if (a.isMatrix && b.isMatrix) {
        Matrix C = matMul(a.m, b.m, &ok);
        if (!ok) { r.error = "矩阵乘法维度不匹配"; return r; }
        return fromMatrix(C);
      }
      if (a.isMatrix) return fromMatrix(matScale(a.m, b.scalar));
      if (b.isMatrix) return fromMatrix(matScale(b.m, a.scalar));
      return fromScalar(a.scalar * b.scalar);
    }
    case Kind::Div: {
      auto a = evalNode(n->ch[0], env, vars, depth + 1);
      auto b = evalNode(n->ch[1], env, vars, depth + 1);
      if (!a.ok || !b.ok) { r.error = "除法表达式无效"; return r; }
      if (b.isMatrix) { r.error = "不能除以矩阵"; return r; }
      if (b.scalar == 0) { r.error = "除以零"; return r; }
      return a.isMatrix ? fromMatrix(matScale(a.m, 1.0 / b.scalar)) : fromScalar(a.scalar / b.scalar);
    }
    case Kind::Pow: {
      auto a = evalNode(n->ch[0], env, vars, depth + 1);
      auto b = evalNode(n->ch[1], env, vars, depth + 1);
      if (!a.ok || !b.ok) { r.error = "幂表达式无效"; return r; }
      if (a.isMatrix) {
        if (b.isMatrix) { r.error = "矩阵指数不能为矩阵"; return r; }
        if (b.scalar == -1.0) { bool ok = true; Matrix inv = matInverse(a.m, &ok); if (!ok) { r.error = "矩阵不可逆"; return r; } return fromMatrix(inv); }
        if (std::isfinite(b.scalar) && b.scalar == std::floor(b.scalar) && std::fabs(b.scalar) <= 64.0) {
          bool ok = true; Matrix m = matPow(a.m, (int)b.scalar, &ok);
          if (!ok) { r.error = "矩阵幂无效"; return r; }
          return fromMatrix(m);
        }
        r.error = "矩阵仅支持整数幂与 -1"; return r;
      }
      return fromScalar(std::pow(a.scalar, b.scalar));
    }
    case Kind::Call: {
      const std::string& fn = n->name;
      auto arg = [&](size_t i) { return evalNode(n->ch[i], env, vars, depth + 1); };
      if ((fn == "det" || fn == "trace" || fn == "rank" || fn == "rows" || fn == "columns") && n->ch.size() == 1) {
        auto a = arg(0);
        if (!a.ok || !a.isMatrix) { r.error = fn + " 需要矩阵参数"; return r; }
        bool ok = true;
        if (fn == "det") { double d = matDet(a.m, &ok); if (!ok) { r.error = "det 仅支持方阵"; return r; } return fromScalar(d); }
        if (fn == "trace") return fromScalar(matTrace(a.m));
        if (fn == "rank") return fromScalar((double)matRank(a.m));
        if (fn == "rows") return fromScalar((double)a.m.rows);
        return fromScalar((double)a.m.cols);
      }
      if (fn == "transpose" && n->ch.size() == 1) {
        auto a = arg(0);
        if (!a.ok || !a.isMatrix) { r.error = "transpose 需要矩阵参数"; return r; }
        return fromMatrix(matTranspose(a.m));
      }
      if (fn == "rref" && n->ch.size() == 1) {
        auto a = arg(0);
        if (!a.ok || !a.isMatrix) { r.error = "rref 需要矩阵参数"; return r; }
        return fromMatrix(matRref(a.m));
      }
      if (fn == "inverse" && n->ch.size() == 1) {
        auto a = arg(0);
        if (!a.ok || !a.isMatrix) { r.error = "inverse 需要矩阵参数"; return r; }
        bool ok = true; Matrix inv = matInverse(a.m, &ok);
        if (!ok) { r.error = "矩阵不可逆"; return r; }
        return fromMatrix(inv);
      }
      // 其余按标量表达式处理
      bool ok = true;
      double v = evalScalarNode(n, vars, &ok);
      if (!ok) { r.error = "不支持的矩阵函数: " + fn; return r; }
      return fromScalar(v);
    }
    default: {
      bool ok = true;
      double v = evalScalarNode(n, vars, &ok);
      if (!ok) { r.error = "不支持的矩阵表达式"; return r; }
      return fromScalar(v);
    }
  }
}

} // namespace

MatEvalResult evalMatrixExpr(const NodePtr& n, const std::map<std::string, Matrix>& env,
                             const std::map<std::string, double>& vars) {
  return evalNode(n, env, vars, 0);
}

} // namespace mt
