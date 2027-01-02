// Desmos离线复刻版 · LaTeX 数学表达式排版渲染器实现
#include "mathrender.h"
#include "latex.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace mt {

namespace {

struct MNode;
using MNodePtr = std::shared_ptr<MNode>;

struct MNode {
  enum Type { Row, Sym, Frac, Sqrt, Script, BigOp, Matrix, Space } type = Row;
  QString text;
  bool italic = false;
  bool upright = false;      // 强制直立 (函数名 / \text)
  bool slash = false;        // 否定斜线 (= -> ≠, ∈ -> ∉; KaTeX 无对应字形)
  double scale = 1.0;
  double spaceEm = 0.25;
  std::vector<MNodePtr> kids;
  std::vector<std::vector<MNodePtr>> rows;
};

struct DepthGuard {
  int& d;
  explicit DepthGuard(int& v) : d(v) { ++d; }
  ~DepthGuard() { --d; }
  bool ok() const { return d <= mt::kMaxExprDepth; }
};

MNodePtr node(MNode::Type t) { auto n = std::make_shared<MNode>(); n->type = t; return n; }
MNodePtr sym(const QString& s, bool italic = false, double scale = 1.0) {
  auto n = node(MNode::Sym); n->text = s; n->italic = italic; n->scale = scale; return n;
}

const QString kFuncNames[] = {
  "sin","cos","tan","sec","csc","cot","arcsin","arccos","arctan","asin","acos","atan",
  "sinh","cosh","tanh","asinh","acosh","atanh","ln","log","log10","exp","abs","sqrt",
  "min","max","det","trace","rref","rank","transpose","floor","ceil","round","sign",
  "fact","mod","pow","root","rows","columns","inverse","length","mean","median","stdev",
  "random","normalpdf","normalcdf","binomialpmf","uniformpdf","uniformcdf",
  "sum","total","prod","sort","join","unique","shuffle","stats","integrate","diff",
  "subst","with","normaldist","uniformdist","binomialdist","poissondist",
  "tdist","chisqdist","geodist","pdf","cdf","inverseCDF","confidence","estimate"
};

bool isFuncName(const QString& s) {
  for (const QString& f : kFuncNames) if (f == s) return true;
  return false;
}

QString greekName(const QString& cmd, bool* italic) {
  static const struct { const char* name; const char* uni; bool it; } tbl[] = {
    {"alpha","α",true},{"beta","β",true},{"gamma","γ",true},{"delta","δ",true},
    {"epsilon","ϵ",true},{"varepsilon","ε",true},{"zeta","ζ",true},{"eta","η",true},
    {"theta","θ",true},{"vartheta","ϑ",true},{"iota","ι",true},{"kappa","κ",true},
    {"lambda","λ",true},{"mu","μ",true},{"nu","ν",true},{"xi","ξ",true},{"pi","π",true},
    {"rho","ρ",true},{"sigma","σ",true},{"tau","τ",true},{"upsilon","υ",true},
    {"phi","ϕ",true},{"varphi","φ",true},{"chi","χ",true},{"psi","ψ",true},{"omega","ω",true},
    {"Gamma","Γ",false},{"Delta","Δ",false},{"Theta","Θ",false},{"Lambda","Λ",false},
    {"Xi","Ξ",false},{"Pi","Π",false},{"Sigma","Σ",false},{"Phi","Φ",false},
    {"Psi","Ψ",false},{"Omega","Ω",false},
  };
  for (const auto& g : tbl) if (cmd == QLatin1String(g.name)) { *italic = g.it; return QString::fromUtf8(g.uni); }
  return QString();
}

// ---------------- KaTeX 字形覆盖表 (避免 Qt 用系统字体混排) ----------------
struct Coverage {
  QString family;
  std::vector<std::pair<quint16, quint16>> ranges;
  bool contains(quint16 cp) const {
    auto it = std::lower_bound(ranges.begin(), ranges.end(), cp,
      [](const std::pair<quint16, quint16>& r, quint16 v) { return r.second < v; });
    return it != ranges.end() && it->first <= cp;
  }
};
static std::vector<Coverage> g_cov;

static quint16 u16(const QByteArray& d, int off) {
  return off + 2 <= d.size() ? qFromBigEndian<quint16>(d.constData() + off) : 0;
}
static quint32 u32(const QByteArray& d, int off) {
  return off + 4 <= d.size() ? qFromBigEndian<quint32>(d.constData() + off) : 0;
}
static void parseCmap(const QByteArray& d, Coverage& cov) {
  const quint16 numTables = u16(d, 4);
  int cmapOff = -1;
  for (int i = 0; i < numTables; ++i) {
    const int rec = 12 + 16 * i;
    if (d.mid(rec, 4) == QByteArray("cmap")) { cmapOff = (int)u32(d, rec + 8); break; }
  }
  if (cmapOff < 0) return;
  const quint16 n = u16(d, cmapOff + 2);
  int sub = -1;
  for (int i = 0; i < n; ++i) {
    const int r = cmapOff + 4 + 8 * i;
    const quint16 pid = u16(d, r), eid = u16(d, r + 2);
    if (pid == 3 && eid == 10) { sub = cmapOff + (int)u32(d, r + 4); break; }
    if (pid == 3 && eid == 1) sub = cmapOff + (int)u32(d, r + 4);
  }
  if (sub < 0) return;
  const quint16 fmt = u16(d, sub);
  quint32 first = 0, last = 0;
  bool open = false;
  auto add = [&](quint32 cp) {
    if (cp > 0xFFFF) return;
    if (open && cp == last + 1) { last = cp; return; }
    if (open) cov.ranges.push_back({(quint16)first, (quint16)last});
    first = last = cp; open = true;
  };
  if (fmt == 4) {
    const int segX2 = u16(d, sub + 6), segs = segX2 / 2;
    const int ends = sub + 14, starts = sub + 16 + segX2;
    const int deltas = sub + 16 + 2 * segX2, roPos = sub + 16 + 3 * segX2;
    for (int i = 0; i < segs; ++i) {
      const quint16 s = u16(d, starts + 2 * i), e = u16(d, ends + 2 * i);
      const qint16 delta = (qint16)u16(d, deltas + 2 * i);
      const quint16 ro = u16(d, roPos + 2 * i);
      for (quint32 cp = s; cp <= e && cp <= 0xFFFF; ++cp) {
        quint16 gid;
        if (ro == 0) gid = (quint16)((cp + delta) & 0xFFFF);
        else {
          const int addr = roPos + 2 * i + ro + (int)(cp - s) * 2;
          gid = u16(d, addr);
          if (gid) gid = (quint16)((gid + delta) & 0xFFFF);
        }
        if (gid) add(cp);
      }
    }
  } else if (fmt == 12) {
    const quint32 ng = u32(d, sub + 12);
    for (quint32 i = 0; i < ng; ++i) {
      const int r = sub + 16 + 12 * (int)i;
      const quint32 s = u32(d, r), e = u32(d, r + 4);
      if (e - s <= 0xFFFF)
        for (quint32 cp = s; cp <= e && cp <= 0xFFFF; ++cp) add(cp);
    }
  }
  if (open) cov.ranges.push_back({(quint16)first, (quint16)last});
}

static const Coverage* coverageOf(const QString& fam) {
  for (const Coverage& c : g_cov) if (c.family == fam) return &c;
  return nullptr;
}

// 按字形选择 KaTeX 字体族, 保证所有数学符号来自同一套 KaTeX 字体
static QFont symFont(const QString& text, double px, bool italic, bool upright) {
  const quint16 cp = text.isEmpty() ? 0 : text[0].unicode();
  const bool useItalic = italic && !upright;
  auto make = [&](const QString& fam, bool it) {
    QFont f(fam);
    f.setStyle(it ? QFont::StyleItalic : QFont::StyleNormal);
    f.setPixelSize(std::max(6, (int)std::lround(px)));
    f.setStyleStrategy(QFont::PreferAntialias);
    f.setHintingPreference(QFont::PreferNoHinting);
    return f;
  };
  if (useItalic) {
    const Coverage* m = coverageOf(QStringLiteral("KaTeX_Math"));
    if (m && m->contains(cp)) return make(QStringLiteral("KaTeX_Math"), true);
  }
  static const char* kFallbackOrder[] = {
    "KaTeX_Main", "KaTeX_AMS", "KaTeX_Size1", "KaTeX_Size2", "KaTeX_Size3", "KaTeX_Size4"
  };
  for (const char* fam : kFallbackOrder) {
    const Coverage* c = coverageOf(QString::fromLatin1(fam));
    if (c && c->contains(cp))
      return make(QString::fromLatin1(fam), useItalic && fam[0] == 'K' && QString(fam) == QStringLiteral("KaTeX_Main"));
  }
  return MathRenderer::mathFont(px, useItalic);
}

// ---------------- LaTeX -> 布局节点 ----------------
class MParser {
public:
  explicit MParser(const QString& src) : s(src) {}
  MNodePtr parse() { return parseSeq(false); }

private:
  QString s;
  int pos = 0;
  int depth_ = 0;

  QChar peek(int k = 0) const { return (pos + k < s.size()) ? s[pos + k] : QChar(); }
  bool eof() const { return pos >= s.size(); }
  void skipSpaces() { while (!eof() && s[pos].isSpace()) ++pos; }

  QString readCommand() {
    if (pos >= s.size()) return QString();
    if (s[pos].isLetter()) {
      int j = pos;
      while (j < s.size() && s[j].isLetter()) ++j;
      const QString cmd = s.mid(pos, j - pos);
      pos = j;
      return cmd;
    }
    return QString(s[pos++]);
  }

  QString readGroupRaw() {
    skipSpaces();
    if (eof()) return QString();
    if (s[pos] != '{') return QString(s[pos++]);
    ++pos;
    int depth = 1;
    const int start = pos;
    while (!eof() && depth > 0) {
      if (s[pos] == '{') ++depth;
      else if (s[pos] == '}') { --depth; if (depth == 0) break; }
      ++pos;
    }
    const QString r = s.mid(start, pos - start);
    if (!eof() && s[pos] == '}') ++pos;
    return r;
  }

  MNodePtr parseGroup() {
    skipSpaces();
    if (eof()) return node(MNode::Row);
    if (s[pos] == '{') {
      ++pos;
      auto r = parseSeq(true);
      if (!eof() && s[pos] == '}') ++pos;
      return r;
    }
    return parseAtom();
  }

  MNodePtr parseSeq(bool stopAtBrace) {
    auto row = node(MNode::Row);
    while (!eof()) {
      if (s[pos] == '}') {
        if (stopAtBrace) break;
        ++pos; row->kids.push_back(sym(QStringLiteral("}"))); continue;
      }
      if (s[pos] == '{') {   // 顶层花括号: 限制条件 { ... } 等, 作为字面量显示
        ++pos; row->kids.push_back(sym(QStringLiteral("{"))); continue;
      }
      if (s[pos] == '\\' && pos + 1 < s.size() && s[pos + 1] == '\\') { pos += 2; continue; }
      if (s[pos] == '&') { ++pos; row->kids.push_back(node(MNode::Row)); continue; }
      auto atom = parseAtomWithScripts();
      if (!atom) break;
      if (atom->type == MNode::Row && atom->kids.size() == 1) row->kids.push_back(atom->kids[0]);
      else row->kids.push_back(atom);
    }
    return row;
  }

  // 解析到 ')' 为止 (不消费) 的序列, 用于 √(...) 内容
  MNodePtr parseSeqParen() {
    auto row = node(MNode::Row);
    while (!eof() && s[pos] != ')') {
      if (s[pos] == '}') { ++pos; row->kids.push_back(sym(QStringLiteral("}"))); continue; }
      if (s[pos] == '{') { ++pos; row->kids.push_back(sym(QStringLiteral("{"))); continue; }
      auto atom = parseAtomWithScripts();
      if (!atom) break;
      if (atom->type == MNode::Row && atom->kids.size() == 1) row->kids.push_back(atom->kids[0]);
      else row->kids.push_back(atom);
    }
    return row;
  }

  MNodePtr parseAtomWithScripts() {
    auto base = parseAtom();
    if (!base) return nullptr;
    MNodePtr sup, sub;
    while (true) {
      skipSpaces();
      if (peek() == '^' || peek() == '_') {
        const QChar c = s[pos++];
        auto arg = parseGroup();
        if (c == '^') sup = arg; else sub = arg;
      } else break;
    }
    if (!sup && !sub) return base;
    auto sc = node(MNode::Script);
    sc->kids = {base, sup ? sup : nullptr, sub ? sub : nullptr};
    return sc;
  }

  MNodePtr parseBigOp(const QString& ch) {
    auto op = node(MNode::BigOp);
    op->text = ch;
    MNodePtr sup, sub;
    while (true) {
      skipSpaces();
      if (peek() == '^' || peek() == '_') {
        const QChar c = s[pos++];
        auto arg = parseGroup();
        if (c == '^') sup = arg; else sub = arg;
      } else break;
    }
    op->kids = {sup ? sup : nullptr, sub ? sub : nullptr};
    return op;
  }

  MNodePtr parseMatrix(const QString& env) {
    const QString endTag = QStringLiteral("\\end{") + env + QLatin1Char('}');
    const int endPos = s.indexOf(endTag, pos);
    const QString body = endPos >= 0 ? s.mid(pos, endPos - pos) : s.mid(pos);
    pos = endPos >= 0 ? endPos + endTag.size() : s.size();
    auto m = node(MNode::Matrix);
    QStringList rawRows = body.split(QStringLiteral("\\\\"));
    for (const QString& rr : rawRows) {
      if (rr.trimmed().isEmpty()) continue;
      QStringList cells = rr.split('&');
      std::vector<MNodePtr> rowNodes;
      for (const QString& c : cells) {
        MParser subp(c);
        rowNodes.push_back(subp.parse());
      }
      m->rows.push_back(rowNodes);
    }
    return m;
  }

  MNodePtr parseAtom() {
    DepthGuard dg(depth_);
    if (!dg.ok()) return nullptr;
    skipSpaces();
    if (eof()) return nullptr;
    const QChar c = s[pos];
    if (c == '{') {
      ++pos;
      auto r = parseSeq(true);
      if (!eof() && s[pos] == '}') ++pos;
      return r;
    }
    if (c == '\\') {
      ++pos;
      const QString cmd = readCommand();
      if (cmd == "frac" || cmd == "dfrac" || cmd == "tfrac") {
        auto num = parseGroup();
        auto den = parseGroup();
        auto f = node(MNode::Frac);
        f->kids = {num, den};
        return f;
      }
      if (cmd == "sqrt") {
        skipSpaces();
        if (peek() == '[') {
          while (!eof() && s[pos] != ']') ++pos;
          if (!eof()) ++pos;
        }
        auto child = parseGroup();
        auto r = node(MNode::Sqrt);
        r->kids = {child};
        return r;
      }
      if (cmd == "text" || cmd == "mathrm" || cmd == "operatorname" || cmd == "mathbf" || cmd == "mathit") {
        const QString raw = readGroupRaw();
        const QString trimmed = raw.trimmed();
        if (trimmed == "and" || trimmed == "or" || trimmed == "with") {
          auto row = node(MNode::Row);
          auto s1 = node(MNode::Space); s1->spaceEm = 0.24; row->kids.push_back(s1);
          row->kids.push_back(sym(trimmed, false));
          auto s2 = node(MNode::Space); s2->spaceEm = 0.24; row->kids.push_back(s2);
          return row;
        }
        auto t = sym(raw, cmd == "mathit");
        t->upright = true;
        return t;
      }
      if (cmd == "begin") {
        const QString env = readGroupRaw().trimmed();
        return parseMatrix(env);
      }
      if (cmd == "end") { readGroupRaw(); return node(MNode::Row); }
      if (cmd == "left" || cmd == "right" || cmd == "big" || cmd == "Big" || cmd == "bigl" || cmd == "bigr" ||
          cmd == "Bigl" || cmd == "Bigr" || cmd == "displaystyle") {
        return node(MNode::Row);
      }
      if (cmd == "int" || cmd == "iint" || cmd == "oint") return parseBigOp(QString::fromUtf8("∫"));
      if (cmd == "sum") return parseBigOp(QString::fromUtf8("∑"));
      if (cmd == "prod") return parseBigOp(QString::fromUtf8("∏"));
      if (cmd == "," || cmd == ";" || cmd == ":" || cmd == "!" || cmd == " ") {
        auto sp = node(MNode::Space); sp->spaceEm = (cmd == ";" ? 0.28 : (cmd == "!" ? -0.10 : 0.17)); return sp;
      }
      if (cmd == "quad") { auto sp = node(MNode::Space); sp->spaceEm = 1.0; return sp; }
      if (cmd == "qquad") { auto sp = node(MNode::Space); sp->spaceEm = 2.0; return sp; }
      bool it = false;
      const QString g = greekName(cmd, &it);
      if (!g.isEmpty()) return sym(g, it);
      static const struct { const char* name; const char* uni; } ops[] = {
        {"cdot","⋅"},{"times","×"},{"div","÷"},{"to","→"},{"rightarrow","→"},{"leftarrow","←"},
        {"Rightarrow","⇒"},{"Leftrightarrow","⇔"},{"le","≤"},{"leq","≤"},{"ge","≥"},{"geq","≥"},
        {"neq","="},{"ne","="},{"notin","∈"},{"approx","≈"},{"equiv","≡"},{"sim","∼"},{"infty","∞"},
        {"pm","±"},{"mp","∓"},{"partial","∂"},{"nabla","∇"},{"in","∈"},{"notin","∉"},
        {"subset","⊂"},{"subseteq","⊆"},{"cup","∪"},{"cap","∩"},{"forall","∀"},{"exists","∃"},
        {"ldots","…"},{"cdots","⋯"},{"dots","…"},{"prime","′"},{"circ","∘"},{"degree","°"},
        {"langle","⟨"},{"rangle","⟩"},{"lvert","|"},{"rvert","|"},{"vert","|"},
        {"{","{"},{"}","}"},{"%","%"},{"#","#"},{"&","&"},{"_","_"},
      };
      for (const auto& o : ops) if (cmd == QLatin1String(o.name)) {
        auto s = sym(QString::fromUtf8(o.uni));
        s->slash = (cmd == "neq" || cmd == "ne" || cmd == "notin");
        return s;
      }
      if (isFuncName(cmd)) {
        auto f = sym(cmd, false);
        f->upright = true;
        return f;
      }
      if (!cmd.isEmpty()) { auto u = sym(cmd, false); u->upright = true; return u; }
      return node(MNode::Row);
    }
    if (c.isDigit() || (c == '.' && peek(1).isDigit())) {
      int j = pos;
      while (j < s.size() && (s[j].isDigit() || s[j] == '.')) ++j;
      const QString num = s.mid(pos, j - pos);
      pos = j;
      return sym(num, false);
    }
    if (c.isLetter()) {
      int j = pos;
      while (j < s.size() && s[j].isLetter()) ++j;
      const QString word = s.mid(pos, j - pos);
      if (isFuncName(word)) {
        pos = j;
        auto f = sym(word, false);
        f->upright = true;
        return f;
      }
      bool gIt = false;
      const QString gUni = greekName(word, &gIt);
      if (!gUni.isEmpty()) { pos = j; return sym(gUni, gIt); }
      pos = j;
      auto row = node(MNode::Row);
      for (const QChar ch : word) row->kids.push_back(sym(QString(ch), true));
      return row;
    }
    if (c == QChar(0x221A)) {   // √: 解析后续 (...) 或单个原子作为根号内容
      ++pos;
      skipSpaces();
      MNodePtr child;
      if (!eof() && s[pos] == '(') {
        ++pos;
        child = parseSeqParen();
        if (!eof() && s[pos] == ')') ++pos;
      } else {
        child = parseAtomWithScripts();
      }
      auto r = node(MNode::Sqrt);
      r->kids = {child ? child : node(MNode::Row)};
      return r;
    }
    ++pos;
    if (c == '-') return sym(QString::fromUtf8("−"), false);
    if (c == '*' || c == QChar(0x00B7) || c == QChar(0x22C5)) return sym(QString::fromUtf8("⋅"), false);
    if (c == '\'') return sym(QString::fromUtf8("′"), false);
    if (c == QChar(0x2260)) { auto s = sym(QStringLiteral("=")); s->slash = true; return s; }
    if (c == QChar(0x2209)) { auto s = sym(QString::fromUtf8("∈")); s->slash = true; return s; }
    static const QString greekChars = QString::fromUtf8("αβγδϵεζηθϑικλμνξπρστυϕφχψω");
    if (greekChars.contains(c)) return sym(QString(c), true);
    return sym(QString(c), false);
  }
};

// ---------------- 布局 ----------------
struct Cmd {
  enum Kind { Text, Line } kind = Text;
  QString text;
  QFont font;
  QPointF pos;
  QPointF p2;
  double width = 1.0;
};

struct Box {
  double w = 0, asc = 0, desc = 0;
  std::vector<Cmd> cmds;
  void shift(double dx, double dy) {
    for (Cmd& c : cmds) { c.pos.rx() += dx; c.pos.ry() += dy; if (c.kind == Cmd::Line) { c.p2.rx() += dx; c.p2.ry() += dy; } }
  }
};

// TeX 原子间距类别
enum AtomClass { AOrd, AOp, ABin, ARel, AOpen, AClose, APunct, AInner };

bool inSet(const QString& s, std::initializer_list<const char*> list) {
  for (const char* t : list) if (s == QLatin1String(t)) return true;
  return false;
}

AtomClass classifyAtom(const MNodePtr& n) {
  if (!n) return AOrd;
  switch (n->type) {
    case MNode::Sym: {
      if (n->upright && isFuncName(n->text)) return AOp;
      if (inSet(n->text, {"=", "<", ">", "≤", "≥", "≠", "≈", "≡", "→", "←", "⇒", "⇔", "∼", "∈", "∉", "⊂", "⊆"})) return ARel;
      if (inSet(n->text, {"+", "−", "±", "∓", "×", "⋅", "÷", "∪", "∩", "∘"})) return ABin;
      if (inSet(n->text, {"(", "[", "{", "⟨"})) return AOpen;
      if (inSet(n->text, {")", "]", "}", "⟩", "!", "′"})) return AClose;
      if (inSet(n->text, {",", ";"})) return APunct;
      return AOrd;
    }
    case MNode::BigOp: return AOp;
    case MNode::Script: return n->kids.empty() ? AOrd : classifyAtom(n->kids[0]);
    case MNode::Space: return AOrd;
    case MNode::Row: return n->kids.size() == 1 ? classifyAtom(n->kids[0]) : AOrd;
    default: return AOrd;
  }
}

double spaceBetween(AtomClass l, AtomClass r, double px) {
  const double em = px;
  if (l == ARel || r == ARel) return 0.2778 * em;
  if (l == ABin || r == ABin) return 0.2222 * em;
  if (l == APunct) return 0.1667 * em;
  if (l == AOp && (r == AOrd || r == AOp || r == AInner)) return 0.1667 * em;
  if (r == AOp && l == AOrd) return 0.1667 * em;
  return 0.0;
}

QFont bigFont(double px, const QString& fam = QStringLiteral("KaTeX_Size2")) {
  QFont f(QFontDatabase().families().contains(fam) ? fam : MathRenderer::mathFamily());
  f.setPixelSize(std::max(6, (int)std::lround(px)));
  f.setStyleStrategy(QFont::PreferAntialias);
  f.setHintingPreference(QFont::PreferNoHinting);
  return f;
}

// 字形 ink 包围盒 (相对基线: top < 0 为上伸, bottom > 0 为下伸)
void inkBounds(const QFont& f, const QString& text, double* top, double* bottom, double* right) {
  const QFontMetricsF fm(f);
  const QRectF r = fm.tightBoundingRect(text);
  if (r.isEmpty()) {
    *top = -fm.ascent(); *bottom = fm.descent(); *right = fm.horizontalAdvance(text);
  } else {
    *top = r.top(); *bottom = r.bottom(); *right = r.right();
  }
}

Box layoutNode(const MNodePtr& n, double px);

Box layoutRow(const MNodePtr& n, double px) {
  Box out;
  const int m = (int)n->kids.size();
  std::vector<AtomClass> cls(m, AOrd);
  for (int i = 0; i < m; ++i) cls[i] = classifyAtom(n->kids[i]);
  for (int i = 0; i < m; ++i) {
    if (cls[i] == ABin) {
      const AtomClass prev = (i == 0) ? AOpen : cls[i - 1];
      if (prev == AOpen || prev == ABin || prev == ARel || prev == APunct || prev == AOp) cls[i] = AOrd;
    }
  }
  double x = 0;
  for (int i = 0; i < m; ++i) {
    const MNodePtr& k = n->kids[i];
    if (!k) continue;
    if (k->type == MNode::Space) {
      Box b = layoutNode(k, px);
      b.shift(x, 0);
      out.asc = std::max(out.asc, b.asc);
      out.desc = std::max(out.desc, b.desc);
      out.cmds.insert(out.cmds.end(), b.cmds.begin(), b.cmds.end());
      x += b.w;
      continue;
    }
    int prevIdx = i - 1;
    while (prevIdx >= 0 && n->kids[prevIdx] && n->kids[prevIdx]->type == MNode::Space) --prevIdx;
    if (prevIdx >= 0) x += spaceBetween(cls[prevIdx], cls[i], px);
    Box b = layoutNode(k, px);
    b.shift(x, 0);
    out.asc = std::max(out.asc, b.asc);
    out.desc = std::max(out.desc, b.desc);
    out.cmds.insert(out.cmds.end(), b.cmds.begin(), b.cmds.end());
    x += b.w;
    if (k->type == MNode::Sym && k->italic) x += px * 0.035;   // 斜体校正间距
  }
  out.w = x;
  if (out.asc <= 0) out.asc = px * 0.75;
  if (out.desc <= 0) out.desc = px * 0.25;
  return out;
}

Box layoutNode(const MNodePtr& n, double px) {
  static thread_local int depth = 0;
  DepthGuard dg(depth);
  if (!n || !dg.ok()) return Box{};
  switch (n->type) {
    case MNode::Row:
      return layoutRow(n, px);
    case MNode::Space: {
      Box b; b.w = std::max(0.0, px * n->spaceEm); b.asc = px * 0.3; b.desc = px * 0.1; return b;
    }
    case MNode::Sym: {
      Box b;
      const QFont f = symFont(n->text, px * n->scale, n->italic, n->upright);
      const QFontMetricsF fm(f);
      b.w = fm.horizontalAdvance(n->text);
      b.asc = fm.ascent();
      b.desc = fm.descent();
      Cmd c; c.kind = Cmd::Text; c.text = n->text; c.font = f; c.pos = QPointF(0, 0);
      b.cmds.push_back(c);
      if (n->slash) {
        // KaTeX 字体无 ≠ / ∉ 字形: 用 '=' / '∈' 叠加否定斜杠, 保持同一字体风格
        Cmd ln; ln.kind = Cmd::Line;
        ln.pos = QPointF(-px * 0.03, px * 0.32);
        ln.p2 = QPointF(b.w + px * 0.05, -px * 0.32);
        ln.width = std::max(1.0, px * 0.050);
        b.cmds.push_back(ln);
        b.w += px * 0.06;
        b.asc = std::max(b.asc, px * 0.34);
        b.desc = std::max(b.desc, px * 0.34);
      }
      return b;
    }
    case MNode::Frac: {
      const double inner = px * 0.90;
      Box num = layoutNode(n->kids[0], inner);
      Box den = layoutNode(n->kids[1], inner);
      const double pad = px * 0.18;
      const double gap = px * 0.14;
      const double axis = px * 0.30;
      const double w = std::max(num.w, den.w) + 2 * pad;
      const double numBase = -axis - gap - num.desc;
      const double denBase = -axis + gap + den.asc;
      Box b;
      b.w = w;
      b.asc = -(numBase - num.asc);
      b.desc = denBase + den.desc;
      num.shift((w - num.w) * 0.5, numBase);
      den.shift((w - den.w) * 0.5, denBase);
      b.cmds.insert(b.cmds.end(), num.cmds.begin(), num.cmds.end());
      b.cmds.insert(b.cmds.end(), den.cmds.begin(), den.cmds.end());
      Cmd bar; bar.kind = Cmd::Line; bar.pos = QPointF(0, -axis); bar.p2 = QPointF(w, -axis);
      bar.width = std::max(1.0, px * 0.055);
      b.cmds.push_back(bar);
      return b;
    }
    case MNode::Sqrt: {
      Box child = layoutNode(n->kids[0], px);
      const double radW = px * 0.62;
      const double topY = -(child.asc + px * 0.14);
      const double w = radW + child.w + px * 0.16;
      Box b;
      b.w = w;
      b.asc = -topY + px * 0.06;
      b.desc = std::max(child.desc, px * 0.12);
      child.shift(radW, 0);
      b.cmds.insert(b.cmds.end(), child.cmds.begin(), child.cmds.end());
      const double t = std::max(1.0, px * 0.055);
      auto addLine = [&](double x1, double y1, double x2, double y2) {
        Cmd c; c.kind = Cmd::Line; c.pos = QPointF(x1, y1); c.p2 = QPointF(x2, y2); c.width = t; b.cmds.push_back(c);
      };
      const double midY = topY * 0.45;
      addLine(0, midY + px * 0.08, radW * 0.18, midY - px * 0.06);
      addLine(radW * 0.18, midY - px * 0.06, radW * 0.48, px * 0.10);
      addLine(radW * 0.48, px * 0.10, radW * 0.86, topY);
      addLine(radW * 0.86, topY, w, topY);
      return b;
    }
    case MNode::Script: {
      Box base = layoutNode(n->kids[0], px);
      const double sp = px * 0.72;
      Box sup, sub;
      if (n->kids[1]) sup = layoutNode(n->kids[1], sp);
      if (n->kids[2]) sub = layoutNode(n->kids[2], sp);
      // MathQuill / Desmos 上下标基线: 上标抬高, 下标略下沉
      const double supBase = n->kids[1] ? -std::max(px * 0.45, base.asc * 0.60) : 0;
      const double subBase = n->kids[2] ? std::max(base.desc * 0.50 + px * 0.06, px * 0.18) : 0;
      const double scriptW = std::max(sup.w, sub.w);
      Box b;
      b.w = base.w + (scriptW > 0 ? scriptW + px * 0.04 : 0);
      b.asc = std::max(base.asc, n->kids[1] ? -(supBase - sup.asc) : 0.0);
      b.desc = std::max(base.desc, n->kids[2] ? (subBase + sub.desc) : 0.0);
      b.cmds.insert(b.cmds.end(), base.cmds.begin(), base.cmds.end());
      if (n->kids[1]) {
        sup.shift(base.w + px * 0.02, supBase);
        b.cmds.insert(b.cmds.end(), sup.cmds.begin(), sup.cmds.end());
      }
      if (n->kids[2]) {
        sub.shift(base.w + px * 0.02, subBase);
        b.cmds.insert(b.cmds.end(), sub.cmds.begin(), sub.cmds.end());
      }
      return b;
    }
    case MNode::BigOp: {
      // Desmos/MathQuill textstyle: ∫ 用 Size1 (约 1.1em), ∑/∏ 用 Size2; 上下限字号 72%
      const bool isInt = (n->text == QString::fromUtf8("∫"));
      const double k = isInt ? (1.0 / 1.15) : 1.0;
      QFont bf = bigFont(px * (isInt ? 1.15 : 1.0), isInt ? QStringLiteral("KaTeX_Size1") : QStringLiteral("KaTeX_Size2"));
      const QFontMetricsF bfm(bf);
      double inkTop = 0, inkBottom = 0, inkRight = 0;
      inkBounds(bf, n->text, &inkTop, &inkBottom, &inkRight);
      inkTop *= k; inkBottom *= k; inkRight *= k;
      const double shiftY = isInt ? -px * 0.20 : 0.0;
      Box symBox;
      symBox.w = bfm.horizontalAdvance(n->text) * k;
      symBox.asc = -(inkTop + shiftY);
      symBox.desc = inkBottom + shiftY;
      {
        Cmd c; c.kind = Cmd::Text; c.text = n->text; c.font = bf; c.pos = QPointF(0, shiftY);
        symBox.cmds.push_back(c);
      }
      Box sup, sub;
      const double sp = px * 0.72;
      if (n->kids[0]) sup = layoutNode(n->kids[0], sp);
      if (n->kids[1]) sub = layoutNode(n->kids[1], sp);
      Box b;
      if (isInt) {
        // ∫ 的上下限垂直对齐在同一列 (MathQuill: .mq-sub { margin-left: -.35em }),
        // 上限位于积分号上钩附近, 下限挂在下钩下方
        const double limX = std::max(symBox.w, inkRight - px * 0.06) + px * 0.02;
        const double limW = std::max(sup.w, sub.w);
        b.w = limX + limW + (limW > 0 ? px * 0.05 : 0);
        const double supBase = -px * 0.52;
        const double subBase = px * 0.38;
        b.asc = std::max(symBox.asc, n->kids[0] ? -(supBase - sup.asc) : 0.0);
        b.desc = std::max(symBox.desc, n->kids[1] ? (subBase + sub.desc) : 0.0);
        b.cmds.insert(b.cmds.end(), symBox.cmds.begin(), symBox.cmds.end());
        if (n->kids[0]) { sup.shift(limX, supBase); b.cmds.insert(b.cmds.end(), sup.cmds.begin(), sup.cmds.end()); }
        if (n->kids[1]) { sub.shift(limX, subBase); b.cmds.insert(b.cmds.end(), sub.cmds.begin(), sub.cmds.end()); }
      } else {
        // ∑/∏: 上下限按 ink 边界居中紧贴符号上下方
        const double w = std::max({symBox.w, inkRight, sup.w, sub.w}) + px * 0.10;
        const double supBase = -symBox.asc - px * 0.04;
        const double subBase = symBox.desc + px * 0.04 + sub.asc;
        b.w = w;
        b.asc = n->kids[0] ? -(supBase - sup.asc) : symBox.asc;
        b.desc = n->kids[1] ? (subBase + sub.desc) : symBox.desc;
        symBox.shift((w - symBox.w) * 0.5, 0);
        b.cmds.insert(b.cmds.end(), symBox.cmds.begin(), symBox.cmds.end());
        if (n->kids[0]) { sup.shift((w - sup.w) * 0.5, supBase); b.cmds.insert(b.cmds.end(), sup.cmds.begin(), sup.cmds.end()); }
        if (n->kids[1]) { sub.shift((w - sub.w) * 0.5, subBase); b.cmds.insert(b.cmds.end(), sub.cmds.begin(), sub.cmds.end()); }
      }
      return b;
    }
    case MNode::Matrix: {
      const double cellPx = px * 0.92;
      const int nr = (int)n->rows.size();
      int nc = 0;
      for (const auto& r : n->rows) nc = std::max(nc, (int)r.size());
      if (nr == 0 || nc == 0) return Box{};
      std::vector<std::vector<Box>> cells(nr, std::vector<Box>(nc));
      std::vector<double> colW(nc, 0), rowAsc(nr, 0), rowDesc(nr, 0);
      for (int i = 0; i < nr; ++i) {
        for (int j = 0; j < (int)n->rows[i].size(); ++j) {
          cells[i][j] = layoutNode(n->rows[i][j], cellPx);
          colW[j] = std::max(colW[j], cells[i][j].w);
          rowAsc[i] = std::max(rowAsc[i], cells[i][j].asc);
          rowDesc[i] = std::max(rowDesc[i], cells[i][j].desc);
        }
      }
      const double colPad = px * 0.50, rowPad = px * 0.20, brW = px * 0.24, brPad = px * 0.10;
      double totalW = 0;
      for (double w : colW) totalW += w;
      totalW += colPad * (nc - 1);
      std::vector<double> colX(nc, 0);
      double cx = 0;
      for (int j = 0; j < nc; ++j) { colX[j] = cx; cx += colW[j] + colPad; }
      std::vector<double> rowBase(nr, 0);
      double totalH = 0;
      for (int i = 0; i < nr; ++i) totalH += rowAsc[i] + rowDesc[i] + (i ? rowPad : 0);
      double curTop = -totalH * 0.5 - px * 0.05;
      for (int i = 0; i < nr; ++i) {
        rowBase[i] = curTop + rowAsc[i];
        curTop += rowAsc[i] + rowDesc[i] + rowPad;
      }
      Box b;
      const double left = brW + brPad;
      b.w = left + totalW + brPad + brW;
      b.asc = std::max(px * 0.8, -curTop + px * 0.10);
      b.desc = std::max(px * 0.3, curTop - rowPad + px * 0.10);
      for (int i = 0; i < nr; ++i)
        for (int j = 0; j < (int)n->rows[i].size(); ++j) {
          Box c = cells[i][j];
          c.shift(left + colX[j] + (colW[j] - c.w) * 0.5, rowBase[i]);
          b.cmds.insert(b.cmds.end(), c.cmds.begin(), c.cmds.end());
        }
      const double t = std::max(1.0, px * 0.055);
      const double top = -b.asc + px * 0.12, bot = b.desc - px * 0.12;
      auto addLine = [&](double x1, double y1, double x2, double y2) {
        Cmd c; c.kind = Cmd::Line; c.pos = QPointF(x1, y1); c.p2 = QPointF(x2, y2); c.width = t; b.cmds.push_back(c);
      };
      addLine(brW, top, 0, top); addLine(0, top, 0, bot); addLine(0, bot, brW, bot);
      const double rx = b.w;
      addLine(rx - brW, top, rx, top); addLine(rx, top, rx, bot); addLine(rx, bot, rx - brW, bot);
      return b;
    }
  }
  return Box{};
}

} // namespace

bool MathRenderer::loadFonts() {
  static int loadedCount = -1;
  if (loadedCount >= 0) return loadedCount > 0;
  loadedCount = 0;
  g_cov.clear();
  const QString dir = QCoreApplication::applicationDirPath() + QStringLiteral("/fonts");
  QDir d(dir);
  if (d.exists()) {
    const QStringList files = d.entryList({QStringLiteral("KaTeX_*.ttf"), QStringLiteral("Lato-*.ttf")}, QDir::Files);
    for (const QString& f : files) {
      const QString path = d.filePath(f);
      const int id = QFontDatabase::addApplicationFont(path);
      if (id < 0) continue;
      ++loadedCount;
      if (!f.startsWith(QStringLiteral("KaTeX_"))) continue;
      const QStringList fams = QFontDatabase::applicationFontFamilies(id);
      if (fams.isEmpty()) continue;
      QFile tf(path);
      if (!tf.open(QIODevice::ReadOnly)) continue;
      Coverage cov;
      cov.family = fams.first();
      parseCmap(tf.readAll(), cov);
      if (!cov.ranges.empty()) g_cov.push_back(std::move(cov));
    }
  }
  return loadedCount > 0;
}

QString MathRenderer::mathFamily() {
  static QString cached;
  if (!cached.isEmpty()) return cached;
  const QStringList fams = QFontDatabase().families();
  const QStringList prefer = {
    QStringLiteral("KaTeX_Main"), QStringLiteral("DejaVu Math TeX Gyre"),
    QStringLiteral("Cambria Math"), QStringLiteral("STIX Two Math"),
    QStringLiteral("Latin Modern Math"), QStringLiteral("Cambria"), QStringLiteral("Times New Roman")
  };
  for (const QString& f : prefer) if (fams.contains(f)) { cached = f; return cached; }
  cached = QStringLiteral("Times New Roman");
  return cached;
}

QFont MathRenderer::mathFont(double px, bool italic) {
  static const bool katex = QFontDatabase().families().contains(QStringLiteral("KaTeX_Main")) &&
                            QFontDatabase().families().contains(QStringLiteral("KaTeX_Math"));
  QFont f;
  if (katex) {
    f = QFont(italic ? QStringLiteral("KaTeX_Math") : QStringLiteral("KaTeX_Main"));
    f.setStyle(italic ? QFont::StyleItalic : QFont::StyleNormal);
  } else {
    f = QFont(mathFamily());
    if (italic) f.setItalic(true);
  }
  f.setPixelSize(std::max(6, (int)std::lround(px)));
  f.setStyleStrategy(QFont::PreferAntialias);
  f.setHintingPreference(QFont::PreferNoHinting);
  return f;
}

QSizeF MathRenderer::measure(const QString& latex, double px, double* ascent) {
  MParser p(latex);
  MNodePtr root = p.parse();
  Box b = layoutNode(root, px);
  if (ascent) *ascent = b.asc;
  return QSizeF(b.w, b.asc + b.desc);
}

static void paintBox(QPainter& p, const Box& b, const QPointF& origin, const QColor& color) {
  for (const Cmd& c : b.cmds) {
    if (c.kind == Cmd::Text) {
      p.setFont(c.font);
      p.setPen(color);
      p.drawText(origin + c.pos, c.text);
    } else {
      QPen pen(color, c.width, Qt::SolidLine, Qt::FlatCap);
      p.setPen(pen);
      p.drawLine(origin + c.pos, origin + c.p2);
    }
  }
}

void MathRenderer::draw(QPainter& p, const QPointF& baselineLeft, const QString& latex,
                        const QColor& color, double px) {
  MParser parser(latex);
  MNodePtr root = parser.parse();
  Box b = layoutNode(root, px);
  paintBox(p, b, baselineLeft, color);
}

void MathRenderer::drawFitted(QPainter& p, const QRectF& rect, const QString& latex,
                              const QColor& color, double px) {
  MParser parser(latex);
  MNodePtr root = parser.parse();
  Box b = layoutNode(root, px);
  if (b.w <= 0) return;
  const double totalH = b.asc + b.desc;
  double scale = 1.0;
  if (b.w > rect.width()) scale = std::min(scale, rect.width() / b.w);
  if (totalH > rect.height()) scale = std::min(scale, rect.height() / totalH);
  p.save();
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setRenderHint(QPainter::TextAntialiasing, true);
  const double y0 = rect.top() + (rect.height() - totalH * scale) * 0.5 + b.asc * scale;
  p.translate(rect.left(), y0);
  p.scale(scale, scale);
  paintBox(p, b, QPointF(0, 0), color);
  p.restore();
}

} // namespace mt
