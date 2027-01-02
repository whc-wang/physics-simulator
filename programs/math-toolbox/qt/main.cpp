// Desmos离线复刻版 · Qt5 主界面 (Desmos 风格表达式列表 + LaTeX 存储 + 双引擎绘图)
#include "engine.h"
#include "plot.h"
#include "ast_util.h"
#include "matrix.h"
#include "value.h"
#include "mathrender.h"
#include "ps_safe.h"

#include <QApplication>
#include <QMainWindow>
#include <QWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QLineEdit>
#include <QPushButton>
#include <QToolButton>
#include <QLabel>
#include <QCheckBox>
#include <QSlider>
#include <QComboBox>
#include <QColorDialog>
#include <QFileDialog>
#include <QMessageBox>
#include <QPainter>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QTimer>
#include <QMenu>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QFile>
#include <QFrame>
#include <QFontDatabase>
#include <QGridLayout>
#include <QKeyEvent>
#include <QFocusEvent>
#include <QPointer>
#include <QStatusBar>
#include <QApplication>
#include <QClipboard>
#include <chrono>
#include <cmath>
#include <map>
#include <set>
#include <functional>
#include <cstring>
#include <cstdio>
#include <thread>
#include <cstdlib>
#ifdef _OPENMP
#include <omp.h>
#endif

// 存档/表达式输入规模限制 (防止超大文件或超长输入耗尽内存)
static constexpr qint64 kMaxMtbFileBytes = 16LL * 1024 * 1024;
static constexpr int kMaxMtbExprs = 2000;
static constexpr int kMaxLatexChars = 32768;

// ---------------- LaTeX -> 富文本 (表达式列表显示) ----------------
static QString latexArg(const QString& s, int& i);
static QString escHtml(const QString& t) {
  QString r = t;
  r.replace("&", "&amp;");
  r.replace("<", "&lt;");
  r.replace(">", "&gt;");
  return r;
}

static QString latexSeq(const QString& s, int& i) {
  QString out;
  while (i < s.size()) {
    const QChar c = s[i];
    if (c == '}') break;
    if (c == '\\') {
      int j = i + 1;
      while (j < s.size() && s[j].isLetter()) ++j;
      const QString cmd = s.mid(i + 1, j - i - 1);
      i = j;
      if (cmd == "frac") { const QString a = latexArg(s, i), b = latexArg(s, i); out += "(" + a + ")/(" + b + ")"; }
      else if (cmd == "sqrt") { out += "√(" + latexArg(s, i) + ")"; }
      else if (cmd == "int") out += "∫";
      else if (cmd == "sum") out += "∑";
      else if (cmd == "prod") out += "∏";
      else if (cmd == "to") out += " → ";
      else if (cmd == "cdot") out += "⋅";
      else if (cmd == "times") out += "×";
      else if (cmd == "le" || cmd == "leq") out += "≤";
      else if (cmd == "ge" || cmd == "geq") out += "≥";
      else if (cmd == "neq") out += "≠";
      else if (cmd == "pi") out += "π";
      else if (cmd == "theta") out += "θ";
      else if (cmd == "alpha") out += "α";
      else if (cmd == "beta") out += "β";
      else if (cmd == "tau") out += "τ";
      else if (cmd == "infty") out += "∞";
      else if (cmd == "left" || cmd == "right") { /* skip */ }
      else if (cmd == "text") out += latexArg(s, i);
      else if (cmd == "begin") {
        const QString env = latexArg(s, i);
        // 收集到 \end{env}
        const int endPos = s.indexOf("\\end{" + env + "}", i);
        const QString body = endPos >= 0 ? s.mid(i, endPos - i) : s.mid(i);
        i = endPos >= 0 ? endPos + 6 + env.size() : s.size();
        QString b = body;
        b.replace("&", "  ");
        b.replace("\\\\", "; ");
        b.replace("\\", "");
        out += (env == "bmatrix" || env == "pmatrix") ? ("[" + b + "]") : b;
      }
      else if (cmd == "end") { latexArg(s, i); }
      else if (cmd == "," || cmd == ";" || cmd == " " || cmd == "!") out += " ";
      else if (cmd == "sin" || cmd == "cos" || cmd == "tan" || cmd == "ln" || cmd == "log" ||
               cmd == "exp" || cmd == "abs" || cmd == "min" || cmd == "max") out += cmd;
      else if (!cmd.isEmpty()) out += escHtml(cmd);
      continue;
    }
    if (c == '^' || c == '_') {
      ++i;
      QString a;
      if (i < s.size() && s[i] == '{') { ++i; a = latexSeq(s, i); if (i < s.size() && s[i] == '}') ++i; }
      else if (i < s.size()) { a = latexArg(s, i); }
      out += (c == '^') ? ("<sup>" + a + "</sup>") : ("<sub>" + a + "</sub>");
      continue;
    }
    if (c == '{') { ++i; out += latexSeq(s, i); if (i < s.size() && s[i] == '}') ++i; continue; }
    if (c == '&') { out += "  "; ++i; continue; }
    out += escHtml(QString(c));
    ++i;
  }
  return out;
}

static QString latexArg(const QString& s, int& i) {
  while (i < s.size() && s[i] == ' ') ++i;
  if (i >= s.size()) return QString();
  if (s[i] == '{') { ++i; QString r = latexSeq(s, i); if (i < s.size() && s[i] == '}') ++i; return r; }
  if (s[i] == '\\') {
    int j = i + 1;
    while (j < s.size() && s[j].isLetter()) ++j;
    const QString cmd = s.mid(i + 1, j - i - 1);
    i = j;
    if (cmd == "frac") { QString a = latexArg(s, i), b = latexArg(s, i); return "(" + a + ")/(" + b + ")"; }
    if (cmd == "sqrt") return "√(" + latexArg(s, i) + ")";
    if (cmd == "pi") return "π";
    if (cmd == "theta") return "θ";
    return cmd;
  }
  return escHtml(QString(s[i++]));
}

static QString latexToHtml(const QString& s) {
  int i = 0;
  QString r = latexSeq(s, i);
  r.replace("\\", "");
  return r;
}

static bool containsVar(const mt::NodePtr& n, const std::string& var) {
  if (!n) return false;
  if (n->kind == mt::Kind::Var && n->name == var) return true;
  for (const auto& c : n->ch) if (containsVar(c, var)) return true;
  if (containsVar(n->lo, var) || containsVar(n->hi, var)) return true;
  return false;
}

// 点击表达式列表空白处: 自动新建空表达式并聚焦 (Desmos 无独立输入框机制)
class RowsHost : public QWidget {
public:
  explicit RowsHost(QWidget* parent = nullptr) : QWidget(parent) {}
  std::function<void()> onClickBlank;
protected:
  void mousePressEvent(QMouseEvent* e) override {
    if (e->button() == Qt::LeftButton && onClickBlank) onClickBlank();
    QWidget::mousePressEvent(e);
  }
};

// ---------------- LaTeX 数学表达式控件 ----------------
class MathLabel : public QWidget {
public:
  explicit MathLabel(QWidget* parent = nullptr) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAttribute(Qt::WA_TranslucentBackground);
    setCursor(Qt::IBeamCursor);
  }
  std::function<void()> onClick;
  void setLatex(const QString& s, const QColor& c, double px = 20.0) {
    latex_ = s;
    color_ = c;
    px_ = px;
    double asc = 0;
    const QSizeF sz = mt::MathRenderer::measure(s, px_, &asc);
    const int h = std::max(30, (int)std::ceil(sz.height()) + 8);
    if (height() != h) setFixedHeight(h);
    update();
  }
  QSize sizeHint() const override {
    double asc = 0;
    const QSizeF sz = mt::MathRenderer::measure(latex_, px_, &asc);
    return QSize((int)std::ceil(sz.width()) + 6, std::max(30, (int)std::ceil(sz.height()) + 8));
  }
protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    mt::MathRenderer::drawFitted(p, QRectF(rect()).adjusted(0, 3, -4, -3), latex_, color_, px_);
  }
  void mousePressEvent(QMouseEvent* e) override {
    if (e->button() == Qt::LeftButton && onClick) onClick();
    QWidget::mousePressEvent(e);
  }
private:
  QString latex_;
  QColor color_;
  double px_ = 20.0;
};

// WYSIWYG 数学输入框: 输入时即用 LaTeX 排版渲染 (Desmos 风格), 支持智能符号转换/模板/选区
class MathEdit : public QWidget {
public:
  explicit MathEdit(QWidget* parent = nullptr) : QWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::IBeamCursor);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setFixedHeight(40);
  }
  std::function<void()> onEnter, onEsc, onBlur, onFocus, onChanged, onBackspaceEmpty;
  QString placeholder;
  bool smart = true;
  bool flat = false;   // 行内编辑: 无输入框边框, 与 Desmos 一致
  double px = 19.0;

  QString text() const { return text_; }
  void setText(const QString& t) { text_ = t; caret_ = (int)text_.size(); anchor_ = -1; scrollX_ = 0; update(); }
  void clear() { setText(QString()); if (onChanged) onChanged(); }
  int cursorPosition() const { return caret_; }
  void setCursorPosition(int p) { caret_ = qBound(0, p, (int)text_.size()); anchor_ = -1; update(); }
  void selectRange(int a, int b) { anchor_ = qBound(0, a, (int)text_.size()); caret_ = qBound(0, b, (int)text_.size()); update(); }
  void setPlaceholder(const QString& s) { placeholder = s; update(); }

  // 屏幕键盘插入: 支持模板 (积分/分式/函数括号) 与选区
  void insert(const QString& ins) {
    if (ins.isEmpty()) return;
    int selA = -1, selB = -1, caretAfter = -1;
    QString t = ins;
    if (t == QStringLiteral("__INT__")) {
      t = QStringLiteral("\\int_{0}^{1} x\\,dx");
      const int ix = t.indexOf(QStringLiteral("x\\,dx"));
      selA = ix; selB = ix + 1;
    } else if (t.endsWith(QLatin1Char('('))) {
      t += QLatin1Char(')');
      caretAfter = -1;   // 插入后光标在 ')' 前
    } else if (t.contains(QStringLiteral("{}"))) {
      caretAfter = -2;   // 光标在第一个 '{}' 内
    }
    if (hasSel()) deleteSelectionRaw();
    const int base = caret_;
    text_.insert(base, t);
    if (selA >= 0) {
      anchor_ = base + selA; caret_ = base + selB;
    } else if (caretAfter == -1 && ins.endsWith(QLatin1Char('('))) {
      caret_ = base + t.size() - 1; anchor_ = -1;
    } else if (caretAfter == -2) {
      caret_ = base + t.indexOf(QStringLiteral("{}")) + 1; anchor_ = -1;
    } else {
      caret_ = base + t.size(); anchor_ = -1;
    }
    afterEdit();
  }
  void backspace() {
    if (hasSel()) { deleteSelectionRaw(); afterEdit(); return; }
    if (caret_ == 0 && text_.isEmpty()) {
      if (onBackspaceEmpty) onBackspaceEmpty();
      return;
    }
    if (caret_ > 0) { text_.remove(caret_ - 1, 1); --caret_; }
    afterEdit();
  }

protected:
  void keyPressEvent(QKeyEvent* e) override {
    const bool shift = e->modifiers() & Qt::ShiftModifier;
    const bool ctrl = e->modifiers() & Qt::ControlModifier;
    const int key = e->key();
    if (key == Qt::Key_Return || key == Qt::Key_Enter) { if (onEnter) onEnter(); return; }
    if (key == Qt::Key_Escape) { if (onEsc) onEsc(); return; }
    if (ctrl && key == Qt::Key_A) { anchor_ = 0; caret_ = (int)text_.size(); update(); return; }
    if (ctrl && key == Qt::Key_V) {
      const QString clip = QApplication::clipboard()->text();
      if (!clip.isEmpty()) { replaceSelection(clip); if (smart) smartConvert(); afterEdit(); }
      return;
    }
    if (key == Qt::Key_Backspace) { backspace(); return; }
    if (key == Qt::Key_Delete) {
      if (hasSel()) deleteSelectionRaw();
      else if (caret_ < text_.size()) text_.remove(caret_, 1);
      afterEdit(); return;
    }
    if (key == Qt::Key_Left) {
      if (shift) { if (anchor_ < 0) anchor_ = caret_; caret_ = qMax(0, caret_ - 1); }
      else { if (hasSel()) caret_ = qMin(anchor_, caret_); else caret_ = qMax(0, caret_ - 1); anchor_ = -1; }
      ensureVisible(); update(); return;
    }
    if (key == Qt::Key_Right) {
      if (shift) { if (anchor_ < 0) anchor_ = caret_; caret_ = qMin((int)text_.size(), caret_ + 1); }
      else { if (hasSel()) caret_ = qMax(anchor_, caret_); else caret_ = qMin((int)text_.size(), caret_ + 1); anchor_ = -1; }
      ensureVisible(); update(); return;
    }
    if (key == Qt::Key_Home) { if (shift) { if (anchor_ < 0) anchor_ = caret_; } else anchor_ = -1; caret_ = 0; ensureVisible(); update(); return; }
    if (key == Qt::Key_End) { if (shift) { if (anchor_ < 0) anchor_ = caret_; } else anchor_ = -1; caret_ = (int)text_.size(); ensureVisible(); update(); return; }
    const QString t = e->text();
    if (!t.isEmpty()) {
      const QChar c0 = t[0];
      if (c0.unicode() >= 32 && c0.unicode() != 127) {
        replaceSelection(t);
        if (smart) smartConvert();
        afterEdit();
        return;
      }
    }
    QWidget::keyPressEvent(e);
  }
  void mousePressEvent(QMouseEvent* e) override {
    setFocus();
    const double padX = flat ? 2.0 : 8.0;
    const double clickX = e->localPos().x() + scrollX_ - padX;
    int best = 0;
    double bestDist = 1e18;
    for (int i = 0; i <= (int)text_.size(); ++i) {
      const double w = mt::MathRenderer::measure(text_.left(i), px).width();
      const double d = std::fabs(w - clickX);
      if (d < bestDist) { bestDist = d; best = i; }
    }
    caret_ = best; anchor_ = -1;
    ensureVisible(); update();
  }
  void focusInEvent(QFocusEvent* e) override { QWidget::focusInEvent(e); if (onFocus) onFocus(); update(); }
  void focusOutEvent(QFocusEvent* e) override { QWidget::focusOutEvent(e); if (onBlur) onBlur(); update(); }
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    if (!flat) {
      const QColor border = hasFocus() ? QColor("#2d70b3") : QColor("#c3cad4");
      p.setPen(QPen(border, hasFocus() ? 1.6 : 1.0));
      p.setBrush(QColor("#ffffff"));
      p.drawRoundedRect(QRectF(rect()).adjusted(0.8, 0.8, -0.8, -0.8), 6, 6);
    }
    const double padX = flat ? 2.0 : 8.0;
    if (text_.isEmpty()) {
      if (!placeholder.isEmpty()) {
        p.setPen(QColor("#9ca3af"));
        p.setFont(font());
        p.drawText(rect().adjusted((int)padX, 0, -(int)padX, 0), Qt::AlignVCenter | Qt::AlignLeft, placeholder);
      }
      if (hasFocus()) {
        p.setPen(QPen(QColor("#1f2937"), 1.6));
        p.drawLine(QPointF(padX + 1, 6), QPointF(padX + 1, height() - 6));
      }
      return;
    }
    double asc = 0;
    const QSizeF sz = mt::MathRenderer::measure(text_, px, &asc);
    const double totalH = std::max(18.0, sz.height());
    const double top = (height() - totalH) * 0.5;
    const double baseline = top + asc;
    p.save();
    p.setClipRect(rect().adjusted(1, 1, -1, -1));
    if (hasSel()) {
      const int a = qMin(anchor_, caret_), b = qMax(anchor_, caret_);
      const double xa = mt::MathRenderer::measure(text_.left(a), px).width();
      const double xb = mt::MathRenderer::measure(text_.left(b), px).width();
      p.fillRect(QRectF(padX - scrollX_ + xa, top + 2, std::max(2.0, xb - xa), totalH - 4), QColor(45, 112, 179, 60));
    }
    mt::MathRenderer::draw(p, QPointF(padX - scrollX_, baseline), text_, QColor("#111827"), px);
    if (hasFocus()) {
      const double cx = mt::MathRenderer::measure(text_.left(caret_), px).width();
      p.setPen(QPen(QColor("#1f2937"), 1.6));
      p.drawLine(QPointF(padX - scrollX_ + cx, top + 3), QPointF(padX - scrollX_ + cx, top + totalH - 2));
    }
    p.restore();
  }

private:
  QString text_;
  int caret_ = 0;
  int anchor_ = -1;
  double scrollX_ = 0.0;

  bool hasSel() const { return anchor_ >= 0 && anchor_ != caret_; }
  void deleteSelectionRaw() {
    if (!hasSel()) return;
    const int a = qMin(anchor_, caret_), b = qMax(anchor_, caret_);
    text_.remove(a, b - a);
    caret_ = a; anchor_ = -1;
  }
  void replaceSelection(const QString& t) {
    if (hasSel()) deleteSelectionRaw();
    text_.insert(caret_, t);
    caret_ += t.size();
    anchor_ = -1;
  }
  void afterEdit() { ensureVisible(); update(); if (onChanged) onChanged(); }
  void ensureVisible() {
    const double w = mt::MathRenderer::measure(text_.left(caret_), px).width();
    const double viewW = std::max(40.0, width() - (flat ? 8.0 : 20.0));
    if (w - scrollX_ > viewW - 10.0) scrollX_ = w - viewW + 10.0;
    if (w - scrollX_ < 10.0) scrollX_ = std::max(0.0, w - 10.0);
  }
  // 智能排版转换 (与 Desmos 键盘输入一致)
  void smartConvert() {
    auto replaceAll = [&](const QString& from, const QString& to) {
      int idx = 0;
      while ((idx = text_.indexOf(from, idx)) >= 0) {
        if (idx > 0 && text_[idx - 1] == QLatin1Char('\\')) { idx += from.size(); continue; }
        text_.replace(idx, from.size(), to);
        if (idx < caret_) caret_ += to.size() - from.size();
        idx += to.size();
      }
    };
    replaceAll(QStringLiteral(">="), QStringLiteral("≥"));
    replaceAll(QStringLiteral("<="), QStringLiteral("≤"));
    replaceAll(QStringLiteral("!="), QStringLiteral("≠"));
    replaceAll(QStringLiteral("->"), QStringLiteral("→"));
    replaceAll(QStringLiteral("*"), QStringLiteral("⋅"));
    replaceAll(QStringLiteral("sqrt("), QStringLiteral("√("));
    struct W { const char* ascii; const char* uni; };
    static const W words[] = {{"theta","θ"},{"alpha","α"},{"beta","β"},{"tau","τ"},{"pi","π"},{"inf","∞"}};
    for (const W& w : words) {
      const QString a = QString::fromLatin1(w.ascii);
      int idx = 0;
      while ((idx = text_.indexOf(a, idx)) >= 0) {
        const bool leftOk = (idx == 0) || !(text_[idx - 1].isLetter() || text_[idx - 1] == QLatin1Char('\\'));
        const int end = idx + a.size();
        const bool rightOk = (end >= text_.size()) || !text_[end].isLetter();
        if (!leftOk || !rightOk) { idx = end; continue; }
        const QString u = QString::fromUtf8(w.uni);
        text_.replace(idx, a.size(), u);
        if (idx < caret_) caret_ += u.size() - a.size();
        idx += u.size();
      }
    }
    // 输入 int 自动生成定积分模板并选中被积函数 x
    if (text_.endsWith(QStringLiteral("int")) && caret_ == text_.size()) {
      const int p = (int)text_.size() - 3;
      const bool leftOk = (p == 0) || !(text_[p - 1].isLetter() || text_[p - 1] == QLatin1Char('\\'));
      if (leftOk) {
        text_.truncate(p);
        // 模板只给上下限(默认0,1)与被积函数空位, 不预填 dx; 用户自然键入 "x^2dx"
        const QString tpl = QStringLiteral("\\int_{0}^{1} ");
        text_ += tpl;
        anchor_ = caret_ = (int)text_.size();
      }
    }
  }
};

// ---------------- 表达式数据 ----------------
struct Expr {
  int id = 0;
  QString latex;
  QColor color;
  bool visible = true;
  bool isSlider = false;
  QString varName;
  double sMin = -10, sMax = 10, sVal = 1;
  double sDefVal = 1;   // 定义式右值 (用于区分用户改定义 vs 动作更新)
  // 派生
  mt::NodePtr root;
  mt::ExprInfo info;
  QString error, result;
  int progIdx = -1, progIdx2 = -1;
  bool polar = false;
  std::vector<std::pair<double, double>> points;
  std::vector<mt::Program> actionProgs;
  std::vector<QString> actionTargets;
};

struct RowWidgets {
  QWidget* row = nullptr;
  MathLabel* latex = nullptr;
  MathEdit* editor = nullptr;
  QLabel* result = nullptr;
  QCheckBox* vis = nullptr;
  QToolButton* colorBtn = nullptr;
  QWidget* sliderBox = nullptr;
  QSlider* slider = nullptr;
  QLabel* sval = nullptr;
  bool syncing = false;
};

// ---------------- 图形画布 ----------------
class GraphView : public QWidget {
public:
  GraphView(QWidget* parent = nullptr) : QWidget(parent) {
    setMouseTracking(true);
    setMinimumSize(420, 320);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setFocusPolicy(Qt::StrongFocus);
  }
  mt::Viewport vp{-10, 10, -6.5, 6.5};
  QImage img;
  std::vector<mt::PlotItem> items;
  mt::Engine* engine = nullptr;
  mt::Plotter plotter;
  bool dark = false;
  bool dirty = true;
  double lastRenderMs = 0;
  std::function<void(double, double)> onCursor;
  std::function<void()> onRendered;

  void markDirty() { dirty = true; update(); }

  void renderImage() {
    if (!engine) return;
    plotter.setEngine(engine);
    const int w = std::max(1, width()), h = std::max(1, height());
    const auto t0 = std::chrono::steady_clock::now();
    img = plotter.render(vp, w, h, items, true, dark);
    lastRenderMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    dirty = false;
    if (onRendered) onRendered();
  }

protected:
  void paintEvent(QPaintEvent*) override {
    if (dirty || img.width() != width() || img.height() != height()) renderImage();
    QPainter p(this);
    if (!img.isNull()) p.drawImage(0, 0, img);
  }
  void wheelEvent(QWheelEvent* e) override {
    const double steps = e->angleDelta().y() / 120.0;
    if (steps == 0) return;
    const double f = std::pow(0.86, steps);
    const QPointF pos = e->position();
    const double wx = vp.xmin + pos.x() / std::max(1, width()) * (vp.xmax - vp.xmin);
    const double wy = vp.ymax - pos.y() / std::max(1, height()) * (vp.ymax - vp.ymin);
    vp.xmin = wx + (vp.xmin - wx) * f; vp.xmax = wx + (vp.xmax - wx) * f;
    vp.ymin = wy + (vp.ymin - wy) * f; vp.ymax = wy + (vp.ymax - wy) * f;
    markDirty();
  }
  void mousePressEvent(QMouseEvent* e) override {
    if (e->button() == Qt::LeftButton) { dragging_ = true; lastPos_ = e->pos(); setCursor(Qt::ClosedHandCursor); }
  }
  void mouseReleaseEvent(QMouseEvent* e) override {
    if (e->button() == Qt::LeftButton) { dragging_ = false; unsetCursor(); }
  }
  void mouseDoubleClickEvent(QMouseEvent*) override {
    vp = mt::Viewport{-10, 10, -6.5, 6.5};
    markDirty();
  }
  void mouseMoveEvent(QMouseEvent* e) override {
    const QPoint pos = e->pos();
    if (dragging_) {
      const double dxw = (pos.x() - lastPos_.x()) / std::max(1, width()) * (vp.xmax - vp.xmin);
      const double dyw = (pos.y() - lastPos_.y()) / std::max(1, height()) * (vp.ymax - vp.ymin);
      vp.xmin -= dxw; vp.xmax -= dxw; vp.ymin += dyw; vp.ymax += dyw;
      lastPos_ = pos;
      markDirty();
    }
    const double wx = vp.xmin + pos.x() / std::max(1, width()) * (vp.xmax - vp.xmin);
    const double wy = vp.ymax - pos.y() / std::max(1, height()) * (vp.ymax - vp.ymin);
    if (onCursor) onCursor(wx, wy);
  }

private:
  bool dragging_ = false;
  QPoint lastPos_;
};

// ---------------- 主窗口 ----------------
class MainWindow : public QMainWindow {
public:
  MainWindow(bool defaultCpu = false) : defaultCpu_(defaultCpu) {
    setWindowTitle(QString::fromUtf8("Desmos离线复刻版"));
    resize(1280, 800);
    buildUi();
    ensureNewRow();
  }
  ~MainWindow() override {
    // Qt 退出阶段仍可能派发 focusOutEvent; 先断开所有行内编辑回调, 防止访问已析构的 rows_
    for (const QPointer<MathEdit>& ed : allEditors_)
      if (ed) clearEditorCallbacks(ed);
    for (auto& kv : rows_) if (kv.second.latex) kv.second.latex->onClick = nullptr;
    rows_.clear();
    allEditors_.clear();
    editingId_ = -1;
    activeEditor_ = nullptr;
  }
  void showPreset(int i) { loadPreset(i); }
  void testEditRow(int idx) {
    int n = 0;
    for (const Expr& e : exprs_) if (n++ == idx) { startEdit(e.id); return; }
  }
  void testRunActions(int n) { for (int i = 0; i < n; ++i) tickActions(); }
  void pressKey(const QString& label) {
    static const struct { const char* alias; const char* key; } kAlias[] = {
      {"x2","x²"}, {"pow","xʸ"}, {"le","≤"}, {"ge","≥"}, {"sqrt","√"}, {"pi","π"},
      {"theta","θ"}, {"int","∫"}, {"back","⌫"}, {"enter","↵"}, {"frac","a/b"}, {"div","÷"}, {"mul","×"}, {"minus","−"}
    };
    QString key = label;
    for (const auto& a : kAlias) if (label == QLatin1String(a.alias)) key = QString::fromUtf8(a.key);
    auto it = keyButtons_.find(key);
    if (it != keyButtons_.end() && it->second) it->second->click();
  }
  // 模拟真实物理键盘输入: 逐字符发送 QKeyEvent 到当前焦点编辑器, 换行符发送回车
  void simulateTyping(const QString& text) {
    if (editingId_ < 0) ensureNewRow();
    for (const QChar ch : text) {
      QWidget* target = QApplication::focusWidget();
      if (!target) target = activeEditor_;
      if (!target) break;
      if (ch == QLatin1Char('\n')) {
        QKeyEvent ev(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"));
        QApplication::sendEvent(target, &ev);
      } else if (ch == QLatin1Char('\b')) {
        QKeyEvent ev(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier, QStringLiteral("\b"));
        QApplication::sendEvent(target, &ev);
      } else {
        int key = 0;
        if (ch.isLetter()) key = Qt::Key(ch.toUpper().unicode());
        else if (ch.isDigit()) key = Qt::Key(ch.unicode());
        QKeyEvent ev(QEvent::KeyPress, key, Qt::NoModifier, QString(ch));
        QApplication::sendEvent(target, &ev);
      }
    }
  }
  void setExpressions(const QStringList& list) {
    editingId_ = -1; activeEditor_ = nullptr;
    exprs_.clear();
    nextId_ = 1;
    const int n = std::min((int)list.size(), kMaxMtbExprs);
    for (int i = 0; i < n; ++i) {
      Expr e;
      e.id = nextId_++;
      e.latex = list[i].left(kMaxLatexChars);
      e.color = palette()[i % paletteCount()];
      exprs_.push_back(e);
    }
    rebuild();
    rebuildRows();
    refreshRowLabels();
    graph_->markDirty();
  }

private:
  std::vector<Expr> exprs_;
  std::map<int, RowWidgets> rows_;
  std::vector<mt::Program> progs_;
  std::map<QString, double> vars_;
  std::map<std::string, mt::NodePtr> funcs_;
  std::map<std::string, mt::Matrix> matrices_;
  std::map<std::string, std::vector<double>> lists_;
  std::map<std::string, mt::Value> values_;
  std::unique_ptr<mt::Engine> cpu_, gpu_;
  mt::Engine* engine_ = nullptr;
  mt::PlotKind lastKinds_[64];
  int nextId_ = 1;
  bool rebuilding_ = false;
  bool addedSliders_ = false;
  QTimer* ticker_ = nullptr;
  bool playing_ = false;
  bool defaultCpu_ = false;

  GraphView* graph_ = nullptr;
  QVBoxLayout* rowsLayout_ = nullptr;
  QScrollArea* scroll_ = nullptr;
  MathEdit* activeEditor_ = nullptr;
  int editingId_ = -1;
  std::vector<QPointer<MathEdit>> allEditors_;   // 析构时安全断开回调 (避免 Qt 退出期 UAF)
  QString editOrigLatex_;   // 进入编辑时的原文 (Esc 撤销实时预览用)
  bool liveEditing_ = false;
  std::map<QString, QToolButton*> keyButtons_;
  QComboBox* engineBox_ = nullptr;
  QToolButton* playBtn_ = nullptr;
  QCheckBox* darkBox_ = nullptr;
  QLabel* statusEngine_ = nullptr;
  QLabel* statusCoord_ = nullptr;
  QLabel* statusRender_ = nullptr;

  static void clearEditorCallbacks(MathEdit* ed) {
    if (!ed) return;
    ed->onBlur = nullptr;
    ed->onChanged = nullptr;
    ed->onEnter = nullptr;
    ed->onEsc = nullptr;
    ed->onFocus = nullptr;
    ed->onBackspaceEmpty = nullptr;
  }

  static const QColor* palette() {
    static const QColor c[] = {
      QColor("#2d70b3"), QColor("#c74440"), QColor("#388c46"), QColor("#fa7e19"),
      QColor("#6042a6"), QColor("#000000"), QColor("#0f8b8d"), QColor("#b23a9c"),
    };
    return c;
  }
  static int paletteCount() { return 8; }

  void buildUi() {
    cpu_ = mt::makeCpuEngine();
    gpu_ = mt::makeGpuEngine();
    engine_ = (gpu_ && !defaultCpu_) ? gpu_.get() : cpu_.get();

    auto* central = new QWidget(this);
    auto* rootLay = new QHBoxLayout(central);
    rootLay->setContentsMargins(0, 0, 0, 0);
    rootLay->setSpacing(0);

    // ---- 左侧表达式面板 ----
    auto* left = new QWidget(central);
    left->setFixedWidth(360);
    left->setObjectName(QStringLiteral("leftPanel"));
    left->setStyleSheet(QStringLiteral(
        "#leftPanel { background: #f7f8fa; border-right: 1px solid #d8dde4; }"
        "QLineEdit { padding: 7px 9px; border: 1px solid #c3cad4; border-radius: 6px; background: white; font-size: 13px; }"
        "QPushButton { padding: 6px 10px; border: 1px solid #c3cad4; border-radius: 6px; background: #ffffff; }"
        "QPushButton:hover { background: #eef3fb; }"
        "QToolButton { border: none; }"));
    auto* leftLay = new QVBoxLayout(left);
    leftLay->setContentsMargins(10, 10, 10, 10);
    leftLay->setSpacing(8);

    auto* titleRow = new QHBoxLayout();
    titleRow->setContentsMargins(0, 0, 0, 0);
    auto* title = new QLabel(QString::fromUtf8("Desmos离线复刻版"), left);
    title->setStyleSheet(QStringLiteral("font-size: 17px; font-weight: 600; color: #111827; font-family: 'Segoe UI Semibold', 'Segoe UI', 'Microsoft YaHei UI';"));
    titleRow->addWidget(title);
    titleRow->addStretch(1);
    auto* addBtn = new QToolButton(left);
    addBtn->setText(QStringLiteral("+"));
    addBtn->setToolTip(QString::fromUtf8("新建表达式"));
    addBtn->setFocusPolicy(Qt::NoFocus);
    addBtn->setStyleSheet(QStringLiteral("QToolButton { border: 1px solid #c3cad4; border-radius: 6px; background: #ffffff; color: #2d70b3; font-size: 17px; font-weight: 600; padding: 1px 8px; } QToolButton:hover { background: #eef3fb; }"));
    titleRow->addWidget(addBtn);
    leftLay->addLayout(titleRow);
    auto* sub = new QLabel(QString::fromUtf8("LaTeX 表达式存储 · CPU(AVX2+SLEEF) / NVIDIA CUDA 双引擎"), left);
    sub->setWordWrap(true);
    sub->setStyleSheet(QStringLiteral("font-size: 11px; color: #6b7280; font-family: 'Segoe UI', 'Microsoft YaHei UI';"));
    leftLay->addWidget(sub);

    scroll_ = new QScrollArea(left);
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; }"));
    auto* rowsHost = new RowsHost(scroll_);
    rowsHost->setStyleSheet(QStringLiteral("background: transparent;"));
    rowsHost->onClickBlank = [this]() { ensureNewRow(true); };
    rowsLayout_ = new QVBoxLayout(rowsHost);
    rowsLayout_->setContentsMargins(0, 0, 0, 0);
    rowsLayout_->setSpacing(6);
    rowsLayout_->addStretch(1);
    scroll_->setWidget(rowsHost);
    leftLay->addWidget(scroll_, 1);
    QObject::connect(addBtn, &QToolButton::clicked, [this]() { ensureNewRow(true); });

    // ---- 屏幕数学键盘 (分组: 变量符号 / 数字运算 / 函数与回车) ----
    auto* keypad = new QWidget(left);
    keypad->setStyleSheet(QStringLiteral("background: transparent;"));
    auto* keyRow = new QHBoxLayout(keypad);
    keyRow->setContentsMargins(0, 0, 0, 0);
    keyRow->setSpacing(5);
    auto makeGrid = [](int cols) {
      auto* g = new QGridLayout();
      g->setContentsMargins(0, 0, 0, 0);
      g->setSpacing(3);
      for (int c = 0; c < cols; ++c) g->setColumnStretch(c, 1);
      return g;
    };
    QGridLayout* gL = makeGrid(4);
    QGridLayout* gM = makeGrid(4);
    QGridLayout* gR = makeGrid(2);
    auto addKey = [this, keypad](QGridLayout* g, const QString& label, const QString& ins, int row, int col, const QString& style = QString()) {
      auto* b = new QToolButton(keypad);
      b->setText(label);
      b->setFocusPolicy(Qt::NoFocus);
      b->setFixedHeight(26);
      b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
      b->setStyleSheet(style.isEmpty() ? QStringLiteral("QToolButton { border: 1px solid #d5dbe3; border-radius: 5px; background: #ffffff; font-size: 11px; color: #1f2937; } QToolButton:hover { background: #eef3fb; } QToolButton:pressed { background: #dce7f7; }") : style);
      if (ins == QStringLiteral("__BACKSPACE__")) {
        QObject::connect(b, &QToolButton::clicked, [this]() { insertAtCursor(QString(), true); });
      } else if (ins == QStringLiteral("__ENTER__")) {
        QObject::connect(b, &QToolButton::clicked, [this]() { pressEnter(); });
      } else {
        QObject::connect(b, &QToolButton::clicked, [this, ins]() { insertAtCursor(ins, false); });
      }
      g->addWidget(b, row, col);
      keyButtons_[label] = b;
    };
    // 左: 变量 / 上下标 / 括号 / 关系 / 根号 / 积分
    addKey(gL, QStringLiteral("x"), "x", 0, 0); addKey(gL, QStringLiteral("y"), "y", 0, 1);
    addKey(gL, QStringLiteral("x²"), "^2", 0, 2); addKey(gL, QStringLiteral("xʸ"), "^", 0, 3);
    addKey(gL, "(", "(", 1, 0); addKey(gL, ")", ")", 1, 1);
    addKey(gL, QStringLiteral("≤"), QStringLiteral("≤"), 1, 2); addKey(gL, QStringLiteral("≥"), QStringLiteral("≥"), 1, 3);
    addKey(gL, "|x|", "|x|", 2, 0); addKey(gL, ",", ",", 2, 1);
    addKey(gL, "<", "<", 2, 2); addKey(gL, ">", ">", 2, 3);
    addKey(gL, QStringLiteral("√"), QStringLiteral("√("), 3, 0); addKey(gL, QStringLiteral("π"), QStringLiteral("π"), 3, 1);
    addKey(gL, QStringLiteral("θ"), QStringLiteral("θ"), 3, 2); addKey(gL, QStringLiteral("∫"), "__INT__", 3, 3);
    // 中: 数字 / 四则运算
    addKey(gM, "7", "7", 0, 0); addKey(gM, "8", "8", 0, 1); addKey(gM, "9", "9", 0, 2); addKey(gM, QStringLiteral("÷"), "/", 0, 3);
    addKey(gM, "4", "4", 1, 0); addKey(gM, "5", "5", 1, 1); addKey(gM, "6", "6", 1, 2); addKey(gM, QStringLiteral("×"), QStringLiteral("⋅"), 1, 3);
    addKey(gM, "1", "1", 2, 0); addKey(gM, "2", "2", 2, 1); addKey(gM, "3", "3", 2, 2); addKey(gM, QStringLiteral("−"), "-", 2, 3);
    addKey(gM, "0", "0", 3, 0); addKey(gM, ".", ".", 3, 1); addKey(gM, "=", "=", 3, 2); addKey(gM, "+", "+", 3, 3);
    // 右: 函数 / 分式 / 退格 / 回车
    addKey(gR, "sin(", "sin(", 0, 0); addKey(gR, "cos(", "cos(", 0, 1);
    addKey(gR, "tan(", "tan(", 1, 0); addKey(gR, "ln(", "ln(", 1, 1);
    addKey(gR, "log(", "log(", 2, 0); addKey(gR, "a/b", "\\frac{}{}", 2, 1);
    addKey(gR, QStringLiteral("⌫"), "__BACKSPACE__", 3, 0);
    addKey(gR, QStringLiteral("↵"), "__ENTER__", 3, 1,
           QStringLiteral("QToolButton { border: 1px solid #2d70b3; border-radius: 5px; background: #2d70b3; color: #ffffff; font-size: 13px; } QToolButton:hover { background: #3a80c6; }"));
    addKey(gR, "x!", "!", 4, 0); addKey(gR, QStringLiteral("→"), QStringLiteral("→"), 4, 1);
    keyRow->addLayout(gL, 4);
    keyRow->addLayout(gM, 4);
    keyRow->addLayout(gR, 2);
    leftLay->addWidget(keypad);

    auto* btnRow = new QHBoxLayout();
    auto* saveBtn = new QPushButton(QString::fromUtf8("保存"), left);
    auto* openBtn = new QPushButton(QString::fromUtf8("打开"), left);
    auto* pngBtn = new QPushButton(QString::fromUtf8("导出PNG"), left);
    auto* clearBtn = new QPushButton(QString::fromUtf8("清空"), left);
    btnRow->addWidget(saveBtn); btnRow->addWidget(openBtn);
    btnRow->addWidget(pngBtn); btnRow->addWidget(clearBtn);
    leftLay->addLayout(btnRow);
    QObject::connect(saveBtn, &QPushButton::clicked, [this]() { saveFile(); });
    QObject::connect(openBtn, &QPushButton::clicked, [this]() { openFile(); });
    QObject::connect(pngBtn, &QPushButton::clicked, [this]() { exportPng(); });
    QObject::connect(clearBtn, &QPushButton::clicked, [this]() {
      exprs_.clear(); editingId_ = -1; activeEditor_ = nullptr;
      rebuild(); rebuildRows(); refreshRowLabels(); ensureNewRow(); graph_->markDirty();
    });

    rootLay->addWidget(left);

    // ---- 右侧工具栏 + 画布 ----
    auto* right = new QWidget(central);
    auto* rightLay = new QVBoxLayout(right);
    rightLay->setContentsMargins(0, 0, 0, 0);
    rightLay->setSpacing(0);

    auto* bar = new QWidget(right);
    bar->setStyleSheet(QStringLiteral("background: #ffffff; border-bottom: 1px solid #d8dde4;"));
    auto* barLay = new QHBoxLayout(bar);
    barLay->setContentsMargins(10, 6, 10, 6);
    barLay->setSpacing(8);

    engineBox_ = new QComboBox(bar);
    engineBox_->addItem(QString::fromUtf8("NVIDIA GPU (CUDA)"), 0);
    engineBox_->addItem(QString::fromUtf8("CPU (AVX2 + SLEEF)"), 1);
    if (!gpu_ || defaultCpu_) engineBox_->setCurrentIndex(1);
    engineBox_->setEnabled(gpu_ != nullptr);
    barLay->addWidget(new QLabel(QString::fromUtf8("引擎:"), bar));
    barLay->addWidget(engineBox_);

    playBtn_ = new QToolButton(bar);
    playBtn_->setText(QString::fromUtf8("▶ 动作(ticker)"));
    playBtn_->setCheckable(true);
    playBtn_->setStyleSheet(QStringLiteral("QToolButton { padding: 5px 10px; border: 1px solid #c3cad4; border-radius: 6px; }"));
    barLay->addWidget(playBtn_);

    auto* resetBtn = new QPushButton(QString::fromUtf8("重置视图"), bar);
    barLay->addWidget(resetBtn);
    darkBox_ = new QCheckBox(QString::fromUtf8("深色"), bar);
    barLay->addWidget(darkBox_);

    barLay->addStretch(1);
    auto* presetBox = new QComboBox(bar);
    presetBox->addItem(QString::fromUtf8("示例…"));
    const QStringList presetNames = {
      QString::fromUtf8("基础：抛物线 + 圆 + 不等式"),
      QString::fromUtf8("定积分：y=\\int_0^x \\sin(t)dt"),
      QString::fromUtf8("参数曲线 / 极坐标"),
      QString::fromUtf8("分布：正态分布与二项分布"),
      QString::fromUtf8("滑杆与动作 ticker"),
      QString::fromUtf8("矩阵运算"),
      QString::fromUtf8("函数定义 / with 代换 / 列表散点"),
      QString::fromUtf8("列表/统计/分布/矩阵/导数 (Desmos 扩展)"),
    };
    for (const QString& s : presetNames) presetBox->addItem(s);
    barLay->addWidget(presetBox);
    QObject::connect(presetBox, QOverload<int>::of(&QComboBox::activated), [this, presetBox](int idx) {
      if (idx <= 0) return;
      loadPreset(idx - 1);
      presetBox->setCurrentIndex(0);
    });
    rightLay->addWidget(bar);

    graph_ = new GraphView(right);
    graph_->engine = engine_;
    graph_->onCursor = [this](double x, double y) {
      if (statusCoord_) statusCoord_->setText(QString::fromUtf8("坐标: (%1, %2)").arg(x, 0, 'g', 6).arg(y, 0, 'g', 6));
    };
    graph_->onRendered = [this]() {
      if (statusRender_ && graph_) statusRender_->setText(QString::fromUtf8("渲染: %1 ms").arg(graph_->lastRenderMs, 0, 'f', 1));
    };
    rightLay->addWidget(graph_, 1);
    rootLay->addWidget(right, 1);
    setCentralWidget(central);

    statusEngine_ = new QLabel(this);
    statusCoord_ = new QLabel(QString::fromUtf8("坐标: (-, -)"), this);
    statusRender_ = new QLabel(QString::fromUtf8("渲染: -"), this);
    statusBar()->addWidget(statusEngine_);
    statusBar()->addPermanentWidget(statusCoord_);
    statusBar()->addPermanentWidget(statusRender_);

    QObject::connect(engineBox_, QOverload<int>::of(&QComboBox::currentIndexChanged), [this](int idx) {
      engine_ = (idx == 0 && gpu_) ? gpu_.get() : cpu_.get();
      graph_->engine = engine_;
      if (engine_) engine_->setPrograms(&progs_);
      if (statusEngine_) statusEngine_->setText(QString::fromUtf8("引擎: %1").arg(QString::fromUtf8(engine_->name())));
      graph_->markDirty();
    });
    QObject::connect(resetBtn, &QPushButton::clicked, [this]() {
      graph_->vp = mt::Viewport{-10, 10, -6.5, 6.5};
      graph_->markDirty();
    });
    QObject::connect(darkBox_, &QCheckBox::toggled, [this](bool on) { graph_->dark = on; graph_->markDirty(); });

    ticker_ = new QTimer(this);
    ticker_->setInterval(33);
    QObject::connect(ticker_, &QTimer::timeout, [this]() { tickActions(); });
    QObject::connect(playBtn_, &QToolButton::toggled, [this](bool on) {
      playing_ = on;
      playBtn_->setText(on ? QString::fromUtf8("⏸ 暂停") : QString::fromUtf8("▶ 动作(ticker)"));
      if (on) ticker_->start(); else ticker_->stop();
    });
  }

  // ---- 表达式行 UI ----
  void rebuildRows() {
    // 清空
    for (auto& kv : rows_) {
      clearEditorCallbacks(kv.second.editor);
      if (kv.second.latex) kv.second.latex->onClick = nullptr;
    }
    while (rowsLayout_->count() > 1) {
      QLayoutItem* it = rowsLayout_->takeAt(0);
      if (it->widget()) {
        it->widget()->hide();
        it->widget()->deleteLater();
      }
      delete it;
    }
    rows_.clear();
    for (Expr& e : exprs_) {
      auto* row = new QFrame();
      row->setStyleSheet(QStringLiteral("QFrame { background: #ffffff; border: 1px solid #dfe3ea; border-radius: 8px; }"));
      auto* hl = new QHBoxLayout(row);
      hl->setContentsMargins(8, 6, 6, 6);
      hl->setSpacing(6);

      RowWidgets w;
      w.row = row;
      w.colorBtn = new QToolButton(row);
      w.colorBtn->setFixedSize(20, 20);
      w.colorBtn->setStyleSheet(QStringLiteral("QToolButton { background: %1; border: 1px solid #9aa4b2; border-radius: 4px; }").arg(e.color.name()));
      const int id = e.id;
      QObject::connect(w.colorBtn, &QToolButton::clicked, [this, id]() { pickColor(id); });
      hl->addWidget(w.colorBtn, 0, Qt::AlignTop);

      auto* vl = new QVBoxLayout();
      vl->setSpacing(2);
      w.latex = new MathLabel(row);
      w.latex->onClick = [this, id]() { startEdit(id); };
      vl->addWidget(w.latex);
      w.editor = new MathEdit(row);
      allEditors_.push_back(w.editor);
      w.editor->flat = true;
      w.editor->hide();
      w.editor->onEnter = [this, id]() { commitEdit(id, true); };
      w.editor->onEsc = [this, id]() { cancelEdit(id); };
      w.editor->onBlur = [this, id]() { if (editingId_ == id) commitEdit(id, false); };
      w.editor->onChanged = [this, id]() { livePreview(id); };
      w.editor->onBackspaceEmpty = [this, id]() { removeRowAndFocusPrev(id); };
      w.editor->onFocus = [this, id]() {
        auto it = rows_.find(id);
        if (it != rows_.end()) activeEditor_ = it->second.editor;
      };
      vl->addWidget(w.editor);
      w.result = new QLabel(row);
      w.result->setWordWrap(true);
      w.result->setStyleSheet(QStringLiteral("border: none; background: transparent; font-size: 11px; color: #6b7280; font-family: 'Segoe UI', 'Microsoft YaHei UI';"));
      vl->addWidget(w.result);

      w.sliderBox = new QWidget(row);
      w.sliderBox->setStyleSheet(QStringLiteral("background: transparent; border: none;"));
      auto* sl = new QHBoxLayout(w.sliderBox);
      sl->setContentsMargins(0, 0, 0, 0);
      sl->setSpacing(4);
      w.slider = new QSlider(Qt::Horizontal, w.sliderBox);
      w.slider->setRange(0, 1000);
      w.slider->setStyleSheet(QStringLiteral("QSlider { border: none; }"));
      w.sval = new QLabel(w.sliderBox);
      w.sval->setStyleSheet(QStringLiteral("border: none; font-size: 11px; color: #374151;"));
      sl->addWidget(w.slider, 1);
      sl->addWidget(w.sval);
      vl->addWidget(w.sliderBox);
      hl->addLayout(vl, 1);

      w.vis = new QCheckBox(row);
      w.vis->setChecked(e.visible);
      w.vis->setStyleSheet(QStringLiteral("border: none;"));
      QObject::connect(w.vis, &QCheckBox::toggled, [this, id](bool on) {
        for (Expr& x : exprs_) if (x.id == id) x.visible = on;
        rebuildPlotItems();
        graph_->markDirty();
      });
      hl->addWidget(w.vis, 0, Qt::AlignTop);

      auto* del = new QToolButton(row);
      del->setText(QStringLiteral("×"));
      del->setStyleSheet(QStringLiteral("QToolButton { border: none; font-size: 16px; color: #9ca3af; padding: 0 4px; }"));
      QObject::connect(del, &QToolButton::clicked, [this, id]() {
        if (editingId_ == id) editingId_ = -1;
        exprs_.erase(std::remove_if(exprs_.begin(), exprs_.end(), [id](const Expr& x) { return x.id == id; }), exprs_.end());
        activeEditor_ = nullptr;
        rebuild(); rebuildRows(); refreshRowLabels(); graph_->markDirty();
      });
      hl->addWidget(del, 0, Qt::AlignTop);

      if (e.isSlider) {
        w.syncing = true;
        const double range = std::max(1e-9, e.sMax - e.sMin);
        double frac = (e.sVal - e.sMin) / range;
        if (!std::isfinite(frac)) frac = 0.0;
        frac = std::max(0.0, std::min(1.0, frac));
        w.slider->setValue((int)std::lround(frac * 1000.0));
        w.sval->setText(QString::number(e.sVal, 'g', 4));
        w.syncing = false;
        QObject::connect(w.slider, &QSlider::valueChanged, [this, id](int v) {
          auto it = rows_.find(id);
          if (it != rows_.end() && it->second.syncing) return;
          for (Expr& x : exprs_) if (x.id == id) {
            x.sVal = x.sMin + (x.sMax - x.sMin) * v / 1000.0;
            if (it != rows_.end() && it->second.sval) it->second.sval->setText(QString::number(x.sVal, 'g', 4));
          }
          rebuild();
        });
      } else {
        w.sliderBox->hide();
      }

      rowsLayout_->insertWidget(rowsLayout_->count() - 1, row);
      rows_[e.id] = w;
    }
  }

  void refreshRowLabels() {
    for (Expr& e : exprs_) {
      auto it = rows_.find(e.id);
      if (it == rows_.end()) continue;
      RowWidgets& w = it->second;
      if (editingId_ == e.id) continue;
      QString disp = e.root ? QString::fromStdString(mt::toLatex(e.root)) : e.latex;
      if (e.isSlider) disp = e.varName + "=" + QString::number(e.sVal, 'g', 6);  // 滑杆显示当前值 (Desmos 行为)
      if (w.latex) {
        if (disp.trimmed().isEmpty()) w.latex->setLatex(QStringLiteral("\\text{(空表达式)}"), QColor("#9ca3af"));
        else w.latex->setLatex(disp, e.error.isEmpty() ? QColor("#111827") : QColor("#b91c1c"));
      }
      if (w.result) {
        if (!e.error.isEmpty()) w.result->setText(QString::fromUtf8("⚠ ") + e.error);
        else w.result->setText(e.result);
        w.result->setStyleSheet(QStringLiteral("border: none; background: transparent; font-size: 11px; color: %1;")
            .arg(e.error.isEmpty() ? QStringLiteral("#6b7280") : QStringLiteral("#c0392b")));
      }
      if (e.isSlider && w.slider && w.sval) {
        w.syncing = true;
        const double range = std::max(1e-9, e.sMax - e.sMin);
        double frac = (e.sVal - e.sMin) / range;
        if (!std::isfinite(frac)) frac = 0.0;
        frac = std::max(0.0, std::min(1.0, frac));
        w.slider->setValue((int)std::lround(frac * 1000.0));
        w.sval->setText(QString::number(e.sVal, 'g', 4));
        w.syncing = false;
      }
    }
  }

  // ---- 解析 / 编译 / 绘图重建 ----
  void rebuild() {
    if (rebuilding_) return;
    rebuilding_ = true;
    addedSliders_ = false;
    for (int pass = 0; pass < 3; ++pass) {
      addedSliders_ = false;
      funcs_.clear(); matrices_.clear(); lists_.clear(); values_.clear();
      // A) 解析 + 收集滑杆
      vars_.clear();
      for (Expr& e : exprs_) {
        e.root.reset(); e.info = {}; e.error.clear(); e.result.clear();
        e.progIdx = e.progIdx2 = -1; e.points.clear(); e.actionProgs.clear(); e.actionTargets.clear();
        e.polar = false;
        if (e.latex.trimmed().isEmpty()) continue;
        std::string err;
        auto root = mt::parseLatex(e.latex.toStdString(), &err);
        if (!root) { e.error = QString::fromStdString(err.empty() ? "语法错误" : err); continue; }
        e.root = root;
        if (root->kind == mt::Kind::Slider) {
          const QString nm = QString::fromStdString(root->name);
          const bool isNew = !e.isSlider || e.varName != nm;
          e.isSlider = true;
          e.varName = nm;
          // 仅首次或用户修改定义右值时重置; 否则保留滑杆拖动/动作更新的当前值
          if (isNew || root->num != e.sDefVal) { e.sVal = root->num; e.sDefVal = root->num; }
          if (!(e.sMin < e.sMax)) { e.sMin = -10; e.sMax = 10; }
        }
        if (e.isSlider) vars_[e.varName] = e.sVal;
      }
      progs_.clear();
      std::vector<QString> pending;
      // B) 函数/矩阵/列表定义
      for (Expr& e : exprs_) {
        if (!e.root || e.isSlider) continue;
        auto root = e.root;
        if (root->kind == mt::Kind::Def && !root->args.empty()) {
          funcs_[root->name] = root;
          e.result = QString::fromUtf8("函数定义");
          continue;
        }
        if (root->kind == mt::Kind::Action) {
          for (const auto& rule : root->ch) {
            if (!rule || rule->ch.empty()) continue;
            mt::Program p; std::string err;
            if (mt::compile(rule->ch[0], &p, &err)) {
              for (size_t i = 0; i < p.paramNames.size(); ++i) {
                const QString nm = QString::fromStdString(p.paramNames[i]);
                if (!vars_.count(nm)) pending.push_back(nm);
                p.params[i] = vars_.count(nm) ? vars_[nm] : 1.0;
              }
              e.actionProgs.push_back(p);
              e.actionTargets.push_back(QString::fromStdString(rule->name));
            }
          }
          e.result = QString::fromUtf8("动作规则");
          continue;
        }
        const mt::ExprInfo info = mt::classify(root);
        e.info = info;
        const bool isPolarDef = (root->kind == mt::Kind::Def && root->name == "r" && root->ch.size() == 1 &&
                                 containsVar(root->ch[0], "theta"));
        if (info.kind == mt::PlotKind::Definition && !isPolarDef) {
          // 一般定义: 列表 / 矩阵 / 分布 / 推论 / 数值常量 (统一走 AST 值求值器)
          mt::NodePtr body = (root->kind == mt::Kind::Def && !root->ch.empty()) ? root->ch[0] : root;
          mt::EvalCtx c;
          c.funcs = funcs_;
          c.globals = values_;
          for (const auto& kv : vars_) c.vars[kv.first.toStdString()] = kv.second;
          bool vok = false;
          mt::Value val = mt::evalValue(body, c, &vok);
          if (!vok && root->kind == mt::Kind::Def) {
            // 兼容: 整体 Def 节点 (不常见)
            val = mt::evalValue(root, c, &vok);
          }
          if (vok) {
            const std::string nm = (root->kind == mt::Kind::Def) ? root->name : std::string();
            if (!nm.empty()) {
              values_[nm] = val;
              if (val.type == mt::Value::Matrix) matrices_[nm] = val.mat;
              if (val.type == mt::Value::List) lists_[nm] = val.list;
            }
            e.result = QString::fromStdString(mt::formatValue(val));
          } else {
            e.error = QString::fromUtf8("无法求值该定义 (需为数值/列表/矩阵/分布)");
          }
          continue;
        }
        // 绘图表达式
        mt::NodePtr expanded = mt::expandDefs(root, funcs_);
        // 1) 若整体可求值为非数值对象 (列表/矩阵/分布/推论) 直接显示结果
        {
          mt::EvalCtx c0;
          c0.funcs = funcs_;
          c0.globals = values_;
          bool vok = false;
          mt::Value topVal = mt::evalValue(expanded, c0, &vok);
          if (vok && topVal.type != mt::Value::Num) {
            e.result = QString::fromStdString(mt::formatValue(topVal));
            continue;
          }
          // 2) 常量折叠: 将含列表/统计/分布/矩阵的常量子表达式替换为数值
          expanded = mt::foldConstants(expanded, c0);
        }
        auto compileOne = [&](const mt::NodePtr& node, mt::Program& out) -> bool {
          std::string err;
          if (!mt::compile(node, &out, &err)) { e.error = QString::fromStdString(err); return false; }
          for (size_t i = 0; i < out.paramNames.size(); ++i) {
            const QString nm = QString::fromStdString(out.paramNames[i]);
            if (!vars_.count(nm)) pending.push_back(nm);
            out.params[i] = vars_.count(nm) ? vars_[nm] : 1.0;
          }
          return true;
        };
        auto pushProg = [&](mt::Program& p) -> int {
          progs_.push_back(p);
          return (int)progs_.size() - 1;
        };
        if (expanded->kind == mt::Kind::Point) {
          if (expanded->ch.size() == 2 && (containsVar(expanded->ch[0], "t") || containsVar(expanded->ch[1], "t"))) {
            mt::Program px, py;
            if (compileOne(expanded->ch[0], px) && compileOne(expanded->ch[1], py)) {
              e.progIdx = pushProg(px);
              e.progIdx2 = pushProg(py);
              e.info.kind = mt::PlotKind::Parametric;
              e.result = QString::fromUtf8("参数曲线 (t ∈ [0, 2π])");
            }
            continue;
          }
          // 数值点 / 列表点 (L, f(L))
          mt::EvalCtx c0; c0.funcs = funcs_; c0.globals = values_;
          bool k1 = false, k2 = false;
          mt::Value vx = mt::evalValue(expanded->ch[0], c0, &k1);
          mt::Value vy = mt::evalValue(expanded->ch[1], c0, &k2);
          if (k1 && k2 && vx.type == mt::Value::List && vy.type == mt::Value::List && vx.list.size() == vy.list.size()) {
            for (size_t i = 0; i < vx.list.size(); ++i) e.points.push_back({vx.list[i], vy.list[i]});
            e.info.kind = mt::PlotKind::Point;
            e.result = QString::fromUtf8("散点 (%1 个)").arg((int)e.points.size());
          } else if (k1 && k2 && vx.type == mt::Value::Num && vy.type == mt::Value::Num) {
            e.points.push_back({vx.num, vy.num});
            e.info.kind = mt::PlotKind::Point;
            e.result = QString::fromUtf8("点 (%1, %2)").arg(vx.num, 0, 'g', 6).arg(vy.num, 0, 'g', 6);
          }
          continue;
        }
        if (expanded->kind == mt::Kind::List) {
          bool allPoints = !expanded->ch.empty();
          for (const auto& c : expanded->ch) if (!c || c->kind != mt::Kind::Point) { allPoints = false; break; }
          if (allPoints) {
            mt::EvalCtx c0; c0.funcs = funcs_; c0.globals = values_;
            for (const auto& c : expanded->ch) {
              if (c->ch.size() != 2) continue;
              bool k1 = false, k2 = false;
              mt::Value vx = mt::evalValue(c->ch[0], c0, &k1), vy = mt::evalValue(c->ch[1], c0, &k2);
              if (k1 && k2 && vx.type == mt::Value::Num && vy.type == mt::Value::Num) e.points.push_back({vx.num, vy.num});
            }
            e.info.kind = mt::PlotKind::Point;
            e.result = QString::fromUtf8("散点 (%1 个)").arg((int)e.points.size());
          } else {
            mt::EvalCtx c0; c0.funcs = funcs_; c0.globals = values_;
            bool k = false; mt::Value v = mt::evalValue(expanded, c0, &k);
            e.result = k ? QString::fromStdString(mt::formatValue(v)) : QString::fromUtf8("列表");
          }
          continue;
        }
        mt::PlotKind kind = e.info.kind;
        // 极坐标 r = f(theta)
        if (isPolarDef) {
          mt::Program pr;
          if (compileOne(root->ch[0], pr)) {
            e.progIdx = pushProg(pr);
            e.progIdx2 = e.progIdx;
            e.polar = true;
            e.info.kind = mt::PlotKind::Parametric;
            e.result = QString::fromUtf8("极坐标 r(θ)");
          }
          continue;
        }
        if (kind == mt::PlotKind::Implicit && expanded->kind == mt::Kind::Eq) {
          expanded = mt::eqToZero(expanded);
        }
        mt::Program p;
        if (compileOne(expanded, p)) {
          // 纯常量表达式 (如 pi/2、1+2、定积分): 显示数值而不绘制水平线 (Desmos 行为)
          const bool plainExpr = !(root->kind == mt::Kind::Def || root->kind == mt::Kind::Eq ||
                                   root->kind == mt::Kind::Restrict || root->kind == mt::Kind::Lt ||
                                   root->kind == mt::Kind::Le || root->kind == mt::Kind::Gt ||
                                   root->kind == mt::Kind::Ge || root->kind == mt::Kind::And ||
                                   root->kind == mt::Kind::Or);
          bool hasVar = false;
          for (int k = 0; k < p.mainLen; ++k) {
            const mt::Instr& in = p.code[k];
            if (in.op == mt::Op::VarX || in.op == mt::Op::VarY || in.op == mt::Op::VarT) { hasVar = true; break; }
            if (in.op == mt::Op::Param && in.imm >= 0 && in.imm < 3) { hasVar = true; break; }
          }
          if (plainExpr && !hasVar) {
            const double v = mt::evalConst(p, 0, 0, 0);
            e.result = QStringLiteral("= ") + QString::number(v, 'g', 10);
          } else {
            e.progIdx = pushProg(p);
            e.info.kind = kind;
          }
        }
      }
      // C) 为未知参数自动创建滑杆
      std::set<QString> have;
      for (const Expr& e : exprs_) if (e.isSlider) have.insert(e.varName);
      for (const QString& nm : pending) {
        if (have.count(nm)) continue;
        have.insert(nm);
        vars_[nm] = 1.0;   // 未定义参数的默认实时取值 (Desmos 自动滑杆初值)
        if (liveEditing_) continue;   // 输入过程中不新增行, 待回车提交后再生成滑杆行
        if ((int)exprs_.size() >= kMaxMtbExprs) break;   // 防止超多未知变量自动生成海量滑杆行
        Expr sl;
        sl.id = nextId_++;
        sl.latex = nm + QStringLiteral("=1");
        sl.color = QColor("#9ca3af");
        sl.isSlider = true;
        sl.varName = nm;
        sl.sVal = 1.0;
        sl.sMin = -10; sl.sMax = 10;
        exprs_.push_back(sl);
        addedSliders_ = true;
      }
      if (!addedSliders_) break;
    }
    // 动作程序也要加入 progs_ 供引擎标量求值 (可选: 使用 evalConst)
    if (engine_) engine_->setPrograms(&progs_);
    rebuildPlotItems();
    // 实时输入时不能重建行控件(会销毁正在输入的编辑器/打断光标), 滑杆行留待回车提交后生成
    if (addedSliders_ && !liveEditing_) rebuildRows();
    refreshRowLabels();
    if (statusEngine_ && engine_) statusEngine_->setText(QString::fromUtf8("引擎: %1").arg(QString::fromUtf8(engine_->name())));
    graph_->markDirty();
    rebuilding_ = false;
  }

  static QString formatMatrix(const mt::Matrix& m) {
    QString s = "[";
    for (int r = 0; r < m.rows; ++r) {
      if (r) s += "; ";
      s += "[";
      for (int c = 0; c < m.cols; ++c) {
        if (c) s += ", ";
        s += QString::number(m.at(r, c), 'g', 6);
      }
      s += "]";
    }
    return s + "]";
  }

  void rebuildPlotItems() {
    std::vector<mt::PlotItem> items;
    for (const Expr& e : exprs_) {
      if (!e.visible || e.error.size() > 0) continue;
      if (e.progIdx >= 0) {
        mt::PlotItem it;
        it.progIdx = e.progIdx;
        it.progIdx2 = e.progIdx2;
        it.kind = e.info.kind;
        it.color = e.color;
        it.visible = true;
        it.polar = e.polar;
        it.shade = (e.info.kind == mt::PlotKind::Inequality);
        it.label = e.latex;
        items.push_back(it);
      } else if (!e.points.empty()) {
        mt::PlotItem it;
        it.kind = mt::PlotKind::Point;
        it.color = e.color;
        it.visible = true;
        it.points = e.points;
        items.push_back(it);
      }
    }
    graph_->items = items;
  }

  void tickActions() {
    bool any = false;
    for (Expr& e : exprs_) {
      if (e.actionProgs.empty()) continue;
      any = true;
      for (size_t i = 0; i < e.actionProgs.size(); ++i) {
        mt::Program p = e.actionProgs[i];
        for (size_t k = 0; k < p.paramNames.size(); ++k) {
          const QString nm = QString::fromStdString(p.paramNames[k]);
          p.params[k] = vars_.count(nm) ? vars_[nm] : 1.0;
        }
        const double v = mt::evalConst(p, 0, 0, 0);
        if (std::isfinite(v)) {
          const QString target = e.actionTargets[i];
          vars_[target] = v;
          for (Expr& x : exprs_) if (x.isSlider && x.varName == target) x.sVal = v;
        }
      }
    }
    if (any) rebuild();
  }

  void addExpression(const QString& latex, QColor color = QColor()) {
    if (latex.trimmed().isEmpty()) return;
    Expr e;
    e.id = nextId_++;
    e.latex = latex.trimmed();
    if (!color.isValid()) color = palette()[(exprs_.size()) % paletteCount()];
    e.color = color;
    exprs_.push_back(e);
    rebuild();
    rebuildRows();
    refreshRowLabels();
    if (scroll_) scroll_->verticalScrollBar()->setValue(scroll_->verticalScrollBar()->maximum());
  }

  // ---- Desmos 风格行内编辑 / 屏幕键盘 / 回车新建 ----
  void startEdit(int id) {
    // 先提交正在编辑的旧行, 避免焦点切换顺序导致未提交内容丢失
    if (editingId_ >= 0 && editingId_ != id) commitEdit(editingId_, false);
    auto it = rows_.find(id);
    if (it == rows_.end()) return;
    RowWidgets& w = it->second;
    QString text;
    for (const Expr& e : exprs_) if (e.id == id) text = e.latex;
    editOrigLatex_ = text;
    editingId_ = id;
    if (w.row) w.row->setStyleSheet(QStringLiteral("QFrame { background: #ffffff; border: 1.5px solid #2d70b3; border-radius: 8px; }"));
    if (w.latex) w.latex->hide();
    if (w.editor) {
      w.editor->setText(text);
      w.editor->show();
      w.editor->setFocus();
      w.editor->setCursorPosition(text.size());
      activeEditor_ = w.editor;
    }
    if (scroll_ && w.row) scroll_->ensureWidgetVisible(w.row, 0, 40);
  }

  // 自动新建空表达式行并聚焦 (Desmos: 无独立输入框, 直接就地编辑)
  int ensureNewRow(bool forceNew = false) {
    if (!forceNew && editingId_ >= 0) {
      auto it = rows_.find(editingId_);
      if (it != rows_.end() && it->second.editor) {
        activeEditor_ = it->second.editor;
        it->second.editor->setFocus();
        return editingId_;
      }
    }
    for (int i = (int)exprs_.size() - 1; i >= 0; --i) {
      if (exprs_[i].latex.isEmpty()) { startEdit(exprs_[i].id); return exprs_[i].id; }
    }
    Expr ne;
    ne.id = nextId_++;
    ne.latex = QString();
    ne.color = palette()[exprs_.size() % paletteCount()];
    exprs_.push_back(ne);
    rebuildRows();
    refreshRowLabels();
    startEdit(ne.id);
    if (scroll_) scroll_->verticalScrollBar()->setValue(scroll_->verticalScrollBar()->maximum());
    return ne.id;
  }

  // 空表达式行按退格: 删除该行并把焦点移到上一行末尾 (Desmos 行为)
  void removeRowAndFocusPrev(int id) {
    editingId_ = -1;
    activeEditor_ = nullptr;
    int pos = -1;
    for (int i = 0; i < (int)exprs_.size(); ++i) if (exprs_[i].id == id) { pos = i; break; }
    if (pos >= 0) exprs_.erase(exprs_.begin() + pos);
    rebuild();
    rebuildRows();
    refreshRowLabels();
    graph_->markDirty();
    for (int i = pos - 1; i >= 0; --i) {
      startEdit(exprs_[i].id);
      auto it = rows_.find(exprs_[i].id);
      if (it != rows_.end() && it->second.editor)
        it->second.editor->setCursorPosition(it->second.editor->text().size());
      return;
    }
    for (int i = 0; i < (int)exprs_.size(); ++i) {
      startEdit(exprs_[i].id);
      return;
    }
  }

  // 输入即渲染/绘图 (Desmos): 不按回车也实时解析表达式并刷新画布
  void livePreview(int id) {
    if (editingId_ != id) return;
    auto it = rows_.find(id);
    if (it == rows_.end() || !it->second.editor) return;
    const QString text = it->second.editor->text().trimmed();
    for (Expr& e : exprs_) if (e.id == id) { e.latex = text; break; }
    const size_t nBefore = exprs_.size();
    liveEditing_ = true;
    rebuild();
    liveEditing_ = false;
    if (exprs_.size() > nBefore) exprs_.resize(nBefore);
    graph_->markDirty();
  }

  void cancelEdit(int id) {
    if (editingId_ != id) return;
    editingId_ = -1;
    activeEditor_ = nullptr;
    for (Expr& e : exprs_) if (e.id == id) { e.latex = editOrigLatex_; break; }
    rebuild();
    rebuildRows();
    refreshRowLabels();
    graph_->markDirty();
  }

  void commitEdit(int id, bool enterPressed) {
    if (editingId_ != id) return;
    editingId_ = -1;
    activeEditor_ = nullptr;
    QString text;
    auto it = rows_.find(id);
    if (it != rows_.end() && it->second.editor) text = it->second.editor->text().trimmed();
    int pos = -1;
    for (int i = 0; i < (int)exprs_.size(); ++i) if (exprs_[i].id == id) { pos = i; break; }
    if (pos >= 0) {
      if (text.isEmpty()) exprs_.erase(exprs_.begin() + pos);
      else exprs_[pos].latex = text;
    }
    rebuild();
    rebuildRows();
    refreshRowLabels();
    if (enterPressed) {
      Expr ne;
      ne.id = nextId_++;
      ne.latex = QString();
      ne.color = palette()[exprs_.size() % paletteCount()];
      if (pos >= 0 && pos + 1 <= (int)exprs_.size()) exprs_.insert(exprs_.begin() + pos + 1, ne);
      else exprs_.push_back(ne);
      rebuildRows();
      refreshRowLabels();
      startEdit(ne.id);
    }
    graph_->markDirty();
  }

  void insertAtCursor(const QString& ins, bool backspace) {
    MathEdit* ed = activeEditor_;
    if (!ed || !ed->isVisible()) {
      ensureNewRow();
      ed = activeEditor_;
    }
    if (!ed) return;
    if (backspace) { ed->backspace(); ed->setFocus(); return; }
    ed->insert(ins);
    ed->setFocus();
  }

  void pressEnter() {
    if (editingId_ >= 0) commitEdit(editingId_, true);
    else ensureNewRow();
  }

  void pickColor(int id) {
    QColor cur;
    for (const Expr& e : exprs_) if (e.id == id) cur = e.color;
    // 允许自定义颜色: 调色板 + 自定义
    QColor c = QColorDialog::getColor(cur, this, QString::fromUtf8("自定义颜色 (Desmos 自定义色)"),
                                      QColorDialog::ShowAlphaChannel);
    if (!c.isValid()) return;
    c.setAlpha(255);
    for (Expr& e : exprs_) if (e.id == id) e.color = c;
    rebuildPlotItems();
    rebuildRows();
    refreshRowLabels();
    graph_->markDirty();
  }

  // ---- 预设示例 ----
  void loadPreset(int idx) {
    editingId_ = -1; activeEditor_ = nullptr;
    exprs_.clear();
    nextId_ = 1;
    QStringList list;
    switch (idx) {
      case 0:
        list << QStringLiteral("y=x^2-2")
             << QStringLiteral("x^2+y^2=25")
             << QStringLiteral("y<x^2-2\\left\\{y>-4\\right\\}")
             << QStringLiteral("(2,4)");
        break;
      case 1:
        list << QStringLiteral("y=\\int_{0}^{x} \\sin(t)\\,dt")
             << QStringLiteral("y=\\int_{0}^{x} t^2\\,dt")
             << QStringLiteral("\\int_{0}^{1} \\sin(x)\\,dx");
        break;
      case 2:
        list << QStringLiteral("(3\\cos(t),2\\sin(t))")
             << QStringLiteral("r=2\\sin(3\\theta)")
             << QStringLiteral("(\\cos(t),\\sin(t))");
        break;
      case 3:
        list << QStringLiteral("y=normalpdf(x,0,1)")
             << QStringLiteral("y<normalpdf(x,0,1)")
             << QStringLiteral("y=normalcdf(x,0,1)")
             << QStringLiteral("y=binomialpmf(10,x,0.5)");
        break;
      case 4:
        list << QStringLiteral("a=1")
             << QStringLiteral("y=a\\cdot x^2")
             << QStringLiteral("a\\to a+0.1");
        break;
      case 5:
        list << QStringLiteral("A[[1,2],[3,4]]")
             << QStringLiteral("B[[2,0],[1,2]]")
             << QStringLiteral("A\\cdot B")
             << QStringLiteral("det(A)")
             << QStringLiteral("A^{-1}")
             << QStringLiteral("transpose(A)")
             << QStringLiteral("rref(A)");
        break;
      case 6:
        list << QStringLiteral("f(x)=x^3-3x")
             << QStringLiteral("y=f(x)")
             << QStringLiteral("y=x^2\\text{ with }x=2")
             << QStringLiteral("L=[1,2,3,4,5]")
             << QStringLiteral("[(1,2),(2,4),(3,6),(4,8)]");
        break;
      case 7:
        list << QStringLiteral("L=[3,1,2,5,4]")
             << QStringLiteral("sort(L)")
             << QStringLiteral("L[2...4]")
             << QStringLiteral("mean(L)")
             << QStringLiteral("stdev(L)")
             << QStringLiteral("(L,L^2)")
             << QStringLiteral("A[[1,2],[3,4]]")
             << QStringLiteral("det(A)")
             << QStringLiteral("A^T")
             << QStringLiteral("A[1...2,2]")
             << QStringLiteral("#33")
             << QStringLiteral("normaldist(0,1).cdf(1)")
             << QStringLiteral("binomialdist(10,0.5).pdf(5)")
             << QStringLiteral("f(x)=x^3-3x")
             << QStringLiteral("f'(2)")
             << QStringLiteral("y=f'(x)");
        break;
    }
    for (int i = 0; i < list.size(); ++i)
      addExpression(list[i], palette()[i % paletteCount()]);
    rebuild();
    rebuildRows();
    refreshRowLabels();
    graph_->vp = mt::Viewport{-10, 10, -6.5, 6.5};
    graph_->markDirty();
  }

  // ---- 存档 (LaTeX 字符串) ----
  void saveFile() {
    const QString path = QFileDialog::getSaveFileName(this, QString::fromUtf8("保存表达式"),
        QString(), QString::fromUtf8("Desmos离线复刻版存档 (*.mtb);;JSON (*.json)"));
    if (path.isEmpty()) return;
    QJsonArray arr;
    for (const Expr& e : exprs_) {
      QJsonObject o;
      o["latex"] = e.latex;
      o["color"] = e.color.name();
      o["visible"] = e.visible;
      if (e.isSlider) {
        QJsonObject s;
        s["name"] = e.varName; s["min"] = e.sMin; s["max"] = e.sMax; s["value"] = e.sVal;
        o["slider"] = s;
      }
      arr.append(o);
    }
    QJsonObject root;
    root["version"] = 1;
    root["expressions"] = arr;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) { QMessageBox::warning(this, QString::fromUtf8("保存"), QString::fromUtf8("无法写入文件")); return; }
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (f.write(bytes) != bytes.size() || !f.flush()) {
      QMessageBox::warning(this, QString::fromUtf8("保存"), QString::fromUtf8("写入文件失败"));
      return;
    }
    f.close();
    statusBar()->showMessage(QString::fromUtf8("已保存: ") + path, 3000);
  }

  void openFile() {
    const QString path = QFileDialog::getOpenFileName(this, QString::fromUtf8("打开表达式"),
        QString(), QString::fromUtf8("Desmos离线复刻版存档 (*.mtb *.json);;所有文件 (*)"));
    if (path.isEmpty()) return;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return;
    if (f.size() > kMaxMtbFileBytes) {
      QMessageBox::warning(this, QString::fromUtf8("打开"), QString::fromUtf8("存档文件过大 (上限 16 MiB)"));
      return;
    }
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
      QMessageBox::warning(this, QString::fromUtf8("打开"), QString::fromUtf8("存档格式无效"));
      return;
    }
    const QJsonArray arr = doc.object()["expressions"].toArray();
    editingId_ = -1; activeEditor_ = nullptr;
    exprs_.clear();
    nextId_ = 1;
    const int maxN = std::min((int)arr.size(), kMaxMtbExprs);
    for (int ai = 0; ai < maxN; ++ai) {
      const QJsonObject o = arr[ai].toObject();
      Expr e;
      e.id = nextId_++;
      e.latex = o["latex"].toString().left(kMaxLatexChars);
      e.color = QColor(o["color"].toString("#2d70b3"));
      if (!e.color.isValid()) e.color = QColor("#2d70b3");
      e.visible = o["visible"].toBool(true);
      if (o.contains("slider")) {
        const QJsonObject s = o["slider"].toObject();
        e.isSlider = true; e.varName = s["name"].toString().left(64);
        e.sMin = s["min"].toDouble(-10); e.sMax = s["max"].toDouble(10); e.sVal = s["value"].toDouble(1); e.sDefVal = e.sVal;
        if (!std::isfinite(e.sMin) || !std::isfinite(e.sMax) || !std::isfinite(e.sVal) || !(e.sMin < e.sMax)) {
          e.sMin = -10; e.sMax = 10; e.sVal = std::isfinite(e.sVal) ? std::max(-10.0, std::min(10.0, e.sVal)) : 1.0;
          e.sDefVal = e.sVal;
        } else {
          e.sVal = std::max(e.sMin, std::min(e.sMax, e.sVal));
          e.sDefVal = e.sVal;
        }
      }
      exprs_.push_back(e);
    }
    rebuild();
    rebuildRows();
    refreshRowLabels();
    graph_->markDirty();
  }

  void exportPng() {
    const QString path = QFileDialog::getSaveFileName(this, QString::fromUtf8("导出 PNG"), QString(),
        QString::fromUtf8("PNG 图像 (*.png)"));
    if (path.isEmpty()) return;
    graph_->renderImage();
    if (graph_->img.save(path)) statusBar()->showMessage(QString::fromUtf8("已导出: ") + path, 3000);
  }
};

// 自动线程测试 (供主入口「自动测试」按钮调用): 在合成表达式网格上实测 1/2/4/... 线程耗时
static int runAutotuneCli() {
  std::string err;
  auto root = mt::parseLatex("sin(x)*cos(y)+sqrt(x*x+y*y)+exp(-(x*x+y*y)/4)", &err);
  if (!root) { fprintf(stderr, "error: autotune 表达式解析失败: %s\n", err.c_str()); return 1; }
  mt::Program prog;
  if (!mt::compile(root, &prog, &err)) { fprintf(stderr, "error: autotune 编译失败: %s\n", err.c_str()); return 1; }
  std::vector<mt::Program> progs;
  progs.push_back(prog);
  auto eng = mt::makeCpuEngine();
  if (!eng) { fprintf(stderr, "error: --autotune 仅 CPU 引擎支持\n"); return 1; }
  eng->setPrograms(&progs);
  int procs = (int)std::thread::hardware_concurrency();
  if (procs < 1) procs = 1;
  if (procs > 1024) procs = 1024;
  std::vector<int> cands;
  for (int t = 1; t <= procs; t *= 2) cands.push_back(t);
  if (cands.empty() || cands.back() != procs) cands.push_back(procs);
  constexpr int W = 256, H = 256;
  std::vector<double> out((size_t)W * H);
  mt::Viewport vp;
  int bestT = 1;
  double bestMs = 1e30;
  for (int t : cands) {
#ifdef _OPENMP
    omp_set_num_threads(t);
#endif
    eng->evalGrid(0, vp, W, H, out.data());   // 预热
    double ms = 1e30;
    for (int r = 0; r < 4; ++r) {
      auto t0 = std::chrono::steady_clock::now();
      eng->evalGrid(0, vp, W, H, out.data());
      auto t1 = std::chrono::steady_clock::now();
      ms = std::min(ms, std::chrono::duration<double, std::milli>(t1 - t0).count());
    }
    printf("CPU auto: threads=%d  grid=%.3f ms\n", t, ms);
    fflush(stdout);
    if (ms < bestMs) { bestMs = ms; bestT = t; }
  }
  printf("CPU auto: selected %d threads (grid=%.3f ms)\n", bestT, bestMs);
  printf("CPU_AUTOTUNE_THREADS=%d\n", bestT);
  fflush(stdout);
  return 0;
}

int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) {
    if (!strcmp(argv[i], "--autotune")) return runAutotuneCli();
  }
  QApplication app(argc, argv);
  mt::MathRenderer::loadFonts();
  {
    const QStringList fams = QFontDatabase().families();
    QString uiFamily = fams.contains(QStringLiteral("Lato")) ? QStringLiteral("Lato") : QStringLiteral("Segoe UI");
    if (!fams.contains(uiFamily)) uiFamily = QStringLiteral("Microsoft YaHei UI");
    QFont f(uiFamily, 9);
    f.setFamilies({uiFamily, QStringLiteral("Segoe UI"), QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Microsoft YaHei")});
    f.setHintingPreference(QFont::PreferDefaultHinting);
    app.setFont(f);
  }
  app.setStyleSheet(QStringLiteral(
      "QMainWindow { background: #ffffff; }"
      "QWidget { font-family: 'Lato', 'Segoe UI', 'Microsoft YaHei UI', 'Microsoft YaHei', 'Noto Sans', sans-serif; }"
      "QComboBox { padding: 4px 8px; border: 1px solid #c3cad4; border-radius: 6px; background: white; }"
      "QStatusBar { background: #f3f4f6; color: #374151; }"));
  QString shot;
  int preset = -1;
  int editRow = -1;
  int actionSteps = -1;
  QStringList exprList, keySeq;
  QString typeText;
  for (int i = 1; i < argc; ++i) {
    if (!strcmp(argv[i], "--screenshot") && i + 1 < argc) shot = QString::fromLocal8Bit(argv[++i]);
    else if (!strcmp(argv[i], "--preset")) {
      double v = 0;
      if (i + 1 >= argc || !ps::parse_bounded_arg(argv[++i], 0.0, 7.0, v) || v != (double)(long long)v) {
        fprintf(stderr, "error: --preset 需为 0~7 的整数\n"); return 1;
      }
      preset = (int)v;
    }
    else if (!strcmp(argv[i], "--expr") && i + 1 < argc) {
      if (exprList.size() < kMaxMtbExprs) exprList << QString::fromLocal8Bit(argv[++i]).left(kMaxLatexChars);
      else ++i;
    }
    else if (!strcmp(argv[i], "--type") && i + 1 < argc) typeText = QString::fromLocal8Bit(argv[++i]).left(kMaxLatexChars);
    else if (!strcmp(argv[i], "--edit-row")) {
      double v = 0;
      if (i + 1 >= argc || !ps::parse_bounded_arg(argv[++i], 0.0, 9999.0, v) || v != (double)(long long)v) {
        fprintf(stderr, "error: --edit-row 需为 0~9999 的整数\n"); return 1;
      }
      editRow = (int)v;
    }
    else if (!strcmp(argv[i], "--key") && i + 1 < argc) {
      if (keySeq.size() < 1000) keySeq << QString::fromLocal8Bit(argv[++i]);
      else ++i;
    }
    else if (!strcmp(argv[i], "--action-steps")) {
      double v = 0;
      if (i + 1 >= argc || !ps::parse_bounded_arg(argv[++i], 0.0, 10000.0, v) || v != (double)(long long)v) {
        fprintf(stderr, "error: --action-steps 需为 0~10000 的整数\n"); return 1;
      }
      actionSteps = (int)v;
    }
    else if (!strcmp(argv[i], "--threads")) {
      double v = 0;
      if (i + 1 >= argc || !ps::parse_bounded_arg(argv[++i], 1.0, 1024.0, v) || v != (double)(long long)v) {
        fprintf(stderr, "error: --threads 需为 1~1024 的整数\n"); return 1;
      }
#ifdef _OPENMP
      omp_set_num_threads((int)v);
#endif
    }
  }
  const QString exeName = QString::fromLocal8Bit(argv[0]).toLower();
  const bool defaultCpu = exeName.contains(QStringLiteral("-cpu"));
  MainWindow w(defaultCpu);
  if (!exprList.isEmpty()) w.setExpressions(exprList);
  else if (preset >= 0) w.showPreset(preset);
  w.show();
  if (editRow >= 0) w.testEditRow(editRow);
  for (const QString& k : keySeq) w.pressKey(k);
  if (!typeText.isEmpty()) w.simulateTyping(typeText);
  if (actionSteps > 0) w.testRunActions(actionSteps);
  if (!shot.isEmpty()) {
    QTimer::singleShot(700, [&]() {
      w.grab().save(shot);
      app.quit();
    });
  }
  return app.exec();
}
