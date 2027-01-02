// Desmos离线复刻版 · AST -> 线性字节码 (CPU AVX2 / CUDA 共享)
#include "latex.h"
#include "eval_device.h"
#include "ast_util.h"
#include <algorithm>
#include <cstring>

namespace mt {
static constexpr double PI_D = 3.14159265358979323846;

int Program::paramIndex(const std::string& name) const {
  for (size_t i = 0; i < paramNames.size(); ++i)
    if (paramNames[i] == name) return (int)i;
  return -1;
}

static bool mapFunc(const std::string& name, Op* op) {
  static const std::pair<const char*, Op> tbl[] = {
    {"sin",Op::Sin},{"cos",Op::Cos},{"tan",Op::Tan},{"asin",Op::Asin},{"acos",Op::Acos},
    {"atan",Op::Atan},{"sinh",Op::Sinh},{"cosh",Op::Cosh},{"tanh",Op::Tanh},
    {"ln",Op::Ln},{"log",Op::Log10},{"log10",Op::Log10},{"exp",Op::Exp},
    {"abs",Op::Abs},{"sqrt",Op::Sqrt},{"floor",Op::Floor},{"ceil",Op::Ceil},
    {"round",Op::Round},{"sign",Op::Sign},{"min",Op::Min},{"max",Op::Max},
    {"fact",Op::Fact},{"normalpdf",Op::NormalPdf},{"normalcdf",Op::NormalCdf},
    {"binomialpmf",Op::BinomialPmf},
    {"sec",Op::Sec},{"csc",Op::Csc},{"cot",Op::Cot},
    {"asec",Op::Asec},{"arcsec",Op::Asec},{"acsc",Op::Acsc},{"arccsc",Op::Acsc},
    {"acot",Op::Acot},{"arccot",Op::Acot},
    {"csch",Op::Csch},{"sech",Op::Sech},{"coth",Op::Coth},
    {"asinh",Op::Asinh},{"arcsinh",Op::Asinh},{"arsinh",Op::Asinh},
    {"acosh",Op::Acosh},{"arccosh",Op::Acosh},{"arcosh",Op::Acosh},
    {"atanh",Op::Atanh},{"arctanh",Op::Atanh},{"artanh",Op::Atanh},
    {"acsch",Op::Acsch},{"arccsch",Op::Acsch},
    {"asech",Op::Asech},{"arcsech",Op::Asech},
    {"acoth",Op::Acoth},{"arccoth",Op::Acoth},
    {"arcsin",Op::Asin},{"arccos",Op::Acos},{"arctan",Op::Atan},
  };
  for (const auto& kv : tbl) if (name == kv.first) { *op = kv.second; return true; }
  return false;
}

static int varSlot(Program* p, const std::string& name) {
  if (name == "x") return 0;
  if (name == "y") return 1;
  if (name == "t" || name == "theta") return 2;   // 参数曲线/极坐标采样变量
  int idx = p->paramIndex(name);
  if (idx < 0) {
    idx = (int)p->paramNames.size();
    p->paramNames.push_back(name);
    p->params.push_back(1.0);   // 默认 1, UI 可建滑杆
  }
  return 3 + idx;
}

static thread_local std::vector<Instr>* g_out = nullptr;  // 当前指令输出流 (主程序或子程序体)

static void emit(Program* p, Op op, double imm = 0, int a = -1, int b = -1) {
  Instr in; in.op = op; in.imm = imm; in.a = a; in.b = b;
  if (g_out) g_out->push_back(in);
  else p->code.push_back(in);
}

static thread_local int g_compileDepth = 0;
static bool compileNode(const NodePtr& n, Program* p, std::string* err) {
  if (!n) return false;
  auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
  struct DepthGuard {
    bool ok;
    DepthGuard() : ok(++g_compileDepth <= kMaxExprDepth * 2) {}
    ~DepthGuard() { --g_compileDepth; }
  } dg;
  if (!dg.ok) return fail("表达式嵌套过深");
  switch (n->kind) {
    case Kind::Num: emit(p, Op::Const, n->num); return true;
    case Kind::Var: {
      if (n->name == "pi") { emit(p, Op::Const, 3.14159265358979323846); return true; }
      if (n->name == "e") { emit(p, Op::Const, 2.71828182845904523536); return true; }
      if (n->name == "tau") { emit(p, Op::Const, 6.28318530717958647692); return true; }
      if (n->name == "inf") { emit(p, Op::Const, (double)INFINITY); return true; }
      emit(p, Op::Param, (double)varSlot(p, n->name)); return true;
    }
    case Kind::Neg:
      if (!compileNode(n->ch[0], p, err)) return false;
      emit(p, Op::Neg); return true;
    case Kind::Add: case Kind::Sub: case Kind::Mul: case Kind::Div: case Kind::Pow:
    case Kind::Eq: case Kind::Neq: case Kind::Lt: case Kind::Le: case Kind::Gt: case Kind::Ge:
    case Kind::And: case Kind::Or: {
      static const std::pair<Kind, Op> tbl[] = {
        {Kind::Add,Op::Add},{Kind::Sub,Op::Sub},{Kind::Mul,Op::Mul},{Kind::Div,Op::Div},
        {Kind::Pow,Op::Pow},{Kind::Eq,Op::Eq},{Kind::Lt,Op::Lt},{Kind::Le,Op::Le},
        {Kind::Gt,Op::Gt},{Kind::Ge,Op::Ge},{Kind::And,Op::And},{Kind::Or,Op::Or},
      };
      Op op = Op::Add;
      for (const auto& kv : tbl) if (kv.first == n->kind) { op = kv.second; break; }
      if (!compileNode(n->ch[0], p, err) || !compileNode(n->ch[1], p, err)) return false;
      emit(p, op);
      if (n->kind == Kind::Neq) { emit(p, Op::Const, 0.0); emit(p, Op::Eq); emit(p, Op::Const, 0.0); emit(p, Op::Eq); }
      return true;
    }
    case Kind::Call: {
      if (n->ch.size() == 2 && (n->name == "pow" || n->name == "min" || n->name == "max" ||
                                n->name == "mod" || n->name == "root" || n->name == "gcd" ||
                                n->name == "lcm" || n->name == "logbase" || n->name == "log_b")) {
        if (!compileNode(n->ch[0], p, err)) return false;
        if (!compileNode(n->ch[1], p, err)) return false;
        if (n->name == "pow" || n->name == "root") {
          if (n->name == "root") { emit(p, Op::Const, 1.0); emit(p, Op::Div); }
          emit(p, Op::Pow);
        } else if (n->name == "mod") {
          emit(p, Op::Mod);
        } else if (n->name == "gcd") {
          emit(p, Op::Gcd);
        } else if (n->name == "lcm") {
          emit(p, Op::Lcm);
        } else if (n->name == "logbase" || n->name == "log_b") {
          emit(p, Op::LogBase);
        } else {
          emit(p, n->name == "min" ? Op::Min : Op::Max);
        }
        return true;
      }
      Op op;
      if (!mapFunc(n->name, &op)) return fail("不支持的函数: " + n->name);
      if (!n->ch.empty()) {
        if (!compileNode(n->ch[0], p, err)) return false;
        for (size_t i = 1; i < n->ch.size(); ++i)
          if (!compileNode(n->ch[i], p, err)) return false;
        emit(p, op, (double)n->ch.size());
      } else emit(p, op, 0.0);
      return true;
    }
    case Kind::Integral: case Kind::Sum: case Kind::Prod: {
      if (!compileNode(n->lo, p, err) || !compileNode(n->hi, p, err)) return false;
      const int slot = varSlot(p, n->boundVar.empty() ? "u" : n->boundVar);
      std::vector<Instr>* cur = g_out ? g_out : &p->code;
      const int opIdx = (int)cur->size();
      emit(p, n->kind == Kind::Integral ? Op::Integral : Op::Sum, (double)slot, 0, 0);
      // 子程序体编译到独立缓冲, 完成后再追加到子程序池 p->code (池内偏移, 稍后统一平移)
      std::vector<Instr> bodyBuf;
      std::vector<Instr>* saved = g_out;
      g_out = &bodyBuf;
      const bool ok = compileNode(n->ch[0], p, err);
      g_out = saved;
      if (!ok) return false;
      const int base = (int)p->code.size();
      p->code.insert(p->code.end(), bodyBuf.begin(), bodyBuf.end());
      (*cur)[opIdx].a = base;
      (*cur)[opIdx].b = (int)bodyBuf.size();
      return true;
    }
    case Kind::With: {
      // base with var=val: 在编译期直接代换, 避免对 x/y/t 等保留槽位做越界写入
      if (n->ch.empty() || !n->lo) return fail("with 缺少表达式");
      NodePtr sub = substitute(n->ch[0], n->boundVar, n->lo);
      return compileNode(sub, p, err);
    }
    case Kind::Restrict: {
      if (n->ch.size() < 2) return compileNode(n->ch[0], p, err);
      NodePtr value = n->ch[0];
      // 隐式方程 + 限制: 将 lhs=rhs 改写为 lhs-rhs 后再按条件掩码 (F=0 等值线)
      if (value && value->kind == Kind::Eq && value->ch.size() >= 2) {
        auto sub = std::make_shared<Node>(); sub->kind = Kind::Sub;
        sub->ch = {value->ch[0], value->ch[1]};
        value = sub;
      }
      if (!compileNode(value, p, err) || !compileNode(n->ch[1], p, err)) return false;
      emit(p, Op::Mask); return true;
    }
    case Kind::Point:
    case Kind::List: {
      if (n->ch.empty()) return fail("空列表无法编译为标量表达式");
      return compileNode(n->ch[0], p, err);
    }
    case Kind::Def: case Kind::Slider: {
      if (n->ch.empty()) return fail("空定义");
      return compileNode(n->ch[0], p, err);
    }
    case Kind::Action: case Kind::Matrix:
    case Kind::Piecewise: case Kind::Diff:
      return fail("该表达式类型需由 UI 层处理, 不作为绘图标量编译");
  }
  return fail("未知节点");
}

bool compile(const NodePtr& root, Program* out, std::string* err) {
  if (!out) return false;
  *out = Program{};
  if (!root) { if (err) *err = "空表达式"; return false; }
  // 主程序编译到独立缓冲, 子程序体进入 out->code 池; 最后拼为 [主程序][子程序池]
  std::vector<Instr> mainBuf;
  g_out = &mainBuf;
  const bool ok = compileNode(root, out, err);
  g_out = nullptr;
  if (!ok) return false;
  const int mainLen = (int)mainBuf.size();
  if (mainLen > 200000 || (int)out->code.size() > 200000) {
    if (err) *err = "表达式过于复杂 (字节码超限)";
    return false;
  }
  std::vector<Instr> all;
  all.reserve(mainBuf.size() + out->code.size());
  all.insert(all.end(), mainBuf.begin(), mainBuf.end());
  all.insert(all.end(), out->code.begin(), out->code.end());
  // 子程序偏移原为池内相对偏移, 平移 mainLen 得到最终绝对偏移
  for (int i = 0; i < (int)all.size(); ++i) {
    if (all[i].op == Op::Integral || all[i].op == Op::Sum) all[i].a += mainLen;
  }
  out->code.swap(all);
  out->mainLen = mainLen;
  out->valid = true;
  return true;
}

// 参考解释器: 与 CPU/CUDA 内核语义一致 (用于常量求值与单元测试)
double evalConst(Program prog, double x, double y, double t) {
  // 直接复用 CPU/CUDA 共享的迭代式解释器 (含精确 32 点 Gauss-Legendre 积分、
  // Gamma 解析延拓阶乘、嵌套积分/求和), 避免维护第二套退化实现。
  if (!prog.valid || prog.mainLen <= 0) return NAN;
  double r = 0;
  if (!dev::runCode(prog.code.data(), 0, prog.mainLen, prog.params.data(),
                    (int)prog.params.size(), x, y, t, 0.0, -1, r, 0))
    return NAN;
  return r;
}

} // namespace mt
