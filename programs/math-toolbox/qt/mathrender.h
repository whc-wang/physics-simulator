#pragma once
// Desmos离线复刻版 · LaTeX 数学表达式排版渲染器 (QPainter)
// 支持分式、根号、上下标、积分/求和/连乘、矩阵、希腊字母与常见运算符；
// 使用随程序分发的 KaTeX 字体 (Computer Modern 风格, 与 Desmos 数学排版一致)。
#include <QColor>
#include <QFont>
#include <QPainter>
#include <QRectF>
#include <QSizeF>
#include <QString>

namespace mt {

class MathRenderer {
public:
  // 从 exe 同目录 fonts/ 加载 KaTeX / Lato 字体 (启动时调用一次)
  static bool loadFonts();
  static QString mathFamily();
  static QFont mathFont(double px, bool italic = false);

  // 测量 (宽、高) 及基线位置 (ascent)
  static QSizeF measure(const QString& latex, double px, double* ascent = nullptr);

  // 以 baseline 左端点为原点绘制
  static void draw(QPainter& p, const QPointF& baselineLeft, const QString& latex,
                   const QColor& color, double px);

  // 在矩形内绘制: 过宽/过高时等比缩放并垂直居中
  static void drawFitted(QPainter& p, const QRectF& rect, const QString& latex,
                         const QColor& color, double px);
};

} // namespace mt
