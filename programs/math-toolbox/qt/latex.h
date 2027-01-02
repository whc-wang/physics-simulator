#pragma once
// Desmos离线复刻版 · LaTeX 表达式存储、解析与 AST
// 表达式在存档 (.mtb) 中以 LaTeX 字符串保存, 运行时解析为可编译的 AST。
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace mt {

// 递归深度上限: 防止恶意/超深嵌套表达式造成栈溢出 (解析、序列化与排版共用)
constexpr int kMaxExprDepth = 96;

struct Node;
using NodePtr = std::shared_ptr<Node>;

enum class Kind {
  Num, Var,                 // 数值常量 / 变量 (x,y,t,a,...,pi,e)
  Add, Sub, Mul, Div, Pow, Neg,
  Call,                     // 函数调用: sin/cos/... args
  Integral, Sum, Prod, Diff,// 积分 / 求和 / 连乘 / 导数
  With,                     // 代换: expr with var=value
  List, Matrix, Point,      // 列表 / 矩阵 / 点 (含向量)
  Eq, Neq, Lt, Le, Gt, Ge,  // 关系 (隐式方程 / 不等式)
  And, Or, Restrict,        // 逻辑与 / 或 / 限制 { ... }
  Piecewise,                // 分段 cases
  Action,                   // a -> expr 更新规则 (逗号分隔多条)
  Slider,                   // a = 常数 (带滑杆元数据)
  Def,                      // f(x) = expr / A = matrix / L = list
};

struct Node {
  Kind kind = Kind::Num;
  double num = 0.0;
  std::string name;          // 变量名 / 函数名 / 绑定变量
  std::vector<NodePtr> ch;   // 子节点
  // Integral / Sum / Prod / Diff / With
  std::string boundVar;
  NodePtr lo, hi;            // 积分/求和上下限、With 的替代值
  // Matrix / List
  int rows = 0, cols = 0;
  // Restriction / Point: 附属元数据
  std::string tag;
  // Def: 函数形参名 (f(x,y)=...)
  std::vector<std::string> args;
};

// 解析 LaTeX 表达式; 失败时返回 nullptr 并填写 err。
NodePtr parseLatex(const std::string& latex, std::string* err = nullptr);

// AST -> LaTeX (规范化, 用于存档与回显)
std::string toLatex(const NodePtr& n);

// 常见 LaTeX -> 内部 ASCII 记号预处理 (frac/sqrt/int/sum/begin{bmatrix} 等)
std::string preprocessLatex(const std::string& latex);

// 表达式分类 (用于决定绘图方式)
enum class PlotKind {
  Invalid, Explicit, Implicit, Inequality, Point, Parametric, Polar,
  Definition, Action, Note,
};
struct ExprInfo {
  PlotKind kind = PlotKind::Invalid;
  std::string lhsName;       // 定义/动作目标变量名
  std::string freeVar;       // 显式方程自变量 (通常 x / t / theta)
  bool hasIntegral = false;
  bool hasMatrix = false;
};
ExprInfo classify(const NodePtr& root);

// ---- 可编译字节码 (CPU AVX2 / CUDA 共享同一套指令) ----
enum class Op : uint8_t {
  Const, VarX, VarY, VarT, Param,
  Add, Sub, Mul, Div, Pow, Neg,
  Sin, Cos, Tan, Asin, Acos, Atan, Sinh, Cosh, Tanh,
  Ln, Log10, Exp, Abs, Sqrt, Floor, Ceil, Round, Sign, Min, Max, Fact,
  // 特殊: 定积分 / 求和, 在运行时对每个样本并行数值积分
  Integral, Sum,
  // 关系/逻辑 (隐式方程与不等式)
  Eq, Lt, Le, Gt, Ge, And, Or,
  // 分布 / 统计辅助
  NormalPdf, NormalCdf, BinomialPmf,
  // 列表下标 (参数化列表绘图)
  ListAt, Mask,                    // restriction: value * (cond ? 1 : NaN)
  // 扩展函数 (Desmos 函数库)
  Sec, Csc, Cot, Asec, Acsc, Acot, Csch, Sech, Coth,
  Asinh, Acosh, Atanh, Acsch, Asech, Acoth,
  LogBase, Mod, Gcd, Lcm,
};

struct Instr {
  Op op = Op::Const;
  double imm = 0.0;          // Const 常量, 或 Param 的索引, ListAt 的索引
  int a = -1, b = -1;        // 操作数 (指令索引/输出槽), Integral/Sum 附加索引
};

struct Program {
  std::vector<Instr> code;
  int mainLen = 0;              // 主程序长度 (其后为积分/求和子程序)
  std::vector<double> params;   // 全局变量值 (滑杆/已定义常量)
  std::vector<std::string> paramNames;
  std::vector<double> listData; // 列表/点集数据
  bool valid = false;
  std::string error;
  int paramIndex(const std::string& name) const;
};

// 将 AST 编译为线性字节码 (逆波兰式, 栈执行); 支持 x/y/t 与参数变量。
bool compile(const NodePtr& root, Program* out, std::string* err = nullptr);

// 求值辅助 (供 UI 变量/值显示与单元测试使用)
double evalConst(Program prog, double x = 0, double y = 0, double t = 0);

} // namespace mt
