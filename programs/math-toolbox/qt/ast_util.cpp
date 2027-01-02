// Desmos离线复刻版 · AST 变换实现
#include "ast_util.h"
#include <set>

namespace mt {

static NodePtr N(Kind k) { auto n = std::make_shared<Node>(); n->kind = k; return n; }

NodePtr cloneNode(const NodePtr& n) {
  if (!n) return nullptr;
  auto c = std::make_shared<Node>();
  c->kind = n->kind; c->num = n->num; c->name = n->name; c->boundVar = n->boundVar;
  c->rows = n->rows; c->cols = n->cols; c->tag = n->tag; c->args = n->args;
  c->ch.reserve(n->ch.size());
  for (const auto& x : n->ch) c->ch.push_back(cloneNode(x));
  c->lo = cloneNode(n->lo);
  c->hi = cloneNode(n->hi);
  return c;
}

static NodePtr substImpl(const NodePtr& n, const std::string& var, const NodePtr& val) {
  if (!n) return nullptr;
  // 被绑定变量遮蔽: 不替换子体内该变量
  if (n->kind == Kind::Integral || n->kind == Kind::Sum || n->kind == Kind::Prod) {
    auto c = cloneNode(n);
    c->lo = substImpl(n->lo, var, val);
    c->hi = substImpl(n->hi, var, val);
    if (n->boundVar != var) c->ch[0] = substImpl(n->ch[0], var, val);
    return c;
  }
  if (n->kind == Kind::With) {
    auto c = cloneNode(n);
    c->lo = substImpl(n->lo, var, val);
    if (n->boundVar != var) c->ch[0] = substImpl(n->ch[0], var, val);
    return c;
  }
  if (n->kind == Kind::Var && n->name == var) return cloneNode(val);
  auto c = cloneNode(n);
  for (auto& x : c->ch) x = substImpl(x, var, val);
  return c;
}

NodePtr substitute(const NodePtr& n, const std::string& var, const NodePtr& val) {
  return substImpl(n, var, val);
}

static NodePtr expandImpl(const NodePtr& n, const std::map<std::string, NodePtr>& funcs, int depth) {
  if (!n || depth > 24) return n;
  // with 代换: base with var=val -> base[var:=val]
  if (n->kind == Kind::With) {
    auto base = expandImpl(n->ch[0], funcs, depth + 1);
    auto val = expandImpl(n->lo, funcs, depth + 1);
    return expandImpl(substitute(base, n->boundVar, val), funcs, depth + 1);
  }
  if (n->kind == Kind::Call && n->name == "__deriv__" && n->ch.size() >= 2 && n->ch[0] && n->ch[0]->kind == Kind::Var) {
    auto it = funcs.find(n->ch[0]->name);
    if (it != funcs.end() && it->second) {
      const NodePtr& def = it->second;
      if (def->args.size() == n->ch.size() - 1 && !def->args.empty()) {
        NodePtr body = cloneNode(def->ch[0]);
        // 先替换额外形参 (i>=1), 保留独立变量 v = args[0]
        for (size_t i = 1; i < def->args.size(); ++i)
          body = substitute(body, def->args[i], expandImpl(n->ch[i + 1], funcs, depth + 1));
        const std::string v = def->args[0];
        const NodePtr arg0 = expandImpl(n->ch[1], funcs, depth + 1);
        const double h = 1e-5;
        auto mkNum = [](double x) { auto q = std::make_shared<Node>(); q->kind = Kind::Num; q->num = x; return q; };
        auto shift = [&](double dv) {
          auto a = std::make_shared<Node>(); a->kind = Kind::Add;
          a->ch = {cloneNode(arg0), mkNum(dv)};
          return substitute(body, v, a);
        };
        auto sub = std::make_shared<Node>(); sub->kind = Kind::Sub; sub->ch = {shift(h), shift(-h)};
        auto div = std::make_shared<Node>(); div->kind = Kind::Div; div->ch = {sub, mkNum(2.0 * h)};
        return expandImpl(div, funcs, depth + 1);
      }
    }
    return n;
  }
  if (n->kind == Kind::Call) {
    auto it = funcs.find(n->name);
    if (it != funcs.end() && it->second) {
      const NodePtr& def = it->second;   // Def 节点: args + ch[0]
      std::vector<NodePtr> args;
      for (const auto& a : n->ch) args.push_back(expandImpl(a, funcs, depth + 1));
      if (args.size() == def->args.size()) {
        NodePtr body = cloneNode(def->ch[0]);
        for (size_t i = 0; i < args.size(); ++i)
          if (!def->args[i].empty()) body = substitute(body, def->args[i], args[i]);
        return expandImpl(body, funcs, depth + 1);
      }
    }
  }
  auto c = cloneNode(n);
  for (auto& x : c->ch) x = expandImpl(x, funcs, depth + 1);
  if (c->lo) c->lo = expandImpl(c->lo, funcs, depth + 1);
  if (c->hi) c->hi = expandImpl(c->hi, funcs, depth + 1);
  return c;
}

NodePtr expandDefs(const NodePtr& n, const std::map<std::string, NodePtr>& funcs, int depth) {
  return expandImpl(n, funcs, depth);
}

NodePtr eqToZero(const NodePtr& eq) {
  if (!eq || eq->kind != Kind::Eq || eq->ch.size() < 2) return eq;
  auto sub = N(Kind::Sub);
  sub->ch = {eq->ch[0], eq->ch[1]};
  return sub;
}

static std::string textImpl(const NodePtr& n, int prec) {
  if (!n) return "?";
  auto par = [&](const std::string& s, int p) { return p < prec ? "(" + s + ")" : s; };
  switch (n->kind) {
    case Kind::Num: { char b[48]; std::snprintf(b, sizeof(b), "%.12g", n->num); return b; }
    case Kind::Var: return n->name;
    case Kind::Neg: return "-" + par(textImpl(n->ch[0], 4), 4);
    case Kind::Add: return par(textImpl(n->ch[0], 2) + "+" + textImpl(n->ch[1], 2), 2);
    case Kind::Sub: return par(textImpl(n->ch[0], 2) + "-" + textImpl(n->ch[1], 3), 2);
    case Kind::Mul: return par(textImpl(n->ch[0], 3) + "*" + textImpl(n->ch[1], 3), 3);
    case Kind::Div: return par(textImpl(n->ch[0], 4) + "/" + textImpl(n->ch[1], 5), 4);
    case Kind::Pow: return par(textImpl(n->ch[0], 5) + "^" + textImpl(n->ch[1], 6), 5);
    case Kind::Call: {
      std::string s = n->name + "(";
      for (size_t i = 0; i < n->ch.size(); ++i) { if (i) s += ","; s += textImpl(n->ch[i], 0); }
      return s + ")";
    }
    case Kind::Eq: return textImpl(n->ch[0], 0) + "=" + textImpl(n->ch[1], 0);
    case Kind::Lt: return textImpl(n->ch[0], 0) + "<" + textImpl(n->ch[1], 0);
    case Kind::Le: return textImpl(n->ch[0], 0) + "<=" + textImpl(n->ch[1], 0);
    case Kind::Gt: return textImpl(n->ch[0], 0) + ">" + textImpl(n->ch[1], 0);
    case Kind::Ge: return textImpl(n->ch[0], 0) + ">=" + textImpl(n->ch[1], 0);
    case Kind::And: return textImpl(n->ch[0], 0) + " and " + textImpl(n->ch[1], 0);
    case Kind::Or: return textImpl(n->ch[0], 0) + " or " + textImpl(n->ch[1], 0);
    case Kind::List: {
      std::string s = "[";
      for (size_t i = 0; i < n->ch.size(); ++i) { if (i) s += ","; s += textImpl(n->ch[i], 0); }
      return s + "]";
    }
    default: return toLatex(n);
  }
}

std::string nodeToText(const NodePtr& n) { return textImpl(n, 0); }

} // namespace mt
