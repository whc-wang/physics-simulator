#pragma once
// Desmos离线复刻版 · 绘图渲染 (网格/坐标轴、显式曲线、隐函数等值线、不等式着色、参数/极坐标、点)
#include "engine.h"
#include <QColor>
#include <QImage>
#include <QString>
#include <vector>

namespace mt {

struct PlotItem {
  int progIdx = -1;          // 主程序索引 (显式 y=f(x) / 隐式 F(x,y) / 不等式条件)
  int progIdx2 = -1;         // 参数方程 y(t) 或极坐标 r(theta) 的第二个程序
  PlotKind kind = PlotKind::Invalid;
  QColor color = QColor(70, 130, 220);
  bool visible = true;
  bool shade = false;        // 不等式填充 / 曲线下面积
  bool polar = false;
  QString label;
  std::vector<std::pair<double, double>> points;  // 散点/列表点
};

class Plotter {
public:
  void setEngine(Engine* e) { engine_ = e; }
  Engine* engine() const { return engine_; }

  // 将 items 绘制到 size 为 w x h 的图像 (视口 vp)
  QImage render(const Viewport& vp, int w, int h, const std::vector<PlotItem>& items,
                bool showGrid = true, bool dark = false);

  static double niceStep(double range, int targetTicks);
  static QPointF worldToPixel(const Viewport& vp, int w, int h, double x, double y);

private:
  void drawGrid(QPainter& p, const Viewport& vp, int w, int h, bool dark);
  void drawExplicit(QPainter& p, const Viewport& vp, int w, int h, const PlotItem& it);
  void drawImplicit(QPainter& p, const Viewport& vp, int w, int h, const PlotItem& it, bool shade);
  void drawParametric(QPainter& p, const Viewport& vp, int w, int h, const PlotItem& it);
  void drawPoints(QPainter& p, const Viewport& vp, int w, int h, const PlotItem& it);

  Engine* engine_ = nullptr;
  std::vector<double> field_;   // 复用的网格缓冲
  std::vector<double> ys_, ys2_;
};

} // namespace mt
