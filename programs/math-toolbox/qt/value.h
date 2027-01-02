#pragma once
// Desmos离线复刻版 · AST 级值求值器
// 支持: 数值 / 列表 / 矩阵 / 概率分布对象 / 统计推论检验对象;
// 用于常量折叠、列表与矩阵运算、统计与分布计算、推论结果展示。
#include "latex.h"
#include "matrix.h"
#include <map>
#include <string>
#include <vector>

namespace mt {

struct Value {
  enum Type { Num, List, Matrix, Dist, Test, Text } type = Num;
  double num = 0.0;
  std::vector<double> list;
  mt::Matrix mat;
  std::string distName;
  std::vector<double> distParams;
  std::map<std::string, double> fields;   // Test 字段
  std::string text;

  static Value number(double v) { Value x; x.type = Num; x.num = v; return x; }
  static Value fromList(std::vector<double> v) { Value x; x.type = List; x.list = std::move(v); return x; }
  static Value fromMatrix(const mt::Matrix& m) { Value x; x.type = Matrix; x.mat = m; return x; }
};

struct EvalCtx {
  std::map<std::string, double> vars;        // 标量变量 (折叠时不放滑杆)
  std::map<std::string, Value> globals;      // 列表/矩阵/分布等已定义对象
  std::map<std::string, NodePtr> funcs;      // 用户函数 f(x)=...
};

// 求值: 失败 (含自由变量/类型错误) 返回 ok=false
Value evalValue(const NodePtr& n, const EvalCtx& ctx, bool* ok);

// 纯数值求值
bool evalNumber(const NodePtr& n, const EvalCtx& ctx, double* out);

// 常量折叠: 将无自由变量的子树替换为数值节点; changed 表示是否修改
NodePtr foldConstants(const NodePtr& n, const EvalCtx& ctx, bool* changed = nullptr);

// 判断子树是否含自由变量 x/y/t/theta (排除被积分/求和绑定的)
bool hasFreeVar(const NodePtr& n);

// 格式化值 (列表/矩阵/分布/推论字段)
std::string formatValue(const Value& v);

// 概率分布数值工具
double normCdf(double x);
double normInv(double p);
double distPdf(const std::string& name, const std::vector<double>& params, double x, bool* ok = nullptr);
double distCdf(const std::string& name, const std::vector<double>& params, double x, bool* ok = nullptr);
double distInv(const std::string& name, const std::vector<double>& params, double p, bool* ok = nullptr);
std::string distLabel(const std::string& name, const std::vector<double>& params);

} // namespace mt
