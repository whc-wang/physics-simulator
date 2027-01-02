#pragma once
// Desmos离线复刻版 · 稠密矩阵运算 (Desmos 矩阵功能后端)
#include "latex.h"
#include <map>
#include <string>
#include <vector>

namespace mt {

// 矩阵规模上限: 防止超大字面量/构造导致内存耗尽或 O(n^3) 阻塞
inline constexpr int kMaxMatrixRows = 128;
inline constexpr int kMaxMatrixCols = 128;
inline constexpr int kMaxMatrixElems = 16384;

struct Matrix {
  int rows = 0, cols = 0;
  std::vector<double> a;   // 行主序
  Matrix() = default;
  Matrix(int r, int c, double fill = 0.0) : rows(r), cols(c), a((size_t)r * c, fill) {}
  double& at(int r, int c) { return a[(size_t)r * cols + c]; }
  double at(int r, int c) const { return a[(size_t)r * cols + c]; }
  bool valid() const { return rows > 0 && cols > 0 && (int)a.size() == rows * cols; }
};

Matrix matIdentity(int n);
Matrix matAdd(const Matrix& A, const Matrix& B, bool* ok = nullptr);
Matrix matSub(const Matrix& A, const Matrix& B, bool* ok = nullptr);
Matrix matMul(const Matrix& A, const Matrix& B, bool* ok = nullptr);
Matrix matScale(const Matrix& A, double s);
Matrix matTranspose(const Matrix& A);
Matrix matPow(const Matrix& A, int e, bool* ok = nullptr);
double matDet(const Matrix& A, bool* ok = nullptr);
Matrix matInverse(const Matrix& A, bool* ok = nullptr);
Matrix matRref(const Matrix& A, int* rank = nullptr);
int matRank(const Matrix& A);
double matTrace(const Matrix& A);
Matrix matSolve(const Matrix& A, const Matrix& B, bool* ok = nullptr);

// 矩阵表达式求值 (支持字面量、变量、四则、整数幂/逆、det/trace/transpose/rref/rank)
struct MatEvalResult {
  bool isMatrix = false;
  Matrix m;
  double scalar = 0.0;
  bool ok = false;
  std::string error;
};
MatEvalResult evalMatrixExpr(const NodePtr& n, const std::map<std::string, Matrix>& env,
                             const std::map<std::string, double>& vars);

} // namespace mt
