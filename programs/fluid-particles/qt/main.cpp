// 流体力学（粒子模拟）· Qt5 + CUDA / CPU PBF 流体
// 渲染: 连续液面 (标量密度场等值面 + 高光/浪花) 或软粒子模式; 交互: 搅动 / 添加粒子 / 平移 / 缩放
#include <QApplication>
#include <QWidget>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QGridLayout>
#include <QSplitter>
#include <QSlider>
#include <QLabel>
#include <QPushButton>
#include <QCheckBox>
#include <QTimer>
#include <QElapsedTimer>
#include <QPainter>
#include <QPixmap>
#include <QPen>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QKeyEvent>
#include <QImage>
#include <QFileInfo>
#include <QDir>
#include <QMessageBox>
#include <QColor>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <cerrno>
#include <vector>
#include <algorithm>
#include <array>
#include <functional>
#include <cstdint>
#include <random>
#include <chrono>
#ifdef _OPENMP
#include <omp.h>
#endif
#include <cstdlib>
#include <thread>
#include "sim.h"
#include "ps_common.h"

// ---- 命令行选项 ----
static bool g_benchMode = false;
static double g_benchSecs = 2.0;
static bool g_autotune = false;
static bool g_nowindow = false;
static const char* g_png = nullptr;
static bool g_profile = false;
static int g_preset = 0;
static int g_cpuThreads = 0;
static bool g_cpuThreadsAuto = false;

// ---- 界面共享参数 ----
struct Params {
  float gravity = 9.8f;      // 重力加速度 (正=向下)
  float viscosity = 0.08f;   // XSPH 黏性
  float restitution = 0.55f; // 壁面弹性系数
  float ior = 1.333f;        // 折射率 (水 ≈ 1.333)
  float transmittance = 0.40f; // 透光度 (Beer-Lambert 吸收)
  float timeScale = 1.0f;    // 时间流速
  float zoom = 1.0f;         // 视野缩放
  float viewX = 0.f, viewY = 0.f;
  int iterations = 3;        // PBF 约束迭代次数
  int preset = 0;
  bool paused = false;
  bool liquidSurface = true; // 连续液面渲染 (false=软粒子模式)
};
static Params* g_P = nullptr;

// ---- 性能剖析: 各阶段耗时 EMA + 实际利用率 ----
struct Prof {
  bool enabled = false;
  double phys = 0, bg = 0, fill = 0, splat = 0, prep = 0, kernel = 0, edt = 0, blur = 0, shade = 0, sprite = 0, paint = 0, wall = 0;
  int frames = 0, emaFrames = 0;
  double ema(double old, double v) { return emaFrames == 0 ? v : old * 0.85 + v * 0.15; }
  void add(const char* name, double v) {
    double* slot = nullptr;
    if (!strcmp(name,"phys")) slot=&phys; else if (!strcmp(name,"bg")) slot=&bg;
    else if (!strcmp(name,"fill")) slot=&fill; else if (!strcmp(name,"splat")) slot=&splat;
    else if (!strcmp(name,"edt")) slot=&edt; else if (!strcmp(name,"blur")) slot=&blur;
    else if (!strcmp(name,"shade")) slot=&shade; else if (!strcmp(name,"sprite")) slot=&sprite;
    else if (!strcmp(name,"paint")) slot=&paint; else if (!strcmp(name,"wall")) slot=&wall;
    if (slot) *slot = ema(*slot, v);
  }
  void report() {
    const auto pct = [](double v, double total) { return total > 1e-6 ? 100.0 * v / total : 0.0; };
    const double render = bg + fill + splat + edt + blur + shade + sprite;
    const double cpuPhys = sim::cpu_engine() ? phys * std::max(1, sim::threads()) : phys;
    fprintf(stderr,
      "[PROF] wall=%.2fms phys=%.2fms paint=%.2fms (bg=%.2f fill=%.2f splat=%.2f edt=%.2f blur=%.2f shade=%.2f spray=%.2f)\n"
      "       paint/wall=%.0f%% | stage share: bg=%.0f%% fill=%.0f%% splat=%.0f%% edt=%.0f%% blur=%.0f%% shade=%.0f%% spray=%.0f%%\n"
      "       util: phys-cores=%.0f%% render=%.0f%% total-cores=%.0f%% idle=%.0f%% (engine=%s threads=%d)\n",
      wall, phys, paint, bg, fill, splat, edt, blur, shade, sprite,
      pct(paint, wall), pct(bg,paint), pct(fill,paint), pct(splat,paint),
      pct(edt,paint), pct(blur,paint), pct(shade,paint), pct(sprite,paint),
      pct(cpuPhys, wall), pct(render, wall), pct(cpuPhys + render, wall),
      std::max(0.0, 100.0 - pct(cpuPhys + render, wall)),
      sim::cpu_engine() ? "CPU" : "GPU", sim::threads());
    fflush(stderr);
  }
};
static Prof g_prof;
static int psRenderThreads() {
  static int cached = -1;
  if (cached < 0) {
    cached = 4;
    if (const char* e = std::getenv("PS_RENDER_THREADS")) {
      char* end = nullptr;
      const long v = std::strtol(e, &end, 10);
      if (end && end != e && *end == '\0' && v >= 1 && v <= 64) cached = (int)v;
    }
  }
  return cached;
}

class ScopedTimer {
public:
  explicit ScopedTimer(const char* n) : name(n), t0(std::chrono::steady_clock::now()) {}
  ~ScopedTimer() { stop(); }
  void stop() {
    if (stopped) return;
    stopped = true;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (g_prof.enabled) { g_prof.add(name, ms); ++g_prof.emaFrames; }
  }
private:
  const char* name;
  std::chrono::steady_clock::time_point t0;
  bool stopped = false;
};

static const char* kPresetNames[4] = { "溃坝", "液滴", "对撞水柱", "波浪池" };

// 滑杆映射
static float sliderToGravity(int v) { return v / 100.f * 30.f; }
static int gravityToSlider(float g) { return (int)lroundf(std::max(0.f, std::min(30.f, g)) / 30.f * 100.f); }
static float sliderToViscosity(int v) { return v / 100.f * 0.4f; }
static int viscosityToSlider(float v) { return (int)lroundf(std::max(0.f, std::min(0.4f, v)) / 0.4f * 100.f); }
static float sliderToIor(int v) { return 1.0f + v / 100.f; }
static int iorToSlider(float n) { return (int)lroundf((std::max(1.f, std::min(2.f, n)) - 1.f) * 100.f); }
static float sliderToRestitution(int v) { return v / 100.f; }
static int restitutionToSlider(float e) { return (int)lroundf(std::max(0.f, std::min(1.f, e)) * 100.f); }
static float sliderToZoom(int v) { return 0.5f + v / 100.f * 2.5f; }
static int zoomToSlider(float z) { return (int)lroundf((std::max(0.5f, std::min(3.f, z)) - 0.5f) / 2.5f * 100.f); }

/* ===================== QPainter 软粒子渲染 (不依赖 OpenGL 上下文) ===================== */
static float smoothstepf(float a, float b, float x) {
  const float t = std::max(0.f, std::min(1.f, (x - a) / (b - a)));
  return t * t * (3.f - 2.f * t);
}

class FluidView : public QWidget {
public:
  explicit FluidView(Params* p, QWidget* parent = nullptr) : QWidget(parent), P(p) {
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setContextMenuPolicy(Qt::NoContextMenu);   // 右键用于添加粒子, 屏蔽系统菜单
    setMinimumSize(440, 330);
    buildSprites();
  }

  std::function<void()> onResetPreset;
  std::function<void(int)> onSelectPreset;
  std::function<void(float, float)> onAddParticles;

protected:
  float pixelsPerWorld() const {
    // zoom=1 时世界高度 (kYMax-kYMin) 映射到窗口高度
    return (float)height() / (sim::kYMax - sim::kYMin) * P->zoom;
  }

  QPointF worldToScreen(float wx, float wy) const {
    const float ppw = pixelsPerWorld();
    return QPointF(width() * 0.5 + (wx - P->viewX) * ppw,
                   height() * 0.5 - (wy - P->viewY) * ppw);
  }

  QPointF screenToWorld(const QPointF& pos) const {
    const float ppw = pixelsPerWorld();
    return QPointF(P->viewX + (float)(pos.x() - width() * 0.5) / ppw,
                   P->viewY - (float)(pos.y() - height() * 0.5) / ppw);
  }

  struct EdtScratch {
    std::vector<float> f, z, col;
    std::vector<int> v;
  };
  void ensureEdtScratch(int n) {
    int nt = 1;
#ifdef _OPENMP
    nt = std::max(1, psRenderThreads());
#endif
    if ((int)m_edtScratch.size() != nt) m_edtScratch.resize(nt);
    for (EdtScratch& sc : m_edtScratch) {
      if ((int)sc.f.size() < n) sc.f.assign(n, 0.f);
      if ((int)sc.col.size() < n) sc.col.assign(n, 0.f);
      if ((int)sc.v.size() < n) sc.v.assign(n, 0);
      if ((int)sc.z.size() < n + 1) sc.z.assign(n + 1, 0.f);
    }
  }

  // Felzenszwalb-Huttenlocher 1D 精确平方欧氏距离变换
  static void edt1d(const float* f, float* d, int n, int* v, float* z) {
    int k = 0;
    v[0] = 0; z[0] = -1e20f; z[1] = 1e20f;
    for (int q = 1; q < n; ++q) {
      float s;
      do {
        const int p = v[k];
        s = ((f[q] + (float)q * q) - (f[p] + (float)p * p)) / (2.f * (q - p));
        if (s <= z[k]) --k; else break;
      } while (k >= 0);
      if (k < 0) { k = 0; v[0] = q; z[0] = -1e20f; z[1] = 1e20f; }
      else { ++k; v[k] = q; z[k] = s; z[k + 1] = 1e20f; }
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
      while (z[k + 1] < q) ++k;
      const int p = v[k];
      const float dp = (float)(q - p);
      d[q] = dp * dp + f[p];
    }
  }

  // 缓存背景 (含主题渐变/微光/细网格/容器边框): 仅在尺寸、视角或主题变化时重绘
  void drawBackground(QPainter& p, int w, int h, float dpr) {
    const int iw = (int)std::ceil(w * dpr), ih = (int)std::ceil(h * dpr);
    const uint cTop = QColor(ps::paletteValue(QStringLiteral("windowFrom"))).rgb();
    const uint cBot = QColor(ps::paletteValue(QStringLiteral("windowTo"))).rgb();
    const uint cAcc = QColor(ps::paletteValue(QStringLiteral("accent"))).rgb();
    const QString key = QStringLiteral("%1x%2|%3|%4|%5|%6|%7|%8")
        .arg(iw).arg(ih)
        .arg((double)P->viewX, 0, 'g', 6).arg((double)P->viewY, 0, 'g', 6)
        .arg((double)P->zoom, 0, 'g', 6)
        .arg(cTop, 0, 16).arg(cBot, 0, 16).arg(cAcc, 0, 16);
    if (key == m_bgKey && m_bgImg.width() == iw && m_bgImg.height() == ih) {
      p.drawImage(QRectF(0, 0, w, h), m_bgImg);
      return;
    }
    m_bgKey = key;
    if (m_bgImg.width() != iw || m_bgImg.height() != ih) {
      m_bgImg = QImage(iw, ih, QImage::Format_ARGB32);
      m_bgImg.setDevicePixelRatio(dpr);
    }
    QPainter bp(&m_bgImg);
    bp.setRenderHint(QPainter::Antialiasing, true);
    QColor top = QColor::fromRgb(cTop);
    if (!top.isValid()) top = QColor(13, 23, 40);
    QColor bot = QColor::fromRgb(cBot);
    if (!bot.isValid()) bot = QColor(7, 11, 19);
    QColor accent = QColor::fromRgb(cAcc);
    if (!accent.isValid()) accent = QColor(77, 141, 255);
    QLinearGradient bg(0, 0, 0, h);
    bg.setColorAt(0, top); bg.setColorAt(1, bot);
    bp.fillRect(0, 0, w, h, bg);
    QRadialGradient glow(QPointF(w * 0.5, h * 0.44), std::max(w, h) * 0.65);
    QColor gc = accent; gc.setAlpha(40); glow.setColorAt(0, gc);
    gc.setAlpha(0); glow.setColorAt(1, gc);
    bp.fillRect(0, 0, w, h, glow);

    const QPointF c0 = worldToScreen(sim::kXMin, sim::kYMin);
    const QPointF c1 = worldToScreen(sim::kXMax, sim::kYMax);
    QRectF box(c0, c1);
    const double step = 0.1;
    for (double gx = std::floor(sim::kXMin / step) * step; gx <= sim::kXMax + 1e-6; gx += step) {
      const QPointF sp = worldToScreen((float)gx, 0.f);
      const bool major = std::abs(std::fmod(gx + 1e-6, 0.5)) < 1e-4;
      bp.setPen(QPen(QColor(150, 195, 255, major ? 30 : 13), 1.0));
      bp.drawLine(QPointF(sp.x(), box.top()), QPointF(sp.x(), box.bottom()));
    }
    for (double gy = std::floor(sim::kYMin / step) * step; gy <= sim::kYMax + 1e-6; gy += step) {
      const QPointF sp = worldToScreen(0.f, (float)gy);
      const bool major = std::abs(std::fmod(gy + 1e-6, 0.5)) < 1e-4;
      bp.setPen(QPen(QColor(150, 195, 255, major ? 30 : 13), 1.0));
      bp.drawLine(QPointF(box.left(), sp.y()), QPointF(box.right(), sp.y()));
    }
    bp.setPen(QPen(QColor(150, 195, 255, 78), 1.0));
    bp.setBrush(Qt::NoBrush);
    bp.drawRect(box);
    bp.end();
    p.drawImage(QRectF(0, 0, w, h), m_bgImg);
  }

  // 连续液面渲染: 全分辨率密度场 (AoS) + 精确欧氏距离场 + 折射/透射/菲涅尔, 各阶段 OpenMP 并行
  void renderLiquidSurface(QPainter& p, const float* data, int n, float ppw, int w, int h) {
    const float dpr = std::min((float)devicePixelRatio(), 1.5f);
    const int iw = std::max(1, (int)std::ceil(w * dpr));
    const int ih = std::max(1, (int)std::ceil(h * dpr));
    const size_t cells = (size_t)iw * ih;
    ScopedTimer tSplat("splat");
    const bool geomChanged = (m_lastIw != iw || m_lastIh != ih);
    if (m_field.size() < cells) {
      m_field.assign(cells, 0.f);
      m_speed.assign(cells, 0.f);
    } else if (geomChanged || m_lastRow1 < 0) {
      // 尺寸变化/上一帧无有效包围盒: 全量清零, 避免旧分辨率残留污染新帧
      std::fill(m_field.begin(), m_field.end(), 0.f);
      std::fill(m_speed.begin(), m_speed.end(), 0.f);
    } else if (m_lastRow1 >= 0) {
      // 仅清零上一帧液体包围盒的行 (新扩展的行从未被写过, 天然为 0)
      const size_t b0 = (size_t)m_lastRow0 * iw;
      const size_t b1 = (size_t)(m_lastRow1 + 1) * iw;
      std::fill(m_field.begin() + b0, m_field.begin() + b1, 0.f);
      if (m_speedDirty) std::fill(m_speed.begin() + b0, m_speed.begin() + b1, 0.f);
    }
    m_speedDirty = false;
    const float Rpx = 2.35f * sim::kSpacing * ppw * dpr;
    const float R2 = Rpx * Rpx, invR2 = 1.f / R2;
    const int rc = (int)std::ceil(Rpx) + 1;
    int minCy = ih, maxCy = -1;
    for (int i = 0; i < n; ++i) {
      const float x = data[3 * i], y = data[3 * i + 1], spd = data[3 * i + 2];
      const QPointF sp = worldToScreen(x, y);
      const float fx = (float)(sp.x() * dpr), fy = (float)(sp.y() * dpr);
      const int x0 = std::max(0, (int)std::floor(fx - rc)), x1 = std::min(iw - 1, (int)std::ceil(fx + rc));
      const int y0 = std::max(0, (int)std::floor(fy - rc)), y1 = std::min(ih - 1, (int)std::ceil(fy + rc));
      if (y0 < minCy) minCy = y0;
      if (y1 > maxCy) maxCy = y1;
      const bool hasSpeed = spd > 1.2f;
      if (hasSpeed) m_speedDirty = true;
      for (int cy = y0; cy <= y1; ++cy) {
        const float dy = (cy + 0.5f) - fy, dy2 = dy * dy;
        if (dy2 >= R2) continue;
        float* row = m_field.data() + (size_t)cy * iw;
        float* srow = hasSpeed ? (m_speed.data() + (size_t)cy * iw) : nullptr;
        const float a = 1.f - dy2 * invR2;
        // cx 范围收窄到圆内, 内循环无分支, 便于 AVX2 自动向量化
        const float halfX = std::sqrt(std::max(0.f, R2 - dy2));
        const int cx0 = std::max(x0, (int)std::floor(fx - halfX));
        const int cx1 = std::min(x1, (int)std::ceil(fx + halfX));
        for (int cx = cx0; cx <= cx1; ++cx) {
          const float dx = (cx + 0.5f) - fx;
          const float t = a - dx * dx * invR2;
          if (t <= 0.f) continue;
          const float wt = t * t;
          row[cx] += wt;
          if (srow) srow[cx] += wt * spd;
        }
      }
    }
    tSplat.stop();
    const float iso = 1.05f, edge = 0.26f;
    if (maxCy < 0) { m_lastRow0 = 0; m_lastRow1 = -1; return; }
    const int row0 = std::max(0, minCy - 1), row1 = std::min(ih - 1, maxCy + 1);
    m_lastRow0 = row0; m_lastRow1 = row1; m_lastIw = iw; m_lastIh = ih;
    const int rows = row1 - row0 + 1;
    ScopedTimer tEdt("edt");
    if (m_dist.size() < cells) m_dist.assign(cells, 0.f);
    const int maxDim = std::max(iw, rows);
    ensureEdtScratch(maxDim);

#ifdef _OPENMP
    const int nt = std::min(psRenderThreads(), (int)m_edtScratch.size());
    #pragma omp parallel num_threads(nt)
    {
      EdtScratch& sc = m_edtScratch[omp_get_thread_num()];
      constexpr float kInf = 1e10f;
      #pragma omp for schedule(static)
      for (int cy = row0; cy <= row1; ++cy) {
        const size_t base = (size_t)cy * iw;
        for (int cx = 0; cx < iw; ++cx) sc.f[cx] = (m_field[base + cx] >= iso) ? kInf : 0.f;
        edt1d(sc.f.data(), m_dist.data() + base, iw, sc.v.data(), sc.z.data());
      }
      #pragma omp for schedule(static)
      for (int cx = 0; cx < iw; ++cx) {
        for (int r = 0; r < rows; ++r) sc.col[r] = m_dist[(size_t)(row0 + r) * iw + cx];
        edt1d(sc.col.data(), sc.f.data(), rows, sc.v.data(), sc.z.data());
        for (int r = 0; r < rows; ++r)
          m_dist[(size_t)(row0 + r) * iw + cx] = std::sqrt(std::max(0.f, sc.f[r]));
      }
    }
#else
    EdtScratch& sc = m_edtScratch[0];
    constexpr float kInf = 1e10f;
    for (int cy = row0; cy <= row1; ++cy) {
      const size_t base = (size_t)cy * iw;
      for (int cx = 0; cx < iw; ++cx) sc.f[cx] = (m_field[base + cx] >= iso) ? kInf : 0.f;
      edt1d(sc.f.data(), m_dist.data() + base, iw, sc.v.data(), sc.z.data());
    }
    for (int cx = 0; cx < iw; ++cx) {
      for (int r = 0; r < rows; ++r) sc.col[r] = m_dist[(size_t)(row0 + r) * iw + cx];
      edt1d(sc.col.data(), sc.f.data(), rows, sc.v.data(), sc.z.data());
      for (int r = 0; r < rows; ++r)
        m_dist[(size_t)(row0 + r) * iw + cx] = std::sqrt(std::max(0.f, sc.f[r]));
    }
#endif
    tEdt.stop();
    ScopedTimer tBlur("blur");
    // 仅做水平 1-2-1 平滑; 垂直方向在着色时直接三点采样, 省去一遍全图写回
    if (m_smooth.size() < cells) m_smooth.assign(cells, 0.f);
#ifdef _OPENMP
    #pragma omp parallel for schedule(static) num_threads(psRenderThreads())
#endif
    for (int cy = row0; cy <= row1; ++cy) {
      const size_t base = (size_t)cy * iw;
      for (int cx = 0; cx < iw; ++cx) {
        const int xm = std::max(0, cx - 1), xp = std::min(iw - 1, cx + 1);
        m_smooth[base + cx] = 0.25f * m_dist[base + xm] + 0.5f * m_dist[base + cx] + 0.25f * m_dist[base + xp];
      }
    }

    if (m_liqImg.width() != iw || m_liqImg.height() != ih) {
      m_liqImg = QImage(iw, ih, QImage::Format_ARGB32);
      m_liqImg.setDevicePixelRatio(dpr);
    }
    tBlur.stop();
    ScopedTimer tShade("shade");
    const uint* bgBits = reinterpret_cast<const uint*>(m_bgImg.constBits());
    const float ior = P->ior;
    const float trans = P->transmittance;
    const float f0 = ((ior - 1.f) / (ior + 1.f)) * ((ior - 1.f) / (ior + 1.f));
    const float bendScale = (1.f - 1.f / ior) * 0.85f;
    const float depthSpan = std::max(6.f, 0.14f * ppw * dpr);
    const float absorbSpan = std::max(12.f, 0.14f * ppw * dpr);
    if (m_transLut.size() < 512) m_transLut.assign(512, 1.f);
    const float kAbs = -std::log(std::max(1e-4f, trans)) / absorbSpan;
    for (int k = 0; k < 512; ++k) m_transLut[k] = std::exp(-kAbs * (float)k * 2.f);

    // 清空液体包围盒以外的旧帧像素
    for (int cy = 0; cy < row0; ++cy) {
      uint* bits = reinterpret_cast<uint*>(m_liqImg.scanLine(cy));
      std::fill(bits, bits + iw, 0u);
    }
    for (int cy = row1 + 1; cy < ih; ++cy) {
      uint* bits = reinterpret_cast<uint*>(m_liqImg.scanLine(cy));
      std::fill(bits, bits + iw, 0u);
    }

#ifdef _OPENMP
    #pragma omp parallel for schedule(static) num_threads(psRenderThreads())
#endif
    for (int cy = row0; cy <= row1; ++cy) {
      uint* bits = reinterpret_cast<uint*>(m_liqImg.scanLine(cy));
      const int ym = std::max(row0, cy - 1) * iw, yp = std::min(row1, cy + 1) * iw;
      const int gy0 = std::max(row0, cy - 2) * iw, gy1 = std::min(row1, cy + 2) * iw;
      const size_t base = (size_t)cy * iw;
      for (int cx = 0; cx < iw; ++cx) {
        const size_t idx = base + cx;
        const float f = m_field[idx];
        if (f <= iso - edge) { bits[cx] = 0; continue; }
        const float alpha = smoothstepf(iso - edge, iso + edge, f);
        const int xm = std::max(0, cx - 2), xp = std::min(iw - 1, cx + 2);
        const float gx = m_field[base + xp] - m_field[base + xm];
        const float gy = m_field[gy1 + cx] - m_field[gy0 + cx];
        const float gl = std::sqrt(gx * gx + gy * gy) + 1e-6f;
        const float nx = gx / gl, ny = gy / gl;
        const float depth = 0.25f * m_smooth[ym + cx] + 0.5f * m_smooth[base + cx] + 0.25f * m_smooth[yp + cx];
        const float depthNorm = smoothstepf(0.f, depthSpan, depth);
        const float surf = 1.f - smoothstepf(iso, iso + 3.2f, f);
        const float bend = bendScale * std::min(depth, 55.f * dpr);
        float bgR, bgG, bgB;
        if (surf > 0.12f && bend > 1.5f) {
          const int rx = std::max(0, std::min(iw - 1, (int)(cx + nx * bend * 1.05f)));
          const int ry = std::max(0, std::min(ih - 1, (int)(cy + ny * bend * 1.05f)));
          const int gx2 = std::max(0, std::min(iw - 1, (int)(cx + nx * bend)));
          const int gy2 = std::max(0, std::min(ih - 1, (int)(cy + ny * bend)));
          const int bx = std::max(0, std::min(iw - 1, (int)(cx + nx * bend * 0.95f)));
          const int by = std::max(0, std::min(ih - 1, (int)(cy + ny * bend * 0.95f)));
          bgR = (float)((bgBits[(size_t)ry * iw + rx] >> 16) & 255);
          bgG = (float)((bgBits[(size_t)gy2 * iw + gx2] >> 8) & 255);
          bgB = (float)(bgBits[(size_t)by * iw + bx] & 255);
        } else {
          const int sx = std::max(0, std::min(iw - 1, (int)(cx + nx * bend)));
          const int sy = std::max(0, std::min(ih - 1, (int)(cy + ny * bend)));
          const uint c = bgBits[(size_t)sy * iw + sx];
          bgR = (float)((c >> 16) & 255); bgG = (float)((c >> 8) & 255); bgB = (float)(c & 255);
        }
        const float T = m_transLut[std::min(511, (int)(depth * 0.5f))];
        const float waterR = 112.f - 62.f * depthNorm + 18.f * surf;
        const float waterG = 210.f - 88.f * depthNorm + 16.f * surf;
        const float waterB = 255.f - 28.f * depthNorm;
        float r = T * bgR + (1.f - T) * waterR;
        float g = T * bgG + (1.f - T) * waterG;
        float b = T * bgB + (1.f - T) * waterB;
        const float u = 1.f - 1.f / std::sqrt(1.f + std::min(3.f, gl * 0.28f) * std::min(3.f, gl * 0.28f));
        const float u2 = u * u;
        const float fresnel = std::min(0.55f, (f0 + (1.f - f0) * u2 * u2 * u) * 1.35f);
        const float ndotl = std::max(0.f, 0.55f * nx + 0.84f * ny);
        const float s2 = ndotl * ndotl, s4 = s2 * s2, s8 = s4 * s4;
        const float spec = s8 * s8 * s8 * surf;   // ndotl^24
        const float fr = fresnel * surf;
        r = r * (1.f - fr) + 150.f * fr + 185.f * spec;
        g = g * (1.f - fr) + 205.f * fr + 195.f * spec;
        b = b * (1.f - fr) + 255.f * fr + 200.f * spec;
        const float foam = smoothstepf(2.2f, 4.5f, m_speed[idx] / std::max(f, 1e-4f)) * surf;
        r += (235.f - r) * foam * 0.85f;
        g += (248.f - g) * foam * 0.85f;
        b += (255.f - b) * foam * 0.85f;
        bits[cx] = qRgba((int)std::min(255.f, std::max(0.f, r)),
                         (int)std::min(255.f, std::max(0.f, g)),
                         (int)std::min(255.f, std::max(0.f, b)),
                         (int)(alpha * 242.f));
      }
    }
    p.drawImage(QRectF(0, 0, w, h), m_liqImg);
    tShade.stop();
    ScopedTimer tSpray("sprite");

    // 等值面之外的孤立飞溅液滴: 叠加软圆精灵, 保留水花细节
    const float radPx = 0.0125f * ppw, diaPx = radPx * 2.f;
    for (int i = 0; i < n; ++i) {
      const float x = data[3 * i], y = data[3 * i + 1], spd = data[3 * i + 2];
      const QPointF sp = worldToScreen(x, y);
      if (sp.x() < -diaPx || sp.x() > w + diaPx || sp.y() < -diaPx || sp.y() > h + diaPx) continue;
      const int cx = (int)(sp.x() * dpr), cy = (int)(sp.y() * dpr);
      if (cx < 0 || cx >= iw || cy < 0 || cy >= ih) continue;
      if (m_field[(size_t)cy * iw + cx] >= iso * 0.85f) continue;
      const QPixmap& spr = m_sprites[spd > 2.5f ? 3 : 2];
      p.drawPixmap(QRectF(sp.x() - radPx, sp.y() - radPx, diaPx, diaPx),
                   spr, QRectF(QPointF(0, 0), spr.size()));
    }
  }

  void paintEvent(QPaintEvent*) override {
    ScopedTimer tPaint("paint");
    const int w = width(), h = height();
    const float ppw = pixelsPerWorld();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const float dpr = std::min((float)devicePixelRatio(), 1.5f);
    { ScopedTimer t("bg"); drawBackground(p, w, h, dpr); }

    const int cap = std::max(1, sim::max_bodies());
    if ((int)hostInst.size() < cap * 3) hostInst.assign((size_t)cap * 3, 0.f);
    int n = 0;
    { ScopedTimer t("fill"); n = sim::fill_render(hostInst.data(), cap); }
    if (P->liquidSurface && n > 0) {
      renderLiquidSurface(p, hostInst.data(), n, ppw, w, h);
      return;
    }
    // 粒子模式: 速度分 4 档套用预渲染软圆精灵 (含高光)
    const float radPx = 0.0165f * ppw;
    const float diaPx = radPx * 2.f;
    QRectF dst;
    for (int i = 0; i < n; ++i) {
      const float x = hostInst[3 * i], y = hostInst[3 * i + 1], speed = hostInst[3 * i + 2];
      const QPointF sp = worldToScreen(x, y);
      if (sp.x() < -diaPx || sp.x() > w + diaPx || sp.y() < -diaPx || sp.y() > h + diaPx) continue;
      dst.setRect(sp.x() - radPx, sp.y() - radPx, diaPx, diaPx);
      int bucket = (int)(speed * 0.55f);
      if (bucket < 0) bucket = 0; else if (bucket > 3) bucket = 3;
      const QPixmap& spr = m_sprites[bucket];
      p.drawPixmap(dst, spr, QRectF(QPointF(0, 0), spr.size()));
    }
  }

  void mousePressEvent(QMouseEvent* e) override {
    const QPointF world = screenToWorld(e->pos());
    if (e->button() == Qt::LeftButton) {
      if (e->modifiers() & Qt::ShiftModifier) { dragMode = 2; panLast = world; }
      else { dragMode = 1; lastMouse = world; }
    } else if (e->button() == Qt::RightButton) {
      dragMode = 3; lastMouse = world;
      if (onAddParticles) onAddParticles((float)world.x(), (float)world.y());
    } else if (e->button() == Qt::MiddleButton) {
      dragMode = 2; panLast = world;
    }
    setFocus();
  }

  void mouseMoveEvent(QMouseEvent* e) override {
    const QPointF world = screenToWorld(e->pos());
    if (dragMode == 1) {
      const double dx = world.x() - lastMouse.x(), dy = world.y() - lastMouse.y();
      if (dx != 0.0 || dy != 0.0) {
        sim::apply_impulse((float)world.x(), (float)world.y(),
                           (float)dx * 10.f, (float)dy * 10.f, 0.14f);
        lastMouse = world;
      }
    } else if (dragMode == 2) {
      P->viewX -= (float)(world.x() - panLast.x());
      P->viewY -= (float)(world.y() - panLast.y());
      panLast = world;
    } else if (dragMode == 3) {
      if (onAddParticles) onAddParticles((float)world.x(), (float)world.y());
      lastMouse = world;
    }
  }

  void mouseReleaseEvent(QMouseEvent*) override { dragMode = 0; }

  void wheelEvent(QWheelEvent* e) override {
    const QPointF pos = e->position();
    const QPointF worldBefore = screenToWorld(pos);
    const float factor = std::pow(1.0015f, (float)e->angleDelta().y());
    P->zoom = std::max(0.4f, std::min(4.0f, P->zoom * factor));
    const float ppw = pixelsPerWorld();
    P->viewX = (float)worldBefore.x() - (float)(pos.x() - width() * 0.5) / ppw;
    P->viewY = (float)worldBefore.y() + (float)(pos.y() - height() * 0.5) / ppw;
    e->accept();
  }

  void keyPressEvent(QKeyEvent* e) override {
    if (e->key() == Qt::Key_Space) { P->paused = !P->paused; return; }
    if (e->key() == Qt::Key_R) { if (onResetPreset) onResetPreset(); return; }
    if (e->key() >= Qt::Key_1 && e->key() <= Qt::Key_4) {
      if (onSelectPreset) onSelectPreset(e->key() - Qt::Key_1);
      return;
    }
    QWidget::keyPressEvent(e);
  }

private:
  void buildSprites() {
    const int S = 64, DPR = 2, N = S * DPR;
    const QColor cols[4] = {
      QColor(36, 102, 238), QColor(55, 152, 255),
      QColor(112, 210, 255), QColor(196, 242, 255)
    };
    for (int b = 0; b < 4; ++b) {
      QImage img(N, N, QImage::Format_ARGB32);
      img.fill(Qt::transparent);
      const QColor& c = cols[b];
      for (int y = 0; y < N; ++y) {
        for (int x = 0; x < N; ++x) {
          const float dx = (x + 0.5f) / N * 2.f - 1.f;
          const float dy = (y + 0.5f) / N * 2.f - 1.f;
          const float r = std::sqrt(dx * dx + dy * dy);
          if (r >= 1.f) continue;
          const float edge = 1.f - smoothstepf(0.55f, 1.f, r);
          const float shade = 0.72f + 0.28f * (1.f - smoothstepf(0.f, 0.85f, r));
          const float hl = 1.f - smoothstepf(0.f, 0.42f,
              std::sqrt((dx + 0.30f) * (dx + 0.30f) + (dy - 0.34f) * (dy - 0.34f)));
          const int cr = std::min(255, (int)(c.red() * shade + hl * 55));
          const int cg = std::min(255, (int)(c.green() * shade + hl * 75));
          const int cb = std::min(255, (int)(c.blue() * shade + hl * 95));
          img.setPixel(x, y, qRgba(cr, cg, cb, (int)(edge * 0.88f * 255)));
        }
      }
      m_sprites[b] = QPixmap::fromImage(img);
      m_sprites[b].setDevicePixelRatio(DPR);
    }
  }

  Params* P = nullptr;
  QPixmap m_sprites[4];
  std::vector<float> hostInst;
  std::vector<float> m_field, m_speed;            // SoA: 密度场 / 速度加权场 (利于向量化)
  std::vector<float> m_dist, m_smooth, m_transLut; // 距离场 / 水平平滑 / 透射查找表
  std::vector<EdtScratch> m_edtScratch;
  bool m_speedDirty = false;
  int m_lastRow0 = 0, m_lastRow1 = -1, m_lastIw = 0, m_lastIh = 0;
  QString m_bgKey;
  QImage m_liqImg, m_bgImg;
  QPointF lastMouse, panLast;
  int dragMode = 0;   // 0=无 1=搅动 2=平移 3=添加粒子
};

/* ===================== 预设 (纯物理, 不依赖 Qt) ===================== */
static void fillRect(float x0, float y0, float x1, float y1, float vx, float vy) {
  const float S = sim::kSpacing;
  const float rowH = S * 0.8660254f;
  int row = 0;
  for (float y = y0; y <= y1 + 1e-6f; y += rowH, ++row) {
    const float xoff = (row & 1) ? 0.5f * S : 0.f;
    for (float x = x0 + xoff; x <= x1 + 1e-6f; x += S) sim::add_body(x, y, vx, vy);
  }
}

static void fillCircle(float cx, float cy, float r, float vx, float vy) {
  const float S = sim::kSpacing;
  const float rowH = S * 0.8660254f;
  int row = 0;
  for (float y = cy - r; y <= cy + r; y += rowH, ++row) {
    const float xoff = (row & 1) ? 0.5f * S : 0.f;
    for (float x = cx - r + xoff; x <= cx + r; x += S) {
      const float dx = x - cx, dy = y - cy;
      if (dx * dx + dy * dy <= r * r) sim::add_body(x, y, vx, vy);
    }
  }
}

static void applyPresetSim(int which) {
  sim::clear();
  if (which == 1) {
    // 液滴: 空中圆形水滴自由下落, 砸到池底飞溅
    fillCircle(0.f, 0.30f, 0.27f, 0.f, 0.f);
  } else if (which == 2) {
    // 对撞水柱: 左右两列水柱以相向初速度冲向中心
    fillRect(-0.95f, sim::kYMin + 0.01f, -0.76f, 0.52f, 1.8f, 0.f);
    fillRect(0.76f, sim::kYMin + 0.01f, 0.95f, 0.52f, -1.8f, 0.f);
  } else if (which == 3) {
    // 波浪池: 底部水池带正弦波峰, 坍塌后左右晃动
    const float S = sim::kSpacing;
    const float rowH = S * 0.8660254f;
    int row = 0;
    for (float y = sim::kYMin + 0.01f; y <= sim::kYMax - 0.01f; y += rowH, ++row) {
      const float xoff = (row & 1) ? 0.5f * S : 0.f;
      for (float x = sim::kXMin + 0.012f + xoff; x <= sim::kXMax - 0.012f; x += S) {
        const float top = sim::kYMin + 0.30f + 0.15f * std::sin(x * 3.4f + 0.6f);
        if (y <= top) sim::add_body(x, y, 0.f, 0.f);
      }
    }
  } else {
    // 溃坝: 左侧水柱在重力下坍塌向右铺开
    fillRect(-0.95f, sim::kYMin + 0.01f, -0.45f, 0.16f, 0.f, 0.f);
  }
}

/* ===================== 命令行: 基准 / 自动线程测试 ===================== */
static int runBenchCli() {
  sim::init(30000);
  if (g_cpuThreadsAuto) sim::set_auto_threads(true);
  else if (g_cpuThreads > 0) sim::set_threads(g_cpuThreads);
  applyPresetSim(g_preset);
  const int frames = std::max(1, (int)std::lround(g_benchSecs * 60.0));
  QElapsedTimer timer;
  timer.start();
  for (int f = 0; f < frames; ++f) {
    sim::step(1.f / 60.f);
    if (std::getenv("PS_DBG") && (f < 12 || f % 10 == 0)) {
      const sim::Stats d = sim::stats();
      printf("frame %d n=%d speed=%.2f density=%.3f bad=%d\n", f, d.n, d.max_speed, d.avg_density_ratio, d.bad);
    }
  }
  const double sec = timer.nsecsElapsed() * 1e-9;
  const sim::Stats s = sim::stats();
  printf("BENCH preset=%d n=%d frames=%d time=%.3fs avg_step=%.2fms fps=%.1f max_speed=%.2f density=%.3f bad=%d\n",
         g_preset, s.n, frames, sec, frames > 0 ? sec * 1000.0 / frames : 0.0,
         sec > 0 ? frames / sec : 0.0, s.max_speed, s.avg_density_ratio, s.bad);
  fflush(stdout);
  sim::shutdown();
  return s.bad == 0 ? 0 : 1;
}

static int runAutotuneCli() {
  if (!sim::cpu_engine()) {
    fprintf(stderr, "error: --autotune 仅 CPU 引擎支持\n");
    return 1;
  }
  const int targetN = 7000;
  sim::init(8000);
  int procs = (int)std::thread::hardware_concurrency();
  if (procs < 1) procs = 1;
  if (procs > 1024) procs = 1024;
  std::vector<int> cands;
  for (int t = 1; t <= procs; t *= 2) cands.push_back(t);
  if (cands.empty() || cands.back() != procs) cands.push_back(procs);

  auto buildScene = [&]() {
    sim::clear();
    // 大规模溃坝场景 (约 7000 粒子) 作为自动测试负载
    fillRect(-0.985f, sim::kYMin + 0.01f, 0.0f, 0.56f, 0.f, 0.f);
    if (sim::count() < targetN) fillCircle(0.55f, 0.35f, 0.16f, 0.f, 0.f);
  };

  int bestT = 1;
  double bestMs = 1e30;
  for (int t : cands) {
    sim::set_threads(t);
    buildScene();
    sim::step(1.f / 60.f);
    sim::step(1.f / 60.f);
    const int steps = 24;
    QElapsedTimer timer;
    timer.start();
    for (int k = 0; k < steps; ++k) sim::step(1.f / 60.f);
    const double ms = timer.nsecsElapsed() * 1e-6 / steps;
    printf("CPU auto: threads=%d  step=%.3f ms (n=%d)\n", t, ms, sim::count());
    fflush(stdout);
    if (ms < bestMs) { bestMs = ms; bestT = t; }
  }
  printf("CPU auto: selected %d threads (step=%.3f ms)\n", bestT, bestMs);
  printf("CPU_AUTOTUNE_THREADS=%d\n", bestT);
  fflush(stdout);
  sim::shutdown();
  return 0;
}

static void print_help() {
  printf(
    "流体力学（粒子模拟）· Qt5 · 2D PBF 粒子流体\n"
    "用法: fluid-particles[ -cpu ] [选项]\n"
    "\n帮助:\n"
    "  -h, --help, -?        显示本帮助\n"
    "  --profile             每 60 帧输出各阶段耗时与实际利用率\n"
    "  --debug               显示调试终端窗口 (Windows 默认无终端窗口; 其它平台无效果)\n"
    "\n模拟:\n"
    "  --preset N            初始预设 0=溃坝 1=液滴 2=对撞水柱 3=波浪池 (默认 0)\n"
    "  --threads N|auto      CPU 引擎并行线程数 (auto=使用全部核心; 默认全部核心)\n"
    "  --autotune            立即实测各线程数并输出最快值后退出 (主入口「自动测试」调用)\n"
    "\n基准 (无窗口):\n"
    "  --bench 秒            无窗口跑指定秒数的物理 (固定 1/60 步长) 并输出统计后退出\n"
    "  --no-window           无窗口模式 (未指定 --bench 时默认跑 2 秒)\n"
    "\n窗口:\n"
    "  --png 路径            运行 1.5s 后截屏保存并退出\n"
    "\n交互:\n"
    "  左键拖动=搅动流体 · 右键拖动=添加粒子 · 中键/Shift+左键=平移 · 滚轮=缩放\n"
    "  空格=暂停/继续 · R=重置当前预设 · 1~4=切换预设\n");
  fflush(stdout);
}

int main(int argc, char** argv) {
  // Windows: 默认无终端窗口; 带 --debug 时附加/新建控制台并立即显示日志
  for (int i = 1; i < argc; ++i) {
    if (!strcmp(argv[i], "--debug")) { ps::setupDebugConsole(); break; }
  }
#if QT_VERSION >= QT_VERSION_CHECK(5, 6, 0) && QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
  QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
  QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
#endif

  // 预解析命令行 (QApplication 构造前; 支持无窗口基准/自动测试)
  for (int i = 1; i < argc; ++i) {
    if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help") || !strcmp(argv[i], "-?")) {
      print_help();
      return 0;
    }
    if (!strcmp(argv[i], "--preset")) {
      if (i + 1 >= argc) { fprintf(stderr, "error: --preset 需要参数\n"); return 1; }
      char* end = nullptr;
      const long v = strtol(argv[++i], &end, 10);
      if (!end || *end != '\0' || v < 0 || v > 3) { fprintf(stderr, "error: --preset 需为 0~3 的整数\n"); return 1; }
      g_preset = (int)v;
    } else if (!strcmp(argv[i], "--threads")) {
      if (i + 1 >= argc) { fprintf(stderr, "error: --threads 需要 N 或 auto\n"); return 1; }
      const char* tv = argv[++i];
      if (!strcmp(tv, "auto")) { g_cpuThreadsAuto = true; g_cpuThreads = 0; }
      else {
        char* end = nullptr;
        const long v = strtol(tv, &end, 10);
        if (!end || *end != '\0' || v < 1 || v > 1024) { fprintf(stderr, "error: --threads 需为 1~1024 的整数或 auto\n"); return 1; }
        g_cpuThreads = (int)v;
        g_cpuThreadsAuto = false;
      }
    } else if (!strcmp(argv[i], "--autotune")) {
      g_autotune = true;
    } else if (!strcmp(argv[i], "--bench")) {
      if (i + 1 >= argc) { fprintf(stderr, "error: --bench 需要秒数\n"); return 1; }
      char* end = nullptr;
      const double v = strtod(argv[++i], &end);
      if (!end || *end != '\0' || !std::isfinite(v) || v <= 0.0 || v > 3600.0) {
        fprintf(stderr, "error: --bench 需为 (0, 3600] 内有限数\n");
        return 1;
      }
      g_benchMode = true;
      g_benchSecs = v;
    } else if (!strcmp(argv[i], "--profile")) {
      g_profile = true;
    } else if (!strcmp(argv[i], "--no-window")) {
      g_nowindow = true;
    } else if (!strcmp(argv[i], "--png")) {
      if (i + 1 >= argc) { fprintf(stderr, "error: --png 需要路径\n"); return 1; }
      g_png = argv[++i];
    }
  }
  if (g_autotune) return runAutotuneCli();
  if (g_benchMode || g_nowindow) {
    if (!g_benchMode) { g_benchMode = true; g_benchSecs = 2.0; }
    return runBenchCli();
  }

  g_prof.enabled = g_profile || (std::getenv("PS_FLUID_PROFILE") != nullptr);
  QApplication app(argc, argv);
  ps::initialize(&app);

  Params P;
  P.preset = g_preset;
  g_P = &P;
  sim::init(30000);
  if (g_cpuThreadsAuto) sim::set_auto_threads(true);
  else if (g_cpuThreads > 0) sim::set_threads(g_cpuThreads);
  sim::set_gravity(P.gravity);
  sim::set_viscosity(P.viscosity);
  sim::set_restitution(P.restitution);
  sim::set_iterations(P.iterations);
  applyPresetSim(g_preset);

  QWidget win;
  win.setWindowTitle(QString::fromUtf8("流体力学（粒子模拟）· Qt5 · 2D PBF"));
  win.setObjectName(QStringLiteral("programWindow"));
  auto* root = new QHBoxLayout(&win);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);

  auto* panel = new QWidget(&win);
  panel->setObjectName(QStringLiteral("sidePanel"));
  panel->setFixedWidth(286);
  auto* pv = new QVBoxLayout(panel);
  pv->setContentsMargins(16, 16, 16, 14);
  pv->setSpacing(8);
  auto* title = new QLabel(ps::tr(QString::fromUtf8("流体力学（粒子模拟）")), panel);
  title->setObjectName(QStringLiteral("panelTitle"));
  title->setWordWrap(true);
  pv->addWidget(title);
  auto* sub = new QLabel(ps::tr(QString::fromUtf8("Qt5 · 2D 粒子流体 (PBF)")), panel);
  sub->setObjectName(QStringLiteral("programSubtitle"));
  sub->setWordWrap(true);
  pv->addWidget(sub);

  auto* grid = new QGridLayout();
  grid->setHorizontalSpacing(8);
  grid->setVerticalSpacing(6);
  QLabel *gravV = nullptr, *viscV = nullptr, *restV = nullptr, *iorV = nullptr, *transV = nullptr,
         *iterV = nullptr, *tsV = nullptr, *zoomV = nullptr;
  auto mkSlider = [&](int row, const char* name, int lo, int hi, int init, QLabel** valueOut) {
    auto* lab = new QLabel(ps::tr(QString::fromUtf8(name)), panel);
    lab->setObjectName(QStringLiteral("valueLabel"));
    auto* sl = new QSlider(Qt::Horizontal, panel);
    sl->setRange(lo, hi);
    sl->setValue(init);
    auto* val = new QLabel(panel);
    val->setObjectName(QStringLiteral("valueLabel"));
    val->setMinimumWidth(46);
    val->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    grid->addWidget(lab, row, 0);
    grid->addWidget(sl, row, 1);
    grid->addWidget(val, row, 2);
    if (valueOut) *valueOut = val;
    return sl;
  };
  auto* sG = mkSlider(0, "重力", 0, 100, gravityToSlider(P.gravity), &gravV);
  auto* sVisc = mkSlider(1, "黏性", 0, 100, viscosityToSlider(P.viscosity), &viscV);
  auto* sRest = mkSlider(2, "壁面弹性", 0, 100, restitutionToSlider(P.restitution), &restV);
  auto* sIor = mkSlider(3, "折射率", 100, 200, iorToSlider(P.ior), &iorV);
  auto* sTrans = mkSlider(4, "透光度", 0, 100, (int)lroundf(P.transmittance * 100.f), &transV);
  auto* sIter = mkSlider(5, "约束迭代", 1, 8, P.iterations, &iterV);
  auto* sTS = mkSlider(6, "时间流速", 10, 300, 100, &tsV);
  auto* sZoom = mkSlider(7, "缩放", 0, 100, zoomToSlider(P.zoom), &zoomV);
  pv->addLayout(grid);
  auto syncLabels = [&]() {
    gravV->setText(QString::number(P.gravity, 'f', 1));
    viscV->setText(QString::number(P.viscosity, 'f', 2));
    restV->setText(QString::number(P.restitution, 'f', 2));
    iorV->setText(QString::number(P.ior, 'f', 3));
    transV->setText(QString::number(P.transmittance, 'f', 2));
    iterV->setText(QString::number(P.iterations));
    tsV->setText(QString::number(P.timeScale, 'f', 2) + QString::fromUtf8("×"));
    zoomV->setText(QString::number(P.zoom, 'f', 2) + QString::fromUtf8("×"));
  };
  QObject::connect(sG, &QSlider::valueChanged, [&](int v) { P.gravity = sliderToGravity(v); sim::set_gravity(P.gravity); syncLabels(); });
  QObject::connect(sVisc, &QSlider::valueChanged, [&](int v) { P.viscosity = sliderToViscosity(v); sim::set_viscosity(P.viscosity); syncLabels(); });
  QObject::connect(sRest, &QSlider::valueChanged, [&](int v) { P.restitution = sliderToRestitution(v); sim::set_restitution(P.restitution); syncLabels(); });
  QObject::connect(sIor, &QSlider::valueChanged, [&](int v) { P.ior = sliderToIor(v); syncLabels(); });
  QObject::connect(sTrans, &QSlider::valueChanged, [&](int v) { P.transmittance = v / 100.f; syncLabels(); });
  QObject::connect(sIter, &QSlider::valueChanged, [&](int v) { P.iterations = v; sim::set_iterations(v); syncLabels(); });
  QObject::connect(sTS, &QSlider::valueChanged, [&](int v) { P.timeScale = v / 100.f; syncLabels(); });
  QObject::connect(sZoom, &QSlider::valueChanged, [&](int v) { P.zoom = sliderToZoom(v); syncLabels(); });
  syncLabels();

  auto* presetTitle = new QLabel(ps::tr(QString::fromUtf8("预设")), panel);
  presetTitle->setObjectName(QStringLiteral("sectionTitle"));
  pv->addWidget(presetTitle);
  auto* presetGrid = new QGridLayout();
  presetGrid->setSpacing(6);
  for (int i = 0; i < 4; ++i) {
    auto* b = new QPushButton(ps::tr(QString::fromUtf8(kPresetNames[i])), panel);
    presetGrid->addWidget(b, i / 2, i % 2);
    QObject::connect(b, &QPushButton::clicked, [&, i]() { P.preset = i; applyPresetSim(i); });
  }
  pv->addLayout(presetGrid);

  auto* btns = new QGridLayout();
  btns->setSpacing(6);
  auto* bPause = new QPushButton(ps::tr(QString::fromUtf8("暂停")), panel);
  auto* bReset = new QPushButton(ps::tr(QString::fromUtf8("重置")), panel);
  auto* bClear = new QPushButton(ps::tr(QString::fromUtf8("清空")), panel);
  btns->addWidget(bPause, 0, 0);
  btns->addWidget(bReset, 0, 1);
  btns->addWidget(bClear, 0, 2);
  pv->addLayout(btns);
  QObject::connect(bPause, &QPushButton::clicked, [&]() { P.paused = !P.paused; });
  QObject::connect(bReset, &QPushButton::clicked, [&]() { applyPresetSim(P.preset); });
  QObject::connect(bClear, &QPushButton::clicked, []() { sim::clear(); });

  auto* chkSurface = new QCheckBox(ps::tr(QString::fromUtf8("连续液面渲染（关闭则显示粒子）")), panel);
  chkSurface->setChecked(P.liquidSurface);
  QObject::connect(chkSurface, &QCheckBox::toggled, [&](bool on) { P.liquidSurface = on; });
  pv->addWidget(chkSurface);

  auto* stats = new QLabel(panel);
  stats->setObjectName(QStringLiteral("statsLabel"));
  stats->setWordWrap(true);
  pv->addWidget(stats);
  auto* hint = new QLabel(ps::tr(QString::fromUtf8(
      "左键拖动=搅动流体 · 右键拖动=添加粒子\n"
      "中键/Shift+左键=平移 · 滚轮=缩放\n"
      "空格=暂停/继续 · R=重置当前预设 · 1~4=切换预设")), panel);
  hint->setObjectName(QStringLiteral("hintLabel"));
  hint->setWordWrap(true);
  pv->addWidget(hint);
  pv->addStretch(1);

  auto* splitter = new QSplitter(Qt::Horizontal, &win);
  splitter->setHandleWidth(6);
  splitter->setChildrenCollapsible(false);
  splitter->addWidget(panel);
  auto* view = new FluidView(&P);
  splitter->addWidget(view);
  splitter->setStretchFactor(0, 0);
  splitter->setStretchFactor(1, 1);
  splitter->setSizes({286, 900});
  root->addWidget(splitter);

  std::mt19937 rng(20260101u);
  view->onAddParticles = [&](float wx, float wy) {
    std::uniform_real_distribution<float> off(-0.028f, 0.028f), vel(-0.25f, 0.25f);
    for (int k = 0; k < 4 && sim::count() < sim::max_bodies(); ++k) {
      const float x = wx + off(rng), y = wy + off(rng);
      if (x <= sim::kXMin + 0.01f || x >= sim::kXMax - 0.01f || y <= sim::kYMin + 0.01f || y >= sim::kYMax - 0.01f) continue;
      sim::add_body(x, y, vel(rng), vel(rng));
    }
  };
  view->onResetPreset = [&]() { applyPresetSim(P.preset); };
  view->onSelectPreset = [&](int idx) { P.preset = idx; applyPresetSim(idx); };

  QElapsedTimer frameClock;
  frameClock.start();
  double simAccum = 0.0;      // 固定步长累加器: 物理不受渲染耗时/全屏分辨率影响
  QElapsedTimer statClock;
  statClock.start();
  int statFrames = 0;
  QTimer timer;
  QObject::connect(&timer, &QTimer::timeout, [&]() {
    const double wallDt = std::max(0.0, frameClock.nsecsElapsed() * 1e-9);
    frameClock.restart();
    if (g_prof.enabled) { g_prof.add("wall", wallDt * 1000.0); ++g_prof.emaFrames; }
    if (!P.paused && wallDt > 0.0) {
      ScopedTimer tPhys("phys");
      constexpr double kFixedDt = 1.0 / 60.0;
      simAccum = std::min(simAccum + std::min(0.05, wallDt) * P.timeScale, kFixedDt * 3.0);
      int steps = 0;
      while (simAccum >= kFixedDt && steps < 3) {
        sim::step((float)kFixedDt);
        simAccum -= kFixedDt;
        ++steps;
      }
    } else {
      simAccum = 0.0;
    }
    view->update();
    if (g_prof.enabled && (++g_prof.frames % 60 == 0)) g_prof.report();
    ++statFrames;
    if (statClock.elapsed() >= 250) {
      const double sec = statClock.nsecsElapsed() * 1e-9;
      const double fps = statFrames / std::max(1e-6, sec);
      const sim::Stats st = sim::stats();
      stats->setText(ps::tr(QString::fromUtf8("粒子 %1 | FPS %2\n步 %3 ms | 最大速率 %4\n平均密度 %5×"))
          .arg(st.n)
          .arg(fps, 0, 'f', 0)
          .arg(st.step_ms, 0, 'f', 2)
          .arg(st.max_speed, 0, 'f', 2)
          .arg(st.avg_density_ratio, 0, 'f', 2));
      statClock.restart();
      statFrames = 0;
    }
    const QString pauseText = P.paused ? ps::tr(QString::fromUtf8("继续")) : ps::tr(QString::fromUtf8("暂停"));
    if (bPause->text() != pauseText) bPause->setText(pauseText);
  });
  timer.start(16);

  if (g_png) {
    QTimer::singleShot(1500, [&]() {
      QImage img = view->grab().toImage();
      const bool ok = img.save(ps::pathFromArgv(g_png));
      printf("SHOT %s %s %dx%d\n", g_png, ok ? "ok" : "FAILED", img.width(), img.height());
      fflush(stdout);
      qApp->quit();
    });
  }

  ps::applyUnifiedUi(&win);
  win.resize(1180, 760);
  win.show();
  return app.exec();
}
