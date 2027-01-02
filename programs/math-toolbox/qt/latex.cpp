// Desmos离线复刻版 · LaTeX 预处理 / 解析 / 序列化 / 分类
#include "latex.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <set>
#include <sstream>
#ifdef PS_HAVE_RUST_LATEX
#include "mt-latex-safe/src/lib.rs.h"
#endif

namespace mt {

// 输入与 AST 规模上限: 防止超长/超大规模表达式耗尽内存或解析时间
constexpr size_t kMaxLatexInput = 32768;
constexpr size_t kMaxTokens = 65536;
constexpr int kMaxListItems = 100000;
constexpr int kMaxMatrixRows = 128;
constexpr int kMaxMatrixCols = 128;
constexpr int kMaxMatrixElems = 16384;

static bool isIdentStart(char c) { return std::isalpha((unsigned char)c) || c == '_'; }
static bool isIdentChar(char c) { return std::isalnum((unsigned char)c) || c == '_'; }

// 从 pos 处的 '{' 找到匹配的 '}' (返回 '}' 下标, 找不到返回 -1)
static int matchBrace(const std::string& s, size_t pos) {
  if (pos >= s.size() || s[pos] != '{') return -1;
  int depth = 0;
  for (size_t i = pos; i < s.size(); ++i) {
    if (s[i] == '{') ++depth;
    else if (s[i] == '}') { if (--depth == 0) return (int)i; }
  }
  return -1;
}

// 将 LaTeX 命令规约为可递归下降解析的 ASCII 形式
std::string preprocessLatex(const std::string& in) {
#ifdef PS_HAVE_RUST_LATEX
  // 安全 Rust 实现: 全部字符串切片经边界检查, 杜绝畸形 LaTeX 越界/panic
  return static_cast<std::string>(preprocess_latex_rs(in));
#else
  std::string s = in;
  auto rep = [&](const std::string& a, const std::string& b) {
    size_t p;
    while ((p = s.find(a)) != std::string::npos) s.replace(p, a.size(), b);
  };
  // 键盘输入的数学符号 (√ π θ ≤ ≥ ≠ → · − ² ³ × ÷) 归一化为 ASCII 记号
  rep("\xE2\x88\x9A", "sqrt");
  rep("\xCF\x80", "pi");
  rep("\xCE\xB8", "theta");
  rep("\xCE\xB1", "alpha");
  rep("\xCE\xB2", "beta");
  rep("\xCF\x84", "tau");
  rep("\xE2\x88\x9E", "inf");
  rep("\xE2\x89\xA4", "<=");
  rep("\xE2\x89\xA5", ">=");
  rep("\xE2\x89\xA0", "!=");
  rep("\xE2\x86\x92", "->");
  rep("\xC2\xB7", "*");
  rep("\xE2\x8B\x85", "*");
  rep("\xE2\x88\x92", "-");
  rep("\xC2\xB2", "^2");
  rep("\xC2\xB3", "^3");
  rep("\xC3\x97", "*");
  rep("\xC3\xB7", "/");
  // #行列 矩阵创建: #33 -> matrix(3,3), #23 -> matrix(2,3)
  for (size_t i = 0; i + 2 < s.size(); ++i) {
    if (s[i] == '#' && std::isdigit((unsigned char)s[i + 1]) && std::isdigit((unsigned char)s[i + 2])) {
      std::string rep = "matrix(" + std::string(1, s[i + 1]) + "," + std::string(1, s[i + 2]) + ")";
      s.replace(i, 3, rep);
      i += rep.size() - 1;
    }
  }
  // 先处理需要保留语义的命令 (必须先于通用删除)
  rep("\\left\\{", "{"); rep("\\right\\}", "}");
  rep("\\left(", "("); rep("\\right)", ")");
  rep("\\left[", "["); rep("\\right]", "]");
  rep("\\{", "{"); rep("\\}", "}");
  rep("\\text{ with }", " with ");
  rep("\\text{ and }", " and ");
  rep("\\text{ or }", " or ");
  // 去除排版命令
  for (const char* cmd : {"\\left", "\\right", "\\bigl", "\\bigr", "\\Bigl", "\\Bigr",
                          "\\quad", "\\qquad", "\\,", "\\;", "\\:", "\\!", "\\ ", "\\displaystyle",
                          "\\text{", "\\mathrm{"}) {
    std::string c(cmd);
    if (c.back() == '{') rep(c, "");   // 注: 对应右括号仍保留, 可安全忽略
    else rep(c, "");
  }
  rep("dfrac", "frac"); rep("tfrac", "frac");
  rep("\\cdot", "*"); rep("\\times", "*"); rep("\\ast", "*");
  rep("\\leq", "<="); rep("\\le", "<="); rep("\\geq", ">="); rep("\\ge", ">=");
  rep("\\neq", "!="); rep("\\ne", "!=");
  rep("\\rightarrow", "->"); rep("\\to", "->"); rep("\\Rightarrow", "->");
  rep("\\approx", "="); rep("\\pi", "pi"); rep("\\tau", "tau"); rep("\\infty", "inf");
  rep("\\theta", "theta"); rep("\\alpha", "alpha"); rep("\\beta", "beta");
  // 通用 \text{...} -> 内容
  for (int pass = 0; pass < 8; ++pass) {
    size_t p = s.find("\\text{");
    if (p == std::string::npos) break;
    size_t q = s.find('}', p + 6);
    if (q == std::string::npos) break;
    s = s.substr(0, p) + s.substr(p + 6, q - (p + 6)) + s.substr(q + 1);
  }
  rep("\\Delta", "Delta"); rep("\\lambda", "lambda"); rep("\\sigma", "sigma");
  rep("\\sum", "sum"); rep("\\prod", "prod"); rep("\\int", "int");
  rep("\\ln", "ln"); rep("\\log", "log"); rep("\\sin", "sin"); rep("\\cos", "cos");
  rep("\\tan", "tan"); rep("\\exp", "exp"); rep("\\abs", "abs");
  rep("\\begin{bmatrix}", "B[["); rep("\\end{bmatrix}", "]]");
  rep("\\begin{pmatrix}", "B[["); rep("\\end{pmatrix}", "]]");
  rep("\\begin{cases}", "cases["); rep("\\end{cases}", "]");
  rep("\\begin{matrix}", "B[["); rep("\\end{matrix}", "]]");
  rep("&", ","); rep("\\\\", ";");

  // \frac{a}{b} -> (a)/(b), 迭代处理嵌套
  for (int pass = 0; pass < 16; ++pass) {
    size_t p = s.find("\\frac");
    if (p == std::string::npos) break;
    size_t q = p + 5;
    while (q < s.size() && s[q] == ' ') ++q;
    if (q >= s.size() || s[q] != '{') { s.replace(p, 5, "     "); continue; }
    int e1 = matchBrace(s, q);
    if (e1 < 0) break;
    size_t r = (size_t)e1 + 1;
    while (r < s.size() && s[r] == ' ') ++r;
    if (r >= s.size() || s[r] != '{') { s.replace(p, 4, "    "); continue; }
    int e2 = matchBrace(s, r);
    if (e2 < 0) break;
    std::string num = s.substr(q + 1, (size_t)(e1 - q - 1));
    std::string den = s.substr(r + 1, (size_t)(e2 - r - 1));
    s = s.substr(0, p) + "((" + num + ")/(" + den + "))" + s.substr((size_t)e2 + 1);
  }
  // \sqrt[n]{x} -> root(n,x), \sqrt{x} -> sqrt(x)
  for (int pass = 0; pass < 16; ++pass) {
    size_t p = s.find("\\sqrt");
    if (p == std::string::npos) break;
    size_t q = p + 5;
    while (q < s.size() && s[q] == ' ') ++q;
    if (q >= s.size()) break;
    if (s[q] == '[') {
      size_t rb = s.find(']', q);
      int e = rb != std::string::npos ? matchBrace(s, rb + 1) : -1;
      if (e < 0) break;
      std::string n = s.substr(q + 1, rb - q - 1);
      std::string x = s.substr(rb + 2, (size_t)(e - (int)rb - 2));
      s = s.substr(0, p) + "root(" + n + "," + x + ")" + s.substr((size_t)e + 1);
    } else if (s[q] == '{') {
      int e = matchBrace(s, q);
      if (e < 0) break;
      std::string x = s.substr(q + 1, (size_t)(e - q - 1));
      s = s.substr(0, p) + "sqrt(" + x + ")" + s.substr((size_t)e + 1);
    } else { s.replace(p, 5, "     "); }
  }
  // \int_{a}^{b} body d(var) -> int[a,b]{body}d(var); \sum_{i=a}^{b} body -> sum[i,a,b]{body}
  auto braces = [&](const std::string& str, size_t pos, std::string* content) -> size_t {
    if (pos >= str.size() || str[pos] != '{') return std::string::npos;
    int d = 0;
    for (size_t i = pos; i < str.size(); ++i) {
      if (str[i] == '{') ++d;
      else if (str[i] == '}') {
        if (--d == 0) { *content = str.substr(pos + 1, i - pos - 1); return i + 1; }
      }
    }
    return std::string::npos;
  };
  auto parseBound = [&](const std::string& str, size_t pos, std::string* out) -> size_t {
    if (pos >= str.size()) return std::string::npos;
    if (str[pos] == '{') return braces(str, pos, out);
    if (std::isdigit((unsigned char)str[pos])) {
      size_t j = pos;
      while (j < str.size() && (std::isdigit((unsigned char)str[j]) || str[j] == '.')) ++j;
      *out = str.substr(pos, j - pos);
      return j;
    }
    *out = str.substr(pos, 1);
    return pos + 1;
  };
  for (int pass = 0; pass < 12; ++pass) {
    size_t p = s.find("int_");
    if (p == std::string::npos) break;
    if (p > 0 && isIdentChar(s[p - 1])) { s.replace(p, 4, "    "); continue; }
    std::string lo, hi;
    size_t q = parseBound(s, p + 4, &lo);
    if (q == std::string::npos || q >= s.size() || s[q] != '^') { s.replace(p, 4, "    "); continue; }
    size_t r = parseBound(s, q + 1, &hi);
    if (r == std::string::npos) break;
    // 扫描 body 找到顶层 d<单字母> (如 dt/dx), 提取绑定变量并从 body 删除; 省略 dx 时默认对 x 积分
    int depth = 0; std::string bvar = "x"; size_t dpos = std::string::npos;
    for (size_t i = r; i < s.size(); ++i) {
      char c = s[i];
      if (c == '{' || c == '(' || c == '[') ++depth;
      else if (c == '}' || c == ')' || c == ']') {
        if (depth == 0) break;
        --depth;
      } else if (depth == 0 && c == 'd' && i + 1 < s.size() &&
                 std::isalpha((unsigned char)s[i + 1]) &&
                 (i + 2 >= s.size() || !isIdentChar(s[i + 2]))) {
        dpos = i; bvar = std::string(1, s[i + 1]); break;
      }
    }
    std::string body = s.substr(r, dpos == std::string::npos ? std::string::npos : dpos - r);
    if (dpos != std::string::npos) {
      size_t tail = dpos + 2;
      while (tail < s.size() && std::isspace((unsigned char)s[tail])) ++tail;
      s = s.substr(0, p) + "int[" + lo + "," + hi + "," + bvar + "]{" + body + "}" + s.substr(tail);
    } else {
      s = s.substr(0, p) + "int[" + lo + "," + hi + "," + bvar + "]{" + s.substr(r) + "}";
    }
  }
  for (int pass = 0; pass < 12; ++pass) {
    size_t p = s.find("sum_{");
    if (p == std::string::npos) break;
    if (p > 0 && isIdentChar(s[p-1])) { s.replace(p, 5, "     "); continue; }
    std::string idxSpec;
    size_t q = braces(s, p + 4, &idxSpec);
    if (q == std::string::npos || s.compare(q, 2, "^{") != 0) { s.replace(p, 5, "     "); continue; }
    std::string hi;
    size_t r = braces(s, q + 1, &hi);
    if (r == std::string::npos) break;
    const size_t eq = idxSpec.find('=');
    const std::string var = eq == std::string::npos ? "k" : idxSpec.substr(0, eq);
    const std::string lo = eq == std::string::npos ? "1" : idxSpec.substr(eq + 1);
    int depth = 0; bool closed = false;
    for (size_t i = r; i < s.size(); ++i) {
      char c = s[i];
      if (c == '{' || c == '(' || c == '[') ++depth;
      else if (c == '}' || c == ')' || c == ']') {
        if (depth == 0) { s.insert(i, "}"); closed = true; break; }
        --depth;
      } else if (depth == 0 && (c == '+' || c == '-' || c == ',' || c == '=' || c == '<' || c == '>')) {
        s.insert(i, "}"); closed = true; break;
      }
    }
    if (!closed) s += "}";
    s = s.substr(0, p) + "sum[" + var + "," + lo + "," + hi + "]{" + s.substr(r);
  }
  // log_{b}(x) / log_b(x) -> logbase(b,x)
  for (int pass = 0; pass < 8; ++pass) {
    size_t p = s.find("log_");
    if (p == std::string::npos) break;
    if (p > 0 && (std::isalnum((unsigned char)s[p - 1]) || s[p - 1] == '_')) break;
    size_t q = p + 4;
    std::string base;
    if (q < s.size() && s[q] == '{') {
      size_t r = s.find('}', q);
      if (r == std::string::npos) break;
      base = s.substr(q + 1, r - q - 1); q = r + 1;
    } else if (q < s.size()) {
      base = std::string(1, s[q]); ++q;
    } else break;
    while (q < s.size() && s[q] == ' ') ++q;
    if (q < s.size() && s[q] == '(') {
      int d = 0; size_t r = q;
      for (; r < s.size(); ++r) {
        if (s[r] == '(') ++d;
        else if (s[r] == ')') { if (--d == 0) break; }
      }
      if (r < s.size()) {
        std::string arg = s.substr(q + 1, r - q - 1);
        s = s.substr(0, p) + "logbase(" + base + "," + arg + ")" + s.substr(r + 1);
        continue;
      }
    }
    break;
  }
  return s;
#endif
}

struct Tok {
  enum T { End, Num, Id, Op, LPar, RPar, LBrk, RBrk, LBrace, RBrace, Comma, Semi } t = End;
  std::string text;
  double num = 0;
};

static std::vector<Tok> tokenize(const std::string& s, std::string* err) {
  std::vector<Tok> ts;
  size_t i = 0;
  while (i < s.size()) {
    char c = s[i];
    if (std::isspace((unsigned char)c)) { ++i; continue; }
    Tok tk;
    if (std::isdigit((unsigned char)c) || (c == '.' && i + 1 < s.size() && std::isdigit((unsigned char)s[i+1]))) {
      size_t j = i;
      bool seenDot = false;
      while (j < s.size()) {
        if (std::isdigit((unsigned char)s[j])) { ++j; continue; }
        if (s[j] == '.' && !seenDot && j + 1 < s.size() && std::isdigit((unsigned char)s[j + 1])) { seenDot = true; ++j; continue; }
        break;
      }
      if (j < s.size() && (s[j] == 'e' || s[j] == 'E')) {
        size_t k = j + 1;
        if (k < s.size() && (s[k] == '+' || s[k] == '-')) ++k;
        if (k < s.size() && std::isdigit((unsigned char)s[k])) {
          while (k < s.size() && std::isdigit((unsigned char)s[k])) ++k;
          j = k;
        }
      }
      tk.t = Tok::Num;
      try { tk.num = std::stod(s.substr(i, j - i)); }
      catch (...) { if (err) *err = "非法数字"; return {}; }
      tk.text = s.substr(i, j - i);
      i = j;
    } else if (isIdentStart(c)) {
      size_t j = i;
      while (j < s.size() && isIdentChar(s[j])) ++j;
      tk.t = Tok::Id; tk.text = s.substr(i, j - i); i = j;
    } else if (c == '(' || c == '[' || c == '{') {
      tk.t = c == '(' ? Tok::LPar : (c == '[' ? Tok::LBrk : Tok::LBrace);
      tk.text = std::string(1, c); ++i;
    } else if (c == ')' || c == ']' || c == '}') {
      tk.t = c == ')' ? Tok::RPar : (c == ']' ? Tok::RBrk : Tok::RBrace);
      tk.text = std::string(1, c); ++i;
    } else if (c == ',') { tk.t = Tok::Comma; tk.text = ","; ++i; }
    else if (c == ';') { tk.t = Tok::Semi; tk.text = ";"; ++i; }
    else {
      // 多字符运算符
      size_t len = 1;
      if (i + 2 < s.size() && s.compare(i, 3, "...") == 0) len = 3;
      else if (i + 1 < s.size()) {
        std::string two = s.substr(i, 2);
        if (two == "<=" || two == ">=" || two == "!=" || two == "->" || two == "==" || two == "**") len = 2;
      }
      tk.t = Tok::Op; tk.text = s.substr(i, len); i += len;
    }
    ts.push_back(tk);
  }
  Tok e; e.t = Tok::End; ts.push_back(e);
  return ts;
}

static const std::set<std::string> kFuncs = {
  "sin","cos","tan","asin","acos","atan","sinh","cosh","tanh","asinh","acosh","atanh",
  "ln","log","log10","exp","abs","sqrt","root","floor","ceil","round","sign","min","max",
  "mod","pow","fact","random","normalpdf","normalcdf","binomialpmf","uniformpdf","uniformcdf",
  "mean","median","stdev","sum","total","prod","sort","join","unique","length","det","trace",
  "rref","rank","transpose","rows","columns","stats","integrate","diff","subst","with"
};

class Parser {
public:
  Parser(const std::vector<Tok>& ts, std::string* err) : ts(ts), err(err) {}
  NodePtr parse() {
    auto n = parseAction();
    if (!n) return nullptr;
    if (cur().t != Tok::End) { fail("多余记号: " + cur().text); return nullptr; }
    return n;
  }
private:
  const std::vector<Tok>& ts;
  size_t p = 0;
  int depth_ = 0;
  std::string* err = nullptr;
  struct DepthGuard {
    Parser& owner;
    explicit DepthGuard(Parser& o) : owner(o) { ++owner.depth_; }
    ~DepthGuard() { --owner.depth_; }
    bool ok() const { return owner.depth_ <= kMaxExprDepth; }
  };
  const Tok& cur() const { return ts[p]; }
  const Tok& peek(int k = 1) const { return ts[std::min(p + k, ts.size() - 1)]; }
  void advance() { if (cur().t != Tok::End) ++p; }
  bool match(const std::string& op) { if (cur().t == Tok::Op && cur().text == op) { advance(); return true; } return false; }
  bool matchComma() { if (cur().t == Tok::Comma) { advance(); return true; } return false; }
  bool matchT(Tok::T t) { if (cur().t == t) { advance(); return true; } return false; }
  bool matchId(const std::string& w) { if (cur().t == Tok::Id && cur().text == w) { advance(); return true; } return false; }
  void fail(const std::string& msg) { if (err && err->empty()) *err = msg; }

  static NodePtr N(Kind k) { auto n = std::make_shared<Node>(); n->kind = k; return n; }

  // action: 规则列表 (a -> expr, b -> expr)
  NodePtr parseAction() {
    if (cur().t == Tok::Id && peek().t == Tok::Op && peek().text == "->") {
      auto n = N(Kind::Action);
      while (true) {
        if (cur().t != Tok::Id) { fail("动作目标必须是变量"); return nullptr; }
        auto rule = N(Kind::Eq); rule->name = cur().text; advance();
        if (!match("->")) { fail("动作缺少 ->"); return nullptr; }
        rule->ch.push_back(parseAndOr());
        if (!rule->ch[0]) return nullptr;
        n->ch.push_back(rule);
        if (!matchComma()) break;
      }
      return n;
    }
    return parseAndOr();
  }
  // with / 代换
  NodePtr parseWith() {
    DepthGuard dg(*this);
    if (!dg.ok()) { fail("表达式嵌套过深"); return nullptr; }
    auto base = parseCompare();
    if (!base) return nullptr;
    if (matchId("with")) {
      auto n = N(Kind::With); n->ch.push_back(base);
      if (cur().t != Tok::Id) { fail("with 后需变量名"); return nullptr; }
      n->boundVar = cur().text; advance();
      if (!match("=")) { fail("with 需 var=value"); return nullptr; }
      n->lo = parseWith();
      if (!n->lo) return nullptr;
      base = n;
    }
    return base;
  }
  NodePtr parseAndOr() {
    auto n = parseWith();
    while (cur().t == Tok::Id && (cur().text == "and" || cur().text == "or")) {
      auto op = cur().text; advance();
      auto r = parseWith(); if (!r) return nullptr;
      auto p = N(op == "and" ? Kind::And : Kind::Or); p->ch = {n, r}; n = p;
    }
    return n;
  }
  NodePtr parseCompare() {
    auto n = parseAdd();
    if (n && cur().t == Tok::Op && (cur().text == "=" || cur().text == "==")) {
      if (n->kind == Kind::Call && !n->name.empty()) {
        advance();
        auto def = N(Kind::Def); def->name = n->name;
        for (const auto& a : n->ch) def->args.push_back(a && a->kind == Kind::Var ? a->name : "");
        def->ch.push_back(parseAndOr());
        if (!def->ch[0]) return nullptr;
        return def;
      }
      if (n->kind == Kind::Var && !n->name.empty()) {
        advance();
        auto r = parseAndOr(); if (!r) return nullptr;
        if (r->kind == Kind::Num && (n->name == "a" || n->name == "b" || n->name == "k" ||
                                     n->name == "c" || n->name == "m" || n->name == "n" || n->name == "t")) {
          auto sl = N(Kind::Slider); sl->name = n->name; sl->num = r->num; sl->ch.push_back(r);
          return sl;
        }
        auto def = N(Kind::Def); def->name = n->name; def->ch.push_back(r);
        return def;
      }
    }
    NodePtr cmpChain, lastRhs;
    bool inChain = false;
    while (cur().t == Tok::Op) {
      const std::string& o = cur().text;
      Kind k;
      if (o == "=" || o == "==") k = Kind::Eq;
      else if (o == "!=") k = Kind::Neq;
      else if (o == "<") k = Kind::Lt;
      else if (o == "<=") k = Kind::Le;
      else if (o == ">") k = Kind::Gt;
      else if (o == ">=") k = Kind::Ge;
      else break;
      advance();
      NodePtr lhs = inChain ? lastRhs : n;
      auto r = parseAdd(); if (!r) return nullptr;
      auto p = N(k); p->ch = {lhs, r};
      if (!inChain) { cmpChain = p; inChain = true; }
      else {   // 链式比较 a<b<c -> And(a<b, b<c)
        auto a = N(Kind::And); a->ch = {cmpChain, p}; cmpChain = a;
      }
      lastRhs = r;
    }
    if (inChain) n = cmpChain;
    return n;
  }
  NodePtr parseAdd() {
    auto n = parseMul();
    while (cur().t == Tok::Op && (cur().text == "+" || cur().text == "-")) {
      std::string o = cur().text; advance();
      auto r = parseMul(); if (!r) return nullptr;
      auto p = N(o == "+" ? Kind::Add : Kind::Sub); p->ch = {n, r}; n = p;
    }
    return n;
  }
  static bool startsFactor(const Tok& t) {
    if (t.t == Tok::Id && (t.text == "and" || t.text == "or" || t.text == "with")) return false;
    return t.t == Tok::Num || t.t == Tok::Id || t.t == Tok::LPar || t.t == Tok::LBrk;
  }
  NodePtr parseMul() {
    auto n = parseUnary();
    while ((cur().t == Tok::Op && (cur().text == "*" || cur().text == "/" || cur().text == "\\")) ||
           startsFactor(cur())) {
      std::string o = (cur().t == Tok::Op) ? cur().text : "*";
      bool implicit = (cur().t != Tok::Op);
      if (!implicit) advance();
      auto r = parseUnary(); if (!r) return nullptr;
      auto p = N(o == "/" ? Kind::Div : Kind::Mul); p->ch = {n, r}; n = p;
    }
    return n;
  }
  NodePtr parseUnary() {
    if (cur().t == Tok::Op && (cur().text == "-" || cur().text == "+")) {
      bool neg = cur().text == "-"; advance();
      auto n = parseUnary(); if (!n) return nullptr;
      if (!neg) return n;
      auto p = N(Kind::Neg); p->ch.push_back(n); return p;
    }
    return parsePow();
  }
  NodePtr parsePow() {
    auto n = parsePostfix();
    if (cur().t == Tok::Op && (cur().text == "^" || cur().text == "**")) {
      advance();
      NodePtr r;
      if (cur().t == Tok::LBrace) {   // 花括号分组指数: x^{-1} / A^{-1}
        advance();
        r = parseAndOr(); if (!r) return nullptr;
        if (!matchT(Tok::RBrace)) { fail("指数缺 }"); return nullptr; }
      } else {
        r = parseUnary(); if (!r) return nullptr;  // 右结合
      }
      auto p = N(Kind::Pow); p->ch = {n, r}; return p;
    }
    return n;
  }
  NodePtr parsePostfix() {
    auto n = parsePrimary();
    while (n) {
      if (cur().t == Tok::Op && cur().text == "!") {
        advance(); auto p = N(Kind::Call); p->name = "fact"; p->ch.push_back(n); n = p;
      } else if (cur().t == Tok::LBrace) {   // 限制 {cond}
        advance();
        auto r = N(Kind::Restrict); r->ch.push_back(n);
        r->ch.push_back(parseAndOr()); if (!r->ch[1]) return nullptr;
        if (!matchT(Tok::RBrace)) { fail("限制缺 }"); return nullptr; }
        n = r;
      } else if (cur().t == Tok::Op && cur().text == ".") {   // 成员访问 / 方法调用: dist.pdf(x)、test.p
        advance();
        if (cur().t != Tok::Id) { fail("成员名缺失"); return nullptr; }
        std::string mem = cur().text; advance();
        if (cur().t == Tok::LPar) {
          advance();
          auto c = N(Kind::Call); c->name = mem; c->ch.push_back(n);
          if (cur().t != Tok::RPar) {
            while (true) { c->ch.push_back(parseAndOr()); if (!c->ch.back()) return nullptr; if (!matchComma()) break; }
          }
          if (!matchT(Tok::RPar)) { fail("方法调用括号不匹配"); return nullptr; }
          n = c;
        } else {
          auto c = N(Kind::Call); c->name = "__member__"; c->tag = mem; c->ch.push_back(n);
          n = c;
        }
      } else if (cur().t == Tok::LBrk) {   // 后缀索引/切片: sort(L)[1]、L[1...2]
        advance();
        auto c = N(Kind::Call); c->name = "__index__"; c->ch.push_back(n);
        if (cur().t != Tok::RBrk) {
          while (true) {
            auto arg = parseAdd(); if (!arg) return nullptr;
            if (cur().t == Tok::Op && cur().text == "...") {
              advance();
              auto hi = parseAdd(); if (!hi) return nullptr;
              auto rng = N(Kind::Call); rng->name = "__range__"; rng->ch = {arg, hi};
              c->ch.push_back(rng);
            } else c->ch.push_back(arg);
            if (!matchComma()) break;
          }
        }
        if (!matchT(Tok::RBrk)) { fail("索引缺 ]"); return nullptr; }
        n = c;
      } else break;
    }
    return n;
  }
  NodePtr parsePrimary() {
    DepthGuard dg(*this);
    if (!dg.ok()) { fail("表达式嵌套过深"); return nullptr; }
    const Tok& t = cur();
    if (t.t == Tok::Num) { advance(); auto n = N(Kind::Num); n->num = t.num; return n; }
    if (t.t == Tok::Id) {
      std::string id = t.text; advance();
      if (id == "and" || id == "or" || id == "with") { fail("意外的关键字: " + id); return nullptr; }
      // 导数记号: f'(x) / f''(x)
      if (cur().t == Tok::Op && cur().text == "'" && peek().t == Tok::LPar) {
        int primes = 0;
        while (cur().t == Tok::Op && cur().text == "'") { advance(); ++primes; }
        advance();
        auto c = N(Kind::Call); c->name = "__deriv__"; c->tag = std::to_string(primes);
        auto fv = N(Kind::Var); fv->name = id; c->ch.push_back(fv);
        if (cur().t != Tok::RPar) {
          while (true) { c->ch.push_back(parseAndOr()); if (!c->ch.back()) return nullptr; if (!matchComma()) break; }
        }
        if (!matchT(Tok::RPar)) { fail("导数括号不匹配"); return nullptr; }
        return c;
      }
      // 前缀积分/求和: int[a,b]{expr}dx, sum[i,a,b]{expr}
      if ((id == "int" || id == "integrate") && cur().t == Tok::LBrk) {
        advance();
        auto n = N(Kind::Integral);
        n->lo = parseAdd(); if (!matchComma()) { fail("int 需 [a,b]"); return nullptr; }
        n->hi = parseAdd();
        if (matchComma()) {
          if (cur().t != Tok::Id) { fail("int 缺绑定变量"); return nullptr; }
          n->boundVar = cur().text; advance();
        }
        if (!matchT(Tok::RBrk)) { fail("int 缺 ]"); return nullptr; }
        if (cur().t != Tok::LBrace) { fail("int 缺 {body}"); return nullptr; }
        advance(); n->ch.push_back(parseAndOr()); if (!n->ch[0]) return nullptr;
        if (!matchT(Tok::RBrace)) { fail("int body 缺 }"); return nullptr; }
        return n;
      }
      if ((id == "sum" || id == "prod") && cur().t == Tok::LBrk) {
        advance();
        auto n = N(id == "sum" ? Kind::Sum : Kind::Prod);
        if (cur().t != Tok::Id) { fail("sum 需索引变量"); return nullptr; }
        n->boundVar = cur().text; advance();
        if (!matchComma()) { fail("sum 需 [i,a,b]"); return nullptr; }
        n->lo = parseAdd(); if (!matchComma()) { fail("sum 需 [i,a,b]"); return nullptr; }
        n->hi = parseAdd(); if (!matchT(Tok::RBrk)) { fail("sum 缺 ]"); return nullptr; }
        if (cur().t != Tok::LBrace) { fail("sum 缺 {body}"); return nullptr; }
        advance(); n->ch.push_back(parseAndOr()); if (!n->ch[0]) return nullptr;
        matchT(Tok::RBrace);
        return n;
      }
      if (cur().t == Tok::LBrk && peek().t == Tok::LBrk) {  // A[[a,b],[c,d]] 矩阵
        advance();                                          // 跳过外层 [
        auto n = N(Kind::Matrix);
        while (cur().t == Tok::LBrk) {
          advance();
          int cols = 0;
          while (true) {
            n->ch.push_back(parseAdd()); if (!n->ch.back()) return nullptr;
            ++cols;
            if (!matchComma()) break;
          }
          if (!matchT(Tok::RBrk)) { fail("矩阵行缺 ]"); return nullptr; }
          if (n->rows == 0) n->cols = cols;
          else if (n->cols != cols) { fail("矩阵行列数不一致"); return nullptr; }
          ++n->rows;
          if (!matchComma()) break;
        }
        if (!matchT(Tok::RBrk)) { fail("矩阵缺 ]"); return nullptr; }
        auto def = N(Kind::Def); def->name = id; def->ch.push_back(n);
        return def;
      }
      if (cur().t == Tok::LBrk) {   // 索引/切片: L[i]、L[i...j]、A[i,j]、A[i...j,k...l]
        advance();
        auto c = N(Kind::Call); c->name = "__get__";
        auto base = N(Kind::Var); base->name = id; c->ch.push_back(base);
        if (cur().t != Tok::RBrk) {
          while (true) {
            auto arg = parseAdd(); if (!arg) return nullptr;
            if (cur().t == Tok::Op && cur().text == "...") {
              advance();
              auto hi = parseAdd(); if (!hi) return nullptr;
              auto rng = N(Kind::Call); rng->name = "__range__"; rng->ch = {arg, hi};
              c->ch.push_back(rng);
            } else c->ch.push_back(arg);
            if (!matchComma()) break;
          }
        }
        if (!matchT(Tok::RBrk)) { fail("索引缺 ]"); return nullptr; }
        return c;
      }
      if (cur().t == Tok::LPar || cur().t == Tok::LBrk) {
        Tok::T close = cur().t == Tok::LPar ? Tok::RPar : Tok::RBrk;
        advance();
        auto n = N(Kind::Call); n->name = id;
        if (cur().t != close) {
          while (true) {
            auto arg = parseAdd(); if (!arg) return nullptr;
            if (cur().t == Tok::Op && cur().text == "...") {
              advance();
              auto hi = parseAdd(); if (!hi) return nullptr;
              auto rng = N(Kind::Call); rng->name = "__range__"; rng->ch = {arg, hi};
              n->ch.push_back(rng);
            } else n->ch.push_back(arg);
            if (!matchComma()) break;
          }
        }
        if (cur().t != close) { fail("函数括号不匹配: " + id); return nullptr; }
        advance();
        return n;
      }
      auto n = N(Kind::Var); n->name = id; return n;
    }
    if (t.t == Tok::LPar) {
      advance();
      if (cur().t == Tok::RPar) { advance(); auto n = N(Kind::List); return n; }
      auto first = parseAction(); if (!first) return nullptr;
      if (matchComma()) {
        // 列表 [..] 或点 (a,b)
        auto n = N(Kind::Point); n->ch.push_back(first);
        do {
          n->ch.push_back(parseAction()); if (!n->ch.back()) return nullptr;
        } while (matchComma());
        if (cur().t != Tok::RPar) { fail("括号不匹配"); return nullptr; }
        advance();
        if (n->ch.size() > 3) n->kind = Kind::List;
        return n;
      }
      if (cur().t != Tok::RPar) { fail("括号不匹配"); return nullptr; }
      advance();
      return first;
    }
    if (t.t == Tok::LBrk) {
      if (peek().t == Tok::LBrk) {   // 矩阵字面量 [[a,b],[c,d]]
        advance();
        auto n = N(Kind::Matrix);
        while (cur().t == Tok::LBrk) {
          advance();
          int cols = 0;
          while (true) {
            if (cols >= kMaxMatrixCols || (int)n->ch.size() >= kMaxMatrixElems) { fail("矩阵元素过多"); return nullptr; }
            n->ch.push_back(parseAdd()); if (!n->ch.back()) return nullptr;
            ++cols;
            if (!matchComma()) break;
          }
          if (!matchT(Tok::RBrk)) { fail("矩阵行缺 ]"); return nullptr; }
          if (n->rows == 0) n->cols = cols;
          else if (n->cols != cols) { fail("矩阵行列数不一致"); return nullptr; }
          ++n->rows;
          if (n->rows > kMaxMatrixRows) { fail("矩阵行数过多"); return nullptr; }
          if (!matchComma()) break;
        }
        if (!matchT(Tok::RBrk)) { fail("矩阵缺 ]"); return nullptr; }
        return n;
      }
      advance();
      auto n = N(Kind::List);
      if (cur().t == Tok::RBrk) { advance(); return n; }
      while (true) {
        // 支持 [1...10] / [1,3...11] 省略号
        if ((int)n->ch.size() >= kMaxListItems) { fail("列表元素过多"); return nullptr; }
        auto e = parseAdd(); if (!e) return nullptr;
        n->ch.push_back(e);
        if (cur().t == Tok::Op && cur().text == "...") {
          advance();
          auto stop = parseAdd(); if (!stop) return nullptr;
          n->tag = "range"; n->ch.push_back(stop);
          break;
        }
        if (!matchComma()) break;
      }
      if (cur().t != Tok::RBrk) { fail("列表缺 ]"); return nullptr; }
      advance();
      return n;
    }
    if (t.t == Tok::LBrace) {
      advance();
      auto n = N(Kind::Restrict);
      n->ch.push_back(parseAndOr()); if (!n->ch[0]) return nullptr;
      if (cur().t != Tok::RBrace) { fail("限制缺 }"); return nullptr; }
      advance();
      return n;
    }
    fail("无法解析记号: " + (t.text.empty() ? std::string("结尾") : t.text));
    return nullptr;
  }
};

NodePtr parseLatex(const std::string& latex, std::string* err) {
  if (err) err->clear();
  if (latex.size() > kMaxLatexInput) {
    if (err) *err = "表达式过长 (上限 32768 字符)";
    return nullptr;
  }
  std::string s = preprocessLatex(latex);
  if (s.size() > kMaxLatexInput * 4) {
    if (err) *err = "表达式预处理后过长";
    return nullptr;
  }
  auto ts = tokenize(s, err);
  if (ts.empty()) return nullptr;
  if (ts.size() > kMaxTokens) {
    if (err) *err = "表达式记号过多";
    return nullptr;
  }
  Parser p(ts, err);
  auto root = p.parse();
  if (!root && err && err->empty()) *err = "表达式语法错误";
  return root;
}

static std::string emit(const NodePtr& n, int prec = 0) {
  static thread_local int depth = 0;
  struct Guard { int& d; explicit Guard(int& v) : d(v) { ++d; } ~Guard() { --d; } } guard(depth);
  if (!n || depth > kMaxExprDepth) return "?";
  auto wrap = [&](const std::string& s, int p) { return p < prec ? "(" + s + ")" : s; };
  switch (n->kind) {
    case Kind::Num: {
      char buf[48]; std::snprintf(buf, sizeof(buf), "%.12g", n->num); return buf;
    }
    case Kind::Var: return n->name;
    case Kind::Neg: {
      const std::string r = "-" + emit(n->ch[0], 4);
      return prec > 4 ? "(" + r + ")" : r;   // 整体加括号: (-0.5)! 而非 -(0.5)!
    }
    case Kind::Add: return wrap(emit(n->ch[0], 2) + "+" + emit(n->ch[1], 2), 2);
    case Kind::Sub: return wrap(emit(n->ch[0], 2) + "-" + emit(n->ch[1], 3), 2);
    case Kind::Mul: {
      // 省略乘号: 2x、2sin(x)、2x^{2} 等 (Desmos 风格)
      const bool leftNum = n->ch[0] && n->ch[0]->kind == Kind::Num;
      const Kind rk = n->ch[1] ? n->ch[1]->kind : Kind::Num;
      const bool rightImplicit = (rk == Kind::Var || rk == Kind::Call || rk == Kind::Pow || rk == Kind::Div);
      if (leftNum && rightImplicit) return wrap(emit(n->ch[0], 3) + emit(n->ch[1], 3), 3);
      return wrap(emit(n->ch[0], 3) + "\\cdot " + emit(n->ch[1], 3), 3);
    }
    case Kind::Div: return "\\frac{" + emit(n->ch[0]) + "}{" + emit(n->ch[1]) + "}";
    case Kind::Pow: return wrap(emit(n->ch[0], 5) + "^{" + emit(n->ch[1]) + "}", 5);
    case Kind::Call: {
      if (n->name == "fact" && n->ch.size() == 1) return emit(n->ch[0], 5) + "!";
      if (n->name == "__member__" && !n->ch.empty()) return emit(n->ch[0], 6) + "." + n->tag;
      if (n->name == "__deriv__" && !n->ch.empty()) {
        std::string s = emit(n->ch[0], 6) + "'(";
        for (size_t i = 1; i < n->ch.size(); ++i) { if (i > 1) s += ","; s += emit(n->ch[i]); }
        return s + ")";
      }
      if ((n->name == "pdf" || n->name == "cdf" || n->name == "inversecdf" || n->name == "random") && !n->ch.empty()) {
        const NodePtr& base = n->ch[0];
        const bool distBase = base && base->kind == Kind::Call &&
          (base->name == "normaldist" || base->name == "tdist" || base->name == "chisqdist" ||
           base->name == "uniformdist" || base->name == "binomialdist" || base->name == "poissondist" ||
           base->name == "geodist" || base->name == "discretedist");
        if (distBase) {
          std::string s = emit(base, 6) + "." + n->name + "(";
          for (size_t i = 1; i < n->ch.size(); ++i) { if (i > 1) s += ","; s += emit(n->ch[i]); }
          return s + ")";
        }
      }
      if (n->name == "__get__" && !n->ch.empty()) {
        std::string s = emit(n->ch[0], 6) + "[";
        for (size_t i = 1; i < n->ch.size(); ++i) {
          if (i > 1) s += ",";
          const NodePtr& a = n->ch[i];
          if (a && a->kind == Kind::Call && a->name == "__range__" && a->ch.size() == 2)
            s += emit(a->ch[0]) + "..." + emit(a->ch[1]);
          else s += emit(a);
        }
        return s + "]";
      }
      if (n->name == "sqrt" && n->ch.size() == 1) return "\\sqrt{" + emit(n->ch[0]) + "}";
      static const char* kSlash[] = {"sin","cos","tan","csc","sec","cot","asin","acos","atan","arcsin","arccos","arctan",
        "sinh","cosh","tanh","csch","sech","coth","arsinh","arcosh","artanh","arcsinh","arccosh","arctanh",
        "ln","log","log10","exp","abs","min","max","det","trace","rref","rank","transpose","normalpdf","normalcdf","binomialpmf"};
      bool slash = false;
      for (const char* f : kSlash) if (n->name == f) { slash = true; break; }
      std::string s = (slash ? "\\" : "") + n->name + "(";
      for (size_t i = 0; i < n->ch.size(); ++i) { if (i) s += ","; s += emit(n->ch[i]); }
      return s + ")";
    }
    case Kind::Integral:
      return "\\int_{" + emit(n->lo) + "}^{" + emit(n->hi) + "}" + emit(n->ch[0]) + "\\,d" + (n->boundVar.empty() ? "x" : n->boundVar);
    case Kind::Sum:
      return std::string(n->tag == "prod" ? "\\prod" : "\\sum") + "_{" + n->boundVar + "=" + emit(n->lo) +
             "}^{" + emit(n->hi) + "}" + emit(n->ch[0]);
    case Kind::Diff: return "\\frac{d}{d" + n->boundVar + "}" + emit(n->ch[0]);
    case Kind::With: return emit(n->ch[0]) + "\\text{ with }" + n->boundVar + "=" + emit(n->lo);
    case Kind::List: {
      std::string s = "[";
      for (size_t i = 0; i < n->ch.size(); ++i) { if (i) s += ","; s += emit(n->ch[i]); }
      return s + "]";
    }
    case Kind::Point: {
      std::string s = "(";
      for (size_t i = 0; i < n->ch.size(); ++i) { if (i) s += ","; s += emit(n->ch[i]); }
      return s + ")";
    }
    case Kind::Matrix: {
      std::string s = "\\begin{bmatrix}";
      for (int r = 0; r < n->rows; ++r) {
        for (int c = 0; c < n->cols; ++c) {
          if (c) s += "&";
          s += emit(n->ch[(size_t)r * n->cols + c]);
        }
        if (r + 1 < n->rows) s += "\\\\";
      }
      return s + "\\end{bmatrix}";
    }
    case Kind::Eq: return n->name.empty() ? (emit(n->ch[0]) + "=" + emit(n->ch[1]))
                                          : (n->name + "\\to " + emit(n->ch[0]));
    case Kind::Neq: return emit(n->ch[0]) + "\\neq " + emit(n->ch[1]);
    case Kind::Lt: return emit(n->ch[0]) + "<" + emit(n->ch[1]);
    case Kind::Le: return emit(n->ch[0]) + "\\leq " + emit(n->ch[1]);
    case Kind::Gt: return emit(n->ch[0]) + ">" + emit(n->ch[1]);
    case Kind::Ge: return emit(n->ch[0]) + "\\geq " + emit(n->ch[1]);
    case Kind::And: return emit(n->ch[0]) + "\\text{ and }" + emit(n->ch[1]);
    case Kind::Or: return emit(n->ch[0]) + "\\text{ or }" + emit(n->ch[1]);
    case Kind::Restrict: return n->ch.size() >= 2 ? (emit(n->ch[0]) + "{" + emit(n->ch[1]) + "}") : ("{" + emit(n->ch[0]) + "}");
    case Kind::Piecewise: return "\\begin{cases}" + emit(n->ch[0]) + "\\end{cases}";
    case Kind::Action: {
      std::string s;
      for (size_t i = 0; i < n->ch.size(); ++i) { if (i) s += ","; s += emit(n->ch[i]); }
      return s;
    }
    case Kind::Slider: return n->name + "=" + emit(n->ch[0]);
    case Kind::Def: {
      std::string lhs = n->name;
      if (!n->args.empty()) {
        lhs += "(";
        for (size_t i = 0; i < n->args.size(); ++i) { if (i) lhs += ","; lhs += n->args[i]; }
        lhs += ")";
      }
      return lhs + "=" + emit(n->ch[0]);
    }
  }
  return "?";
}
std::string toLatex(const NodePtr& n) { return emit(n); }


static bool hasKind(const NodePtr& n, Kind k) {
  if (!n) return false;
  if (n->kind == k) return true;
  for (const auto& c : n->ch) if (hasKind(c, k)) return true;
  if (hasKind(n->lo, k) || hasKind(n->hi, k)) return true;
  return false;
}

ExprInfo classify(const NodePtr& root) {
  ExprInfo info;
  if (!root) return info;
  info.hasIntegral = hasKind(root, Kind::Integral);
  info.hasMatrix = hasKind(root, Kind::Matrix);
  switch (root->kind) {
    case Kind::Action: info.kind = PlotKind::Action; info.lhsName = root->ch.empty() ? "" : root->ch[0]->name; return info;
    case Kind::Slider: info.kind = PlotKind::Definition; info.lhsName = root->name; return info;
    case Kind::Matrix: info.kind = PlotKind::Definition; info.lhsName = "matrix"; return info;
    case Kind::Def:
      if (root->name == "y") {
        info.kind = PlotKind::Explicit; info.freeVar = "x"; info.lhsName = "y";
        return info;
      }
      if (root->name == "x") {
        info.kind = PlotKind::Explicit; info.freeVar = "y"; info.lhsName = "x";
        return info;
      }
      info.kind = PlotKind::Definition; info.lhsName = root->name;
      if (root->ch[0] && root->ch[0]->kind == Kind::Call && root->ch[0]->name == root->name &&
          !root->ch[0]->ch.empty() && root->ch[0]->ch[0]->kind == Kind::Var)
        info.freeVar = root->ch[0]->ch[0]->name;
      return info;
    case Kind::Point: info.kind = PlotKind::Point; return info;
    case Kind::Lt: case Kind::Le: case Kind::Gt: case Kind::Ge:
      info.kind = PlotKind::Inequality; return info;
    case Kind::Eq:
      info.kind = PlotKind::Implicit; return info;
    case Kind::And: case Kind::Or: {
      if (hasKind(root, Kind::Lt) || hasKind(root, Kind::Le) || hasKind(root, Kind::Gt) ||
          hasKind(root, Kind::Ge)) { info.kind = PlotKind::Inequality; return info; }
      info.kind = PlotKind::Explicit; info.freeVar = "x"; return info;
    }
    case Kind::Restrict: {
      // y=f(x){...} 或 f(x){...}
      if (root->ch.size() >= 2) {
        auto r = std::make_shared<Node>(); r->kind = Kind::Restrict; r->ch.push_back(root->ch[0]);
        info = classify(r);
      } else info = classify(root->ch[0]);
      return info;
    }
    default:
      info.kind = PlotKind::Explicit;
      info.freeVar = "x";
      return info;
  }
}

} // namespace mt
