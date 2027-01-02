// Desmos离线复刻版 · 绘图渲染实现
#include "plot.h"
#include <QPainter>
#include <QPainterPath>
#include <QFontMetrics>
#include <cmath>
#include <algorithm>

namespace mt {

static const double kPi = 3.14159265358979323846;

double Plotter::niceStep(double range, int targetTicks) {
  if (!(range > 0) || targetTicks <= 0) return 1.0;
  const double raw = range / targetTicks;
  const double mag = std::pow(10.0, std::floor(std::log10(raw)));
  const double norm = raw / mag;
  double step;
  if (norm <= 1.0) step = 1.0;
  else if (norm <= 2.0) step = 2.0;
  else if (norm <= 5.0) step = 5.0;
  else step = 10.0;
  return step * mag;
}

QPointF Plotter::worldToPixel(const Viewport& vp, int w, int h, double x, double y) {
  const double px = (x - vp.xmin) / (vp.xmax - vp.xmin) * w;
  const double py = (vp.ymax - y) / (vp.ymax - vp.ymin) * h;
  return QPointF(px, py);
}

void Plotter::drawGrid(QPainter& p, const Viewport& vp, int w, int h, bool dark) {
  const double xr = vp.xmax - vp.xmin, yr = vp.ymax - vp.ymin;
  if (!(xr > 0) || !(yr > 0)) return;
  const double stepX = niceStep(xr, std::max(4, w / 110));
  const double stepY = niceStep(yr, std::max(3, h / 90));
  const QColor minor = dark ? QColor(255, 255, 255, 18) : QColor(0, 0, 0, 18);
  const QColor major = dark ? QColor(255, 255, 255, 42) : QColor(0, 0, 0, 42);
  const QColor axis  = dark ? QColor(230, 230, 230, 200) : QColor(30, 30, 30, 220);
  const QColor text  = dark ? QColor(200, 200, 200, 220) : QColor(70, 70, 70, 230);

  p.setRenderHint(QPainter::Antialiasing, false);
  // 次网格 (每主格 5 等分)
  p.setPen(QPen(minor, 1.0));
  const double subX = stepX / 5.0, subY = stepY / 5.0;
  if (subX * w / xr > 6.0) {
    for (double x = std::ceil(vp.xmin / subX) * subX; x <= vp.xmax; x += subX) {
      const double px = (x - vp.xmin) / xr * w;
      p.drawLine(QPointF(px, 0), QPointF(px, h));
    }
  }
  if (subY * h / yr > 6.0) {
    for (double y = std::ceil(vp.ymin / subY) * subY; y <= vp.ymax; y += subY) {
      const double py = (vp.ymax - y) / yr * h;
      p.drawLine(QPointF(0, py), QPointF(w, py));
    }
  }
  // 主网格
  p.setPen(QPen(major, 1.0));
  for (double x = std::ceil(vp.xmin / stepX) * stepX; x <= vp.xmax; x += stepX) {
    const double px = (x - vp.xmin) / xr * w;
    p.drawLine(QPointF(px, 0), QPointF(px, h));
  }
  for (double y = std::ceil(vp.ymin / stepY) * stepY; y <= vp.ymax; y += stepY) {
    const double py = (vp.ymax - y) / yr * h;
    p.drawLine(QPointF(0, py), QPointF(w, py));
  }
  // 坐标轴
  p.setPen(QPen(axis, 1.6));
  double axisY = (vp.ymax - 0.0) / yr * h;
  double axisX = (0.0 - vp.xmin) / xr * w;
  if (axisY >= 0 && axisY <= h) p.drawLine(QPointF(0, axisY), QPointF(w, axisY));
  if (axisX >= 0 && axisX <= w) p.drawLine(QPointF(axisX, 0), QPointF(axisX, h));

  // 刻度标签
  p.setPen(text);
  QFont f = p.font(); f.setPointSize(8); p.setFont(f);
  const QFontMetrics fm(f);
  auto fmt = [&](double v) -> QString {
    if (std::fabs(v) < stepX * 1e-6) return QStringLiteral("0");
    if (std::fabs(v) >= 1e5 || (std::fabs(v) < 1e-3 && v != 0)) return QString::number(v, 'g', 3);
    return QString::number(v, 'g', 6);
  };
  const bool showX = axisY >= 0 && axisY <= h - 14;
  const bool showY = axisX >= 14 && axisX <= w;
  const double yBase = showX ? axisY : (vp.ymin < 0 ? h - 4.0 : 12.0);
  const double xBase = showY ? axisX : (vp.xmin < 0 ? 4.0 : w - 30.0);
  for (double x = std::ceil(vp.xmin / stepX) * stepX; x <= vp.xmax; x += stepX) {
    if (std::fabs(x) < stepX * 1e-6) continue;
    const double px = (x - vp.xmin) / xr * w;
    const QString s = fmt(x);
    p.drawText(QPointF(px - fm.horizontalAdvance(s) * 0.5, yBase + (axisY >= h - 14 ? -3.0 : 12.0)), s);
  }
  for (double y = std::ceil(vp.ymin / stepY) * stepY; y <= vp.ymax; y += stepY) {
    if (std::fabs(y) < stepY * 1e-6) continue;
    const double py = (vp.ymax - y) / yr * h;
    const QString s = fmt(y);
    p.drawText(QPointF(xBase - fm.horizontalAdvance(s) - 4.0, py + fm.ascent() * 0.35), s);
  }
  if (showX && showY) p.drawText(QPointF(axisX - fm.horizontalAdvance(QStringLiteral("0")) - 4.0, axisY + 12.0), QStringLiteral("0"));
}

void Plotter::drawExplicit(QPainter& p, const Viewport& vp, int w, int h, const PlotItem& it) {
  if (!engine_ || it.progIdx < 0) return;
  const int count = std::max(w, 2);
  ys_.assign((size_t)count, NAN);
  engine_->evalExplicit(it.progIdx, vp, count, ys_.data());
  const double dx = (vp.xmax - vp.xmin) / (count > 1 ? count - 1 : 1);
  const double yr = vp.ymax - vp.ymin;
  const double pxPerY = h / yr;
  const double jumpLimit = 4.0 * h;   // 像素跳变过大视为间断/渐近线

  QPainterPath path;
  bool pen = false;
  double lastPy = 0, lastPx = 0;
  auto flush = [&]() { pen = false; };
  for (int i = 0; i < count; ++i) {
    const double y = ys_[i];
    const double x = vp.xmin + i * dx;
    const double px = (x - vp.xmin) / (vp.xmax - vp.xmin) * w;
    const double py = (vp.ymax - y) / yr * h;
    if (!std::isfinite(y) || py < -1e7 || py > 1e7) { flush(); continue; }
    if (!pen) { path.moveTo(px, py); pen = true; }
    else {
      if (std::fabs(py - lastPy) > jumpLimit) { path.moveTo(px, py); }
      else path.lineTo(px, py);
    }
    lastPx = px; lastPy = py;
  }
  QPen penLine(it.color, it.kind == PlotKind::Explicit ? 2.2 : 2.0);
  penLine.setCapStyle(Qt::RoundCap);
  penLine.setJoinStyle(Qt::RoundJoin);
  p.setPen(penLine);
  p.setBrush(Qt::NoBrush);
  p.save();
  p.setClipRect(0, 0, w, h);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.drawPath(path);
  p.restore();
  (void)lastPx;
}

void Plotter::drawImplicit(QPainter& p, const Viewport& vp, int w, int h, const PlotItem& it, bool shade) {
  if (!engine_ || it.progIdx < 0) return;
  // 网格分辨率: 着色取 1/2 像素精度, 等值线取 min(w, 560)
  const int gw = std::min(std::max(w, 64), 560);
  const int gh = std::max(64, (int)std::lround((double)gw * h / std::max(w, 1)));
  const int ghh = std::min(gh, 560);
  field_.assign((size_t)gw * ghh, NAN);
  Viewport gvp = vp;
  engine_->evalGrid(it.progIdx, gvp, gw, ghh, field_.data());
  const double dxw = (vp.xmax - vp.xmin) / (gw - 1);
  const double dyw = (vp.ymax - vp.ymin) / (ghh - 1);
  const double sx = (double)w / gw, sy = (double)h / ghh;

  if (shade) {
    // 不等式填充: 逐像素行精确映射到网格 (无重叠/缝隙)
    p.save();
    p.setRenderHint(QPainter::Antialiasing, false);
    QColor fill = it.color; fill.setAlpha(56);
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    for (int y = 0; y < h; ++y) {
      int j = (int)std::lround((double)y * (ghh - 1) / std::max(1, h - 1));
      j = std::max(0, std::min(ghh - 1, j));
      const double* row = &field_[(size_t)j * gw];
      int runStart = -1;
      for (int x = 0; x <= w; ++x) {
        const int i = std::min(gw - 1, (int)((double)x * gw / std::max(1, w)));
        const bool on = x < w && std::isfinite(row[i]) && row[i] > 0.5;
        if (on && runStart < 0) runStart = x;
        else if (!on && runStart >= 0) {
          p.fillRect(QRect(runStart, y, x - runStart, 1), fill);
          runStart = -1;
        }
      }
    }
    p.restore();
  }

  if (!shade) {
    // marching squares: 找 F=0 等值线
    QPainterPath path;
    auto interp = [](double a, double b) { return (std::fabs(b - a) < 1e-300) ? 0.5 : a / (a - b); };
    for (int j = 0; j < ghh - 1; ++j) {
      for (int i = 0; i < gw - 1; ++i) {
        const double v00 = field_[(size_t)j * gw + i];
        const double v10 = field_[(size_t)j * gw + i + 1];
        const double v01 = field_[(size_t)(j + 1) * gw + i];
        const double v11 = field_[(size_t)(j + 1) * gw + i + 1];
        if (!std::isfinite(v00) || !std::isfinite(v10) || !std::isfinite(v01) || !std::isfinite(v11)) continue;
        const int mask = (v00 > 0 ? 1 : 0) | (v10 > 0 ? 2 : 0) | (v11 > 0 ? 4 : 0) | (v01 > 0 ? 8 : 0);
        if (mask == 0 || mask == 15) continue;
        const double x0 = (i) * dxw + vp.xmin, x1 = (i + 1) * dxw + vp.xmin;
        const double y0 = vp.ymax - (j + 1) * dyw, y1 = vp.ymax - j * dyw;
        QPointF eTop, eBot, eLeft, eRight;
        bool hasTop = false, hasBot = false, hasLeft = false, hasRight = false;
        if ((v00 > 0) != (v10 > 0)) { eTop = QPointF(x0 + interp(v00, v10) * dxw, y1); hasTop = true; }
        if ((v01 > 0) != (v11 > 0)) { eBot = QPointF(x0 + interp(v01, v11) * dxw, y0); hasBot = true; }
        if ((v00 > 0) != (v01 > 0)) { eLeft = QPointF(x0, y1 - interp(v00, v01) * dyw); hasLeft = true; }
        if ((v10 > 0) != (v11 > 0)) { eRight = QPointF(x1, y1 - interp(v10, v11) * dyw); hasRight = true; }
        auto addSeg = [&](const QPointF& a, const QPointF& b) {
          path.moveTo(worldToPixel(vp, w, h, a.x(), a.y()));
          path.lineTo(worldToPixel(vp, w, h, b.x(), b.y()));
        };
        // 依据 mask 连接交点 (鞍点按中心值区分)
        QPointF pts[4]; int n = 0;
        if (hasTop) pts[n++] = eTop;
        if (hasRight) pts[n++] = eRight;
        if (hasBot) pts[n++] = eBot;
        if (hasLeft) pts[n++] = eLeft;
        if (n == 2) addSeg(pts[0], pts[1]);
        else if (n == 4) {
          const double vc = 0.25 * (v00 + v10 + v01 + v11);
          if ((vc > 0) == (v00 > 0)) { addSeg(eTop, eRight); addSeg(eBot, eLeft); }
          else { addSeg(eTop, eLeft); addSeg(eBot, eRight); }
        }
      }
    }
    p.save();
    p.setClipRect(0, 0, w, h);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(it.color, 2.0));
    p.drawPath(path);
    p.restore();
  }
}

void Plotter::drawParametric(QPainter& p, const Viewport& vp, int w, int h, const PlotItem& it) {
  if (!engine_ || it.progIdx < 0 || it.progIdx2 < 0) return;
  const int count = std::max(400, std::min(2048, w * 2));
  ys_.assign((size_t)count, NAN);
  ys2_.assign((size_t)count, NAN);
  Viewport tvp;
  tvp.xmin = 0.0; tvp.xmax = 2.0 * kPi;
  engine_->evalExplicit(it.progIdx, tvp, count, ys_.data());
  engine_->evalExplicit(it.progIdx2, tvp, count, ys2_.data());
  QPainterPath path;
  bool pen = false;
  for (int i = 0; i < count; ++i) {
    const double t = tvp.xmin + i * (tvp.xmax - tvp.xmin) / (count - 1);
    double x = ys_[i], y = ys2_[i];
    if (!std::isfinite(x) || !std::isfinite(y)) { pen = false; continue; }
    if (it.polar) {
      const double r = x;
      x = r * std::cos(t);
      y = r * std::sin(t);
    }
    const QPointF pt = worldToPixel(vp, w, h, x, y);
    if (!pen) { path.moveTo(pt); pen = true; } else path.lineTo(pt);
  }
  p.save();
  p.setClipRect(0, 0, w, h);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(QPen(it.color, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  p.drawPath(path);
  p.restore();
}

void Plotter::drawPoints(QPainter& p, const Viewport& vp, int w, int h, const PlotItem& it) {
  p.save();
  p.setClipRect(0, 0, w, h);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(QPen(it.color.darker(130), 1.2));
  p.setBrush(it.color);
  for (const auto& pt : it.points) {
    if (!std::isfinite(pt.first) || !std::isfinite(pt.second)) continue;
    const QPointF c = worldToPixel(vp, w, h, pt.first, pt.second);
    p.drawEllipse(c, 4.2, 4.2);
  }
  p.restore();
}

QImage Plotter::render(const Viewport& vp, int w, int h, const std::vector<PlotItem>& items,
                       bool showGrid, bool dark) {
  QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
  img.fill(dark ? QColor(22, 24, 30) : QColor(255, 255, 255));
  if (w <= 0 || h <= 0) return img;
  QPainter p(&img);
  if (showGrid) drawGrid(p, vp, w, h, dark);
  for (const PlotItem& it : items) {
    if (!it.visible) continue;
    switch (it.kind) {
      case PlotKind::Explicit:
      case PlotKind::Polar:
        drawExplicit(p, vp, w, h, it);
        break;
      case PlotKind::Implicit:
        drawImplicit(p, vp, w, h, it, false);
        break;
      case PlotKind::Inequality:
        drawImplicit(p, vp, w, h, it, true);
        break;
      case PlotKind::Parametric:
        drawParametric(p, vp, w, h, it);
        break;
      case PlotKind::Point:
        drawPoints(p, vp, w, h, it);
        break;
      default:
        break;
    }
  }
  p.end();
  return img;
}

} // namespace mt
