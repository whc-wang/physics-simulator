// physics-simulator 主入口: 启动各子程序、管理语言/UI 插件。
#include "ps_common.h"

#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
#include <QRadialGradient>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QSettings>
#include <QThread>
#include <QStandardPaths>
#include <QStyle>
#include <QTextStream>
#include <QVBoxLayout>
#include <QCommandLineParser>
#include <QCursor>
#include <QDesktopServices>
#include <QEasingCurve>
#include <QEvent>
#include <QUrl>
#include <QTimer>
#include <QPainterPath>
#include <QVariantAnimation>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <functional>
#include <utility>

namespace {

struct ProgramDef {
    QString id;
    QString name;
    QString desc;
    QString tag;      // 卡片眉题 (技术品牌词, 不翻译)
    QStringList tags; // 卡片标签 (技术词, 不翻译)
};

QVector<ProgramDef> programDefs() {
    return {
        { QStringLiteral("nbody-gravity"),
          QString::fromUtf8("N体万有引力系统模拟"),
          QString::fromUtf8("N 体引力模拟：双星 / 三体 / 星团 / 星云 / 宇宙预设，CUDA Barnes-Hut 四叉树，实时交互。"),
          QStringLiteral("N-BODY GRAVITY"),
          { QStringLiteral("CUDA"), QStringLiteral("Barnes-Hut"), QStringLiteral("WebGL2") } },
        { QStringLiteral("micro-particles"),
          QString::fromUtf8("微观粒子模拟"),
          QString::fromUtf8("微观粒子物理：电荷 / 洛伦兹 / 强 / 弱相互作用，SU(2) 格点，3D 粒子模拟。"),
          QStringLiteral("MICRO-PARTICLES"),
          { QStringLiteral("CUDA"), QStringLiteral("SU(2)"), QStringLiteral("3D") } },
        { QStringLiteral("fluid-particles"),
          QString::fromUtf8("流体力学（粒子模拟）"),
          QString::fromUtf8("粒子流体力学：PBF 位置动力学模拟不可压缩流体，支持溃坝 / 液滴 / 对撞水柱 / 波浪池预设，实时搅动与加料。"),
          QStringLiteral("FLUID DYNAMICS"),
          { QStringLiteral("CUDA"), QStringLiteral("PBF"), QStringLiteral("OpenMP") } },
        { QStringLiteral("math-toolbox"),
          QString::fromUtf8("Desmos离线复刻版"),
          QString::fromUtf8("Desmos 离线复刻版：LaTeX 表达式存储、显式/隐式/不等式/参数/极坐标绘图、定积分与分布、矩阵/列表/统计/推论、滑杆与动作，CPU(AVX2+SLEEF) 与 NVIDIA CUDA 双引擎。"),
          QStringLiteral("DESMOS OFFLINE"),
          { QStringLiteral("CUDA"), QStringLiteral("SLEEF"), QStringLiteral("AVX2") } },
    };
}

const ProgramDef* findProgramDef(const QString& id) {
    static const QVector<ProgramDef> defs = programDefs();
    for (const ProgramDef& d : defs) if (d.id == id) return &d;
    return nullptr;
}

// 界面/终端显示路径时把用户主目录替换为 ~, 避免暴露本机用户名
QString displayPathForUi(const QString& path) {
    const QString home = QDir::homePath();
    if (!home.isEmpty() && home != QLatin1String("/") && path.startsWith(home + QLatin1Char('/')))
        return QStringLiteral("~/") + path.mid(home.size() + 1);
    return path;
}

QString normalizeProgramId(QString id) {
    id = id.trimmed().toLower();
    if (id == "gravity" || id == "nbody" || id == "nbodyqt") return QStringLiteral("nbody-gravity");
    if (id == "micro" || id == "particles" || id == "nbodyqt-test") return QStringLiteral("micro-particles");
    if (id == "fluid" || id == "sph" || id == "pbf" || id == "fluid-dynamics") return QStringLiteral("fluid-particles");
    if (id == "math" || id == "math-toolbox" || id == "calculator" || id == "desmos" || id == "graph") return QStringLiteral("math-toolbox");
    return id;
}

// ---- 子程序启动设置: 引擎 / 并行线程 / 自动测试 ----
struct LaunchSettings {
    QString engine = QStringLiteral("gpu");   // "gpu" 或 "cpu"
    int threads = 1;
};

int hostThreadCount() {
    const int n = QThread::idealThreadCount();
    return n > 0 ? n : 1;
}

LaunchSettings loadLaunchSettings(const QString& id) {
    LaunchSettings s;
    s.threads = hostThreadCount();
    QSettings st(ps::configFilePath(), QSettings::IniFormat);
    st.beginGroup(id);
    const QString e = st.value(QStringLiteral("engine"), QStringLiteral("gpu")).toString().toLower();
    s.engine = (e == QLatin1String("cpu")) ? QStringLiteral("cpu") : QStringLiteral("gpu");
    s.threads = qBound(1, st.value(QStringLiteral("threads"), s.threads).toInt(), 1024);
    return s;
}

void saveLaunchSettings(const QString& id, const LaunchSettings& s) {
    QSettings st(ps::configFilePath(), QSettings::IniFormat);
    st.beginGroup(id);
    st.setValue(QStringLiteral("engine"), s.engine);
    st.setValue(QStringLiteral("threads"), s.threads);
    st.sync();
}

// --debug: Windows 下附加/新建控制台窗口, 并把 --debug 传给启动的子程序
bool g_debugConsole = false;

QString programBinaryForEngine(const QString& id, const QString& engine) {
    return ps::findProgramBinaryVariant(id, engine == QLatin1String("cpu") ? QStringLiteral("cpu") : QString());
}

QStringList launchArgumentsForEngine(const QString& engine, int threads) {
    QStringList args;
    if (engine == QLatin1String("cpu")) {
        args << QStringLiteral("--threads") << QString::number(qBound(1, threads, 1024));
    }
    return args;
}

// 解析实际要启动的可执行文件与参数; 首选引擎缺失时回退到另一个已构建的引擎。
struct ProgramStart {
    QString exe;
    QStringList args;
};

ProgramStart resolveProgramStart(const QString& id) {
    ProgramStart out;
    const LaunchSettings s = loadLaunchSettings(id);
    QString engine = s.engine;
    QString exe = programBinaryForEngine(id, engine);
    if (exe.isEmpty()) {
        const QString alt = (engine == QLatin1String("cpu")) ? QStringLiteral("gpu") : QStringLiteral("cpu");
        const QString altExe = programBinaryForEngine(id, alt);
        if (!altExe.isEmpty()) { engine = alt; exe = altExe; }
    }
    out.exe = exe;
    out.args = launchArgumentsForEngine(engine, s.threads);
    if (g_debugConsole) out.args << QStringLiteral("--debug");
    return out;
}


QString activeLanguageName() {
    for (const ps::PluginInfo& p : ps::plugins())
        if (p.type == "language" && p.id == ps::activeLanguageId()) return p.languageName;
    return QString();
}

QString activeUiName() {
    for (const ps::PluginInfo& p : ps::plugins())
        if (p.type == "ui" && p.id == ps::activeUiId()) return p.name;
    return QString();
}

// 程序卡片图标: 用 QPainter 绘制 (随当前主题强调色变化)。
QPixmap makeProgramIcon(const QString& id) {
    const int S = 56;
    QPixmap pm(S * 2, S * 2);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    QColor accent(ps::paletteValue(QStringLiteral("accent")));
    if (!accent.isValid()) accent = QColor(77, 141, 255);
    QColor card(ps::paletteValue(QStringLiteral("cardFrom")));
    if (!card.isValid()) card = QColor(21, 36, 62);
    QLinearGradient tile(0, 0, S, S);
    QColor top = accent; top.setAlpha(100);
    QColor bottom = card; bottom.setAlpha(245);
    tile.setColorAt(0.0, top);
    tile.setColorAt(1.0, bottom);
    QColor border = accent; border.setAlpha(140);
    p.setPen(QPen(border, 1.0));
    p.setBrush(tile);
    p.drawRoundedRect(QRectF(0.5, 0.5, S - 1.0, S - 1.0), 15, 15);
    const QPointF c(S / 2.0, S / 2.0);
    if (id == QLatin1String("nbody-gravity")) {
        for (int i = 0; i < 2; ++i) {
            p.save();
            p.translate(c);
            p.rotate(i == 0 ? -28.0 : 34.0);
            QPen orbit(QColor(150, 190, 255, 150));
            orbit.setWidthF(1.2);
            p.setPen(orbit);
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(QPointF(0, 0), 20.0, 8.0 + i * 2.0);
            p.restore();
        }
        QRadialGradient sun(c, 7.0);
        sun.setColorAt(0.0, QColor(255, 246, 205));
        sun.setColorAt(0.35, QColor(255, 205, 120));
        sun.setColorAt(1.0, QColor(255, 170, 80, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(sun);
        p.drawEllipse(c, 6.5, 6.5);
        p.setBrush(QColor(120, 200, 255));
        p.drawEllipse(QPointF(c.x() + 16.0, c.y() - 8.0), 2.6, 2.6);
        p.setBrush(QColor(255, 170, 110));
        p.drawEllipse(QPointF(c.x() - 12.0, c.y() + 11.0), 2.0, 2.0);
    } else if (id == QLatin1String("fluid-particles")) {
        // 水滴 + 波纹
        QLinearGradient water(c.x(), c.y() - 20.0, c.x(), c.y() + 18.0);
        water.setColorAt(0.0, QColor(150, 225, 255, 240));
        water.setColorAt(0.6, QColor(55, 135, 255, 240));
        water.setColorAt(1.0, QColor(28, 75, 190, 220));
        p.setPen(QPen(QColor(180, 230, 255, 180), 1.2));
        p.setBrush(water);
        QPainterPath drop;
        drop.moveTo(c.x(), c.y() - 20.0);
        drop.cubicTo(c.x() + 11.0, c.y() - 6.0, c.x() + 15.0, c.y() + 4.0, c.x() + 13.0, c.y() + 10.0);
        drop.cubicTo(c.x() + 10.0, c.y() + 19.0, c.x() - 10.0, c.y() + 19.0, c.x() - 13.0, c.y() + 10.0);
        drop.cubicTo(c.x() - 15.0, c.y() + 4.0, c.x() - 11.0, c.y() - 6.0, c.x(), c.y() - 20.0);
        drop.closeSubpath();
        p.drawPath(drop);
        p.setBrush(Qt::NoBrush);
        for (int k = 0; k < 2; ++k) {
            QPen wave(QColor(130, 200, 255, 140 - k * 45));
            wave.setWidthF(1.3);
            p.setPen(wave);
            QPainterPath wp;
            const double y0 = c.y() + 14.0 + k * 5.0;
            wp.moveTo(c.x() - 19.0, y0);
            wp.quadTo(c.x() - 9.5, y0 - 4.0, c.x(), y0);
            wp.quadTo(c.x() + 9.5, y0 + 4.0, c.x() + 19.0, y0);
            p.drawPath(wp);
        }
    } else if (id == QLatin1String("math-toolbox")) {
        // 坐标轴 + 抛物线 + 圆
        QPen ax(QColor(200, 220, 255, 190));
        ax.setWidthF(1.3);
        p.setPen(ax);
        p.drawLine(QPointF(c.x() - 22.0, c.y()), QPointF(c.x() + 22.0, c.y()));
        p.drawLine(QPointF(c.x(), c.y() - 20.0), QPointF(c.x(), c.y() + 20.0));
        QPainterPath parabola;
        parabola.moveTo(c.x() - 20.0, c.y() - 16.0);
        parabola.quadTo(c.x(), c.y() + 26.0, c.x() + 20.0, c.y() - 16.0);
        QPen pc(QColor(110, 175, 255, 240));
        pc.setWidthF(2.0);
        p.setPen(pc);
        p.setBrush(Qt::NoBrush);
        p.drawPath(parabola);
        QPen cc(QColor(255, 150, 130, 230));
        cc.setWidthF(1.8);
        p.setPen(cc);
        p.drawEllipse(c, 15.0, 15.0);
    } else {
        struct Dot { qreal x, y, r; int cr, cg, cb; };
        const Dot dots[] = {
            { 18.0, 22.0, 3.2, 255, 77, 64 },
            { 34.0, 17.0, 2.8, 77, 140, 255 },
            { 28.0, 32.0, 3.0, 77, 255, 242 },
            { 40.0, 36.0, 2.4, 255, 230, 77 },
            { 15.0, 39.0, 2.4, 89, 255, 115 },
            { 24.0, 46.0, 2.0, 191, 153, 255 },
        };
        QPen link(QColor(170, 200, 255, 80));
        link.setWidthF(1.0);
        p.setPen(link);
        const int links[][2] = { {0,1},{0,2},{1,2},{2,3},{0,4},{2,5} };
        for (const auto& l : links) p.drawLine(QPointF(dots[l[0]].x, dots[l[0]].y), QPointF(dots[l[1]].x, dots[l[1]].y));
        p.setPen(Qt::NoPen);
        for (const Dot& d : dots) {
            const QColor col(d.cr, d.cg, d.cb);
            QRadialGradient glow(QPointF(d.x, d.y), d.r * 2.6);
            QColor halo = col; halo.setAlpha(0);
            glow.setColorAt(0.0, col);
            glow.setColorAt(1.0, halo);
            p.setBrush(QBrush(glow));
            p.drawEllipse(QPointF(d.x, d.y), d.r * 2.6, d.r * 2.6);
            p.setBrush(col);
            p.drawEllipse(QPointF(d.x, d.y), d.r, d.r);
        }
    }
    p.end();
    return pm;
}

QString displayFontName() {
    const QString eff = ps::effectiveFontFamily();
    if (eff.isEmpty() || eff == ps::systemFontFamily()) return ps::tr(QString::fromUtf8("系统默认"));
    return eff;
}

void repolish(QWidget* w) {
    if (!w) return;
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
}

// 程序卡片: 背景与图片由主题 QSS 绘制; 悬停时只叠加一层半透明渐变动画,
// 不会替换或覆盖主题自带的背景图片。
class ProgramCard : public QFrame {
public:
    explicit ProgramCard(QWidget* parent = nullptr) : QFrame(parent) {
        m_anim = new QVariantAnimation(this);
        m_anim->setDuration(200);
        m_anim->setEasingCurve(QEasingCurve::OutCubic);
        QObject::connect(m_anim, &QVariantAnimation::valueChanged, this,
                         [this](const QVariant& v) { m_hover = v.toReal(); update(); });
        installEventFilter(this);
    }

    // 配色令牌变化时刷新悬停叠加色。
    void setThemeColors(const QColor& hoverFrom, const QColor& hoverTo, const QColor& border) {
        m_hoverFrom = hoverFrom;
        m_hoverTo = hoverTo;
        m_border = border;
        update();
    }

    // 让子控件上的鼠标进入/离开也能驱动卡片悬停 (内容都放在卡片内)。
    void watchDescendants() {
        for (QObject* o : findChildren<QObject*>()) o->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject* obj, QEvent* ev) override {
        if (ev->type() == QEvent::Enter) {
            setHoverTarget(true);
        } else if (ev->type() == QEvent::Leave) {
            // 在子控件之间移动时也会收到 Leave; 光标仍在卡片内就不算离开。
            if (!rect().contains(mapFromGlobal(QCursor::pos()))) setHoverTarget(false);
        }
        return QFrame::eventFilter(obj, ev);
    }

    void paintEvent(QPaintEvent* ev) override {
        QFrame::paintEvent(ev);   // 先画主题背景/图片/边框
        if (m_hover <= 0.001) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF inner = QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0);
        QPainterPath clip;
        clip.addRoundedRect(inner, 13.0, 13.0);
        QColor from = m_hoverFrom.isValid() ? m_hoverFrom : QColor(40, 60, 100);
        QColor to = m_hoverTo.isValid() ? m_hoverTo : QColor(20, 35, 60);
        from.setAlphaF(qBound(0.0, 0.38 * m_hover, 1.0));
        to.setAlphaF(qBound(0.0, 0.18 * m_hover, 1.0));
        QLinearGradient g(inner.topLeft(), inner.bottomRight());
        g.setColorAt(0.0, from);
        g.setColorAt(1.0, to);
        p.fillPath(clip, g);
        if (m_border.isValid()) {
            QColor border = m_border;
            border.setAlphaF(qBound(0.0, 0.75 * m_hover, 1.0));
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(border, 1.0));
            p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 14.0, 14.0);
        }
    }

private:
    void setHoverTarget(bool on) {
        if (m_hoverTarget == on) return;
        m_hoverTarget = on;
        m_anim->stop();
        m_anim->setStartValue(m_hover);
        m_anim->setEndValue(on ? 1.0 : 0.0);
        m_anim->start();
    }

    QVariantAnimation* m_anim = nullptr;
    qreal m_hover = 0.0;
    bool m_hoverTarget = false;
    QColor m_hoverFrom;
    QColor m_hoverTo;
    QColor m_border;
};

// 消息框统一使用纯文本, 避免翻译/插件元数据中的标签被解析为富文本
void showPlainMessage(QWidget* parent, QMessageBox::Icon icon, const QString& title, const QString& text) {
    QMessageBox box(icon, title, text, QMessageBox::Ok, parent);
    box.setTextFormat(Qt::PlainText);
    box.exec();
}

class PluginDialog : public QDialog {


public:
    explicit PluginDialog(QWidget* parent, std::function<void()> onChanged)
        : QDialog(parent), m_onChanged(std::move(onChanged)) {
        setObjectName(QStringLiteral("pluginDialog"));
        setModal(true);
        resize(780, 720);
        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(24, 20, 24, 18);
        root->setSpacing(10);

        m_title = new QLabel(this);
        m_title->setObjectName(QStringLiteral("dialogTitle"));
        root->addWidget(m_title);

        m_langTitle = new QLabel(this);
        m_langTitle->setObjectName(QStringLiteral("dialogSectionTitle"));
        root->addWidget(m_langTitle);
        m_langHint = new QLabel(this);
        m_langHint->setObjectName(QStringLiteral("dialogHint"));
        m_langHint->setWordWrap(true);
        root->addWidget(m_langHint);
        m_langList = new QListWidget(this);
        m_langList->setMinimumHeight(120);
        root->addWidget(m_langList);

        m_uiTitle = new QLabel(this);
        m_uiTitle->setObjectName(QStringLiteral("dialogSectionTitle"));
        root->addWidget(m_uiTitle);
        m_uiHint = new QLabel(this);
        m_uiHint->setObjectName(QStringLiteral("dialogHint"));
        m_uiHint->setWordWrap(true);
        root->addWidget(m_uiHint);
        m_uiList = new QListWidget(this);
        m_uiList->setMinimumHeight(120);
        root->addWidget(m_uiList);

        m_fontTitle = new QLabel(this);
        m_fontTitle->setObjectName(QStringLiteral("dialogSectionTitle"));
        root->addWidget(m_fontTitle);
        m_fontHint = new QLabel(this);
        m_fontHint->setObjectName(QStringLiteral("dialogHint"));
        m_fontHint->setWordWrap(true);
        root->addWidget(m_fontHint);
        m_fontCombo = new QComboBox(this);
        m_fontCombo->setMaxVisibleItems(20);
        root->addWidget(m_fontCombo);

        m_errors = new QLabel(this);
        m_errors->setObjectName(QStringLiteral("pluginErrors"));
        m_errors->setWordWrap(true);
        m_errors->hide();
        root->addWidget(m_errors);

        m_hint = new QLabel(this);
        m_hint->setObjectName(QStringLiteral("dialogHint"));
        m_hint->setWordWrap(true);
        root->addWidget(m_hint);

        auto* buttons = new QHBoxLayout();
        m_import = new QPushButton(this);
        m_reload = new QPushButton(this);
        m_openDir = new QPushButton(this);
        m_close = new QPushButton(this);
        m_import->setObjectName(QStringLiteral("primaryButton"));
        for (QPushButton* b : { m_import, m_reload, m_openDir, m_close }) b->setCursor(Qt::PointingHandCursor);
        buttons->addWidget(m_import);
        buttons->addWidget(m_reload);
        buttons->addWidget(m_openDir);
        buttons->addStretch(1);
        buttons->addWidget(m_close);
        root->addLayout(buttons);

        QObject::connect(m_langList, &QListWidget::itemSelectionChanged, this, [this]() {
            const QListWidgetItem* it = m_langList->currentItem();
            if (!it) return;
            const QString id = it->data(Qt::UserRole).toString();
            if (id == ps::languageSelection()) return;
            if (ps::setActiveLanguage(id)) {
                retranslate();
                if (m_onChanged) m_onChanged();
            }
        });
        QObject::connect(m_uiList, &QListWidget::itemSelectionChanged, this, [this]() {
            const QListWidgetItem* it = m_uiList->currentItem();
            if (!it) return;
            const QString id = it->data(Qt::UserRole).toString();
            if (id == ps::activeUiId()) return;
            if (ps::setActiveUi(id)) {
                retranslate();
                if (m_onChanged) m_onChanged();
            }
        });
        QObject::connect(m_import, &QPushButton::clicked, this, [this]() { importZip(); });
        QObject::connect(m_fontCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            const QString sel = m_fontCombo->currentData().toString();
            if (sel.isEmpty() || sel == ps::fontSelection()) return;
            if (ps::setFontSelection(sel)) {
                retranslate();
                if (m_onChanged) m_onChanged();
            }
        });
        QObject::connect(m_reload, &QPushButton::clicked, this, [this]() {
            ps::refreshPlugins();
            retranslate();
            if (m_onChanged) m_onChanged();
        });
        QObject::connect(m_openDir, &QPushButton::clicked, this, [this]() {
            const QString dir = ps::pluginUserDir();
            QDir().mkpath(dir);
            QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
        });
        QObject::connect(m_close, &QPushButton::clicked, this, [this]() { accept(); });

        retranslate();
    }

private:
    void retranslate() {
        for (QLabel* l : findChildren<QLabel*>()) l->setTextFormat(Qt::PlainText);
        setWindowTitle(ps::tr(QString::fromUtf8("插件管理")));
        m_title->setText(ps::tr(QString::fromUtf8("插件管理")));
        m_langTitle->setText(ps::tr(QString::fromUtf8("语言插件")));
        m_langHint->setText(ps::tr(QString::fromUtf8("选择界面语言。子程序在下次启动时使用所选语言。")));
        m_uiTitle->setText(ps::tr(QString::fromUtf8("UI 插件")));
        m_uiHint->setText(ps::tr(QString::fromUtf8("选择界面主题。主题可自定义配色、渐变与字体；子程序在下次启动时使用所选主题。")));
        m_fontTitle->setText(ps::tr(QString::fromUtf8("字体")));
        m_fontHint->setText(ps::tr(QString::fromUtf8("字体跟随主题；主题未指定时使用系统默认字体。子程序在下次启动时使用所选字体。")));
        m_import->setText(ps::tr(QString::fromUtf8("导入插件 (.zip)...")));
        m_reload->setText(ps::tr(QString::fromUtf8("重新扫描")));
        m_openDir->setText(ps::tr(QString::fromUtf8("打开插件目录")));
        m_close->setText(ps::tr(QString::fromUtf8("关闭")));
        m_hint->setText(ps::tr(QString::fromUtf8("插件包为 .zip，顶层必须包含 meta.json；语言文件放在 lang/，UI 的 QSS 放在 ui/，图片放在 images/；配色、渐变与字体在 meta.json 的 ui 字段中定义。规范与示例见 plugins/README.md。")));
        populateLists();
        populateFonts();
        refreshErrors();
    }

    void populateLists() {
        {
            QSignalBlocker blocker(m_langList);
            m_langList->clear();
            QString autoLabel = ps::tr(QString::fromUtf8("自动（系统语言）"));
            const QString resolvedLang = activeLanguageName();
            if (!resolvedLang.isEmpty()) autoLabel += QStringLiteral(" — ") + resolvedLang;
            auto* autoItem = new QListWidgetItem(autoLabel);
            autoItem->setData(Qt::UserRole, QStringLiteral("auto"));
            autoItem->setToolTip(ps::tr(QString::fromUtf8("根据系统语言自动选择；无法识别时使用 English。")));
            m_langList->addItem(autoItem);
            QVector<ps::PluginInfo> languagePlugins = ps::pluginsOfType(QStringLiteral("language"));
            auto langRank = [](const QString& pluginId) {
                if (pluginId == QStringLiteral("zh-hans")) return 0;
                if (pluginId == QStringLiteral("zh-hant")) return 1;
                if (pluginId == QStringLiteral("english")) return 2;
                return 3;
            };
            std::sort(languagePlugins.begin(), languagePlugins.end(),
                [&](const ps::PluginInfo& a, const ps::PluginInfo& b) {
                    const int ra = langRank(a.id), rb = langRank(b.id);
                    return ra != rb ? ra < rb : a.name < b.name;
                });
            for (const ps::PluginInfo& p : languagePlugins) {
                QString label = p.languageName;
                if (p.name != p.languageName && !p.name.isEmpty()) label += QStringLiteral(" — ") + p.name;
                label += QStringLiteral("  [") + p.id + QStringLiteral(" ") + p.version + QStringLiteral("]");
                auto* it = new QListWidgetItem(label);
                it->setData(Qt::UserRole, p.id);
                it->setToolTip(pluginTooltip(p));
                m_langList->addItem(it);
            }
            int row = 0;
            for (int i = 0; i < m_langList->count(); ++i) {
                if (m_langList->item(i)->data(Qt::UserRole).toString() == ps::languageSelection()) { row = i; break; }
            }
            m_langList->setCurrentRow(row);
        }
        {
            QSignalBlocker blocker(m_uiList);
            m_uiList->clear();
            auto* builtin = new QListWidgetItem(ps::tr(QString::fromUtf8("基础主题（内置）")));
            builtin->setData(Qt::UserRole, QString());
            builtin->setToolTip(ps::tr(QString::fromUtf8("内置深色基础主题")));
            m_uiList->addItem(builtin);
            for (const ps::PluginInfo& p : ps::pluginsOfType(QStringLiteral("ui"))) {
                const QString label = p.name + QStringLiteral("  [") + p.id + QStringLiteral(" ") + p.version + QStringLiteral("]");
                auto* it = new QListWidgetItem(label);
                it->setData(Qt::UserRole, p.id);
                it->setToolTip(pluginTooltip(p));
                m_uiList->addItem(it);
            }
            int row = 0;
            for (int i = 0; i < m_uiList->count(); ++i) {
                if (m_uiList->item(i)->data(Qt::UserRole).toString() == ps::activeUiId()) { row = i; break; }
            }
            m_uiList->setCurrentRow(row);
        }
    }

    void populateFonts() {
        QSignalBlocker blocker(m_fontCombo);
        m_fontCombo->clear();
        auto addChoice = [&](const QString& label, const QString& value, const QString& tip) {
            m_fontCombo->addItem(label, value);
            const int i = m_fontCombo->count() - 1;
            if (!tip.isEmpty()) m_fontCombo->setItemData(i, tip, Qt::ToolTipRole);
        };
        addChoice(ps::tr(QString::fromUtf8("跟随主题")), QStringLiteral("auto"),
                  ps::tr(QString::fromUtf8("使用当前 UI 插件指定的字体；未指定时使用系统默认字体。")));
        addChoice(ps::tr(QString::fromUtf8("系统默认")), QStringLiteral("system"),
                  ps::tr(QString::fromUtf8("使用系统默认字体。")));
        const QStringList theme = ps::themeFonts();
        const QStringList installed = ps::selectableFontFamilies();
        QStringList listed;
        if (!theme.isEmpty()) {
            m_fontCombo->insertSeparator(m_fontCombo->count());
            for (const QString& fam : theme) {
                if (listed.contains(fam)) continue;
                listed.append(fam);
                addChoice(fam, fam, ps::tr(QString::fromUtf8("主题推荐字体")));
            }
        }
        if (!installed.isEmpty()) {
            m_fontCombo->insertSeparator(m_fontCombo->count());
            for (const QString& fam : installed) {
                if (listed.contains(fam)) continue;
                addChoice(fam, fam, QString());
            }
        }
        const QString cur = ps::fontSelection();
        int row = -1;
        for (int i = 0; i < m_fontCombo->count(); ++i) {
            if (m_fontCombo->itemData(i).toString() == cur) { row = i; break; }
        }
        if (row < 0 && cur != QStringLiteral("auto") && cur != QStringLiteral("system")) {
            addChoice(cur, cur, ps::tr(QString::fromUtf8("当前字体")));
            row = m_fontCombo->count() - 1;
        }
        m_fontCombo->setCurrentIndex(row < 0 ? 0 : row);
    }

    QString pluginTooltip(const ps::PluginInfo& p) const {

        QStringList lines;
        if (!p.description.isEmpty()) lines << p.description;
        if (!p.author.isEmpty()) lines << (ps::tr(QString::fromUtf8("作者：")) + p.author);
        if (!p.license.isEmpty()) lines << (ps::tr(QString::fromUtf8("许可：")) + p.license);
        if (!p.locale.isEmpty()) lines << (ps::tr(QString::fromUtf8("语言：")) + p.locale);
        lines << displayPathForUi(p.sourcePath);
        return lines.join(QStringLiteral("\n"));
    }

    void refreshErrors() {
        const QStringList errs = ps::pluginErrors();
        if (errs.isEmpty()) { m_errors->clear(); m_errors->hide(); return; }
        QStringList shown = errs.mid(0, 5);
        QString text = ps::tr(QString::fromUtf8("加载错误：")) + QStringLiteral("\n") + shown.join(QStringLiteral("\n"));
        if (errs.size() > 5) text += QStringLiteral("\n") + ps::tr(QString::fromUtf8("... 还有 %1 条")).arg(errs.size() - 5);
        m_errors->setText(text);
        m_errors->show();
    }

    void importZip() {
        const QString path = QFileDialog::getOpenFileName(this, ps::tr(QString::fromUtf8("导入插件包")),
            QDir::homePath(), ps::tr(QString::fromUtf8("插件包 (*.zip)")));
        if (path.isEmpty()) return;
        QString err;
        if (!ps::importPluginZip(path, &err)) {
            showPlainMessage(this, QMessageBox::Warning, ps::tr(QString::fromUtf8("导入失败")), err);
            return;
        }
        retranslate();
        if (m_onChanged) m_onChanged();
        showPlainMessage(this, QMessageBox::Information, ps::tr(QString::fromUtf8("导入成功")),
            ps::tr(QString::fromUtf8("插件已导入并加载，请在列表中选择以启用。")));
    }

    std::function<void()> m_onChanged;
    QLabel* m_langTitle = nullptr;
    QLabel* m_langHint = nullptr;
    QLabel* m_uiTitle = nullptr;
    QLabel* m_uiHint = nullptr;
    QLabel* m_title = nullptr;
    QLabel* m_fontTitle = nullptr;
    QLabel* m_fontHint = nullptr;
    QComboBox* m_fontCombo = nullptr;
    QLabel* m_errors = nullptr;
    QLabel* m_hint = nullptr;
    QListWidget* m_langList = nullptr;
    QListWidget* m_uiList = nullptr;
    QPushButton* m_import = nullptr;
    QPushButton* m_reload = nullptr;
    QPushButton* m_openDir = nullptr;
    QPushButton* m_close = nullptr;
};

class LauncherWindow : public QWidget {
public:
    explicit LauncherWindow(QWidget* parent = nullptr) : QWidget(parent) {
        setObjectName(QStringLiteral("launcherRoot"));
        setAttribute(Qt::WA_StyledBackground, true);
        setMinimumSize(1140, 640);
        resize(1220, 680);
        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(32, 26, 32, 22);
        root->setSpacing(16);

        auto* header = new QHBoxLayout();
        header->setSpacing(14);
        m_logo = new QLabel(this);
        m_logo->setFixedSize(48, 48);
        m_logo->setAlignment(Qt::AlignCenter);
        header->addWidget(m_logo);
        auto* titles = new QVBoxLayout();
        titles->setSpacing(2);
        m_title = new QLabel(this);
        m_title->setObjectName(QStringLiteral("launcherTitle"));
        titles->addWidget(m_title);
        m_subtitle = new QLabel(this);
        m_subtitle->setObjectName(QStringLiteral("launcherSubtitle"));
        titles->addWidget(m_subtitle);
        header->addLayout(titles);
        header->addStretch(1);
        m_pluginButton = new QPushButton(this);
        m_pluginButton->setCursor(Qt::PointingHandCursor);
        header->addWidget(m_pluginButton);
        root->addLayout(header);

        m_section = new QLabel(this);
        m_section->setObjectName(QStringLiteral("launcherSection"));
        root->addWidget(m_section);

        auto* cardsLayout = new QHBoxLayout();
        cardsLayout->setSpacing(18);
        for (const ProgramDef& def : programDefs()) {
            auto* card = new ProgramCard(this);
            card->setObjectName(QStringLiteral("programCard"));
            card->setMinimumHeight(305);
            card->setMaximumHeight(345);
            auto* cl = new QVBoxLayout(card);
            cl->setContentsMargins(20, 18, 20, 16);
            cl->setSpacing(9);
            Card c;
            c.id = def.id;
            c.nameSource = def.name;
            c.descSource = def.desc;
            c.frame = card;
            auto* top = new QHBoxLayout();
            top->setSpacing(14);
            c.icon = new QLabel(card);
            c.icon->setObjectName(QStringLiteral("programIcon"));
            c.icon->setFixedSize(56, 56);
            c.icon->setAlignment(Qt::AlignCenter);
            c.icon->setPixmap(makeProgramIcon(def.id));
            top->addWidget(c.icon);
            auto* titles = new QVBoxLayout();
            titles->setSpacing(3);
            c.eyebrow = new QLabel(def.tag, card);
            c.eyebrow->setObjectName(QStringLiteral("cardEyebrow"));
            titles->addWidget(c.eyebrow);
            c.title = new QLabel(card);
            c.title->setObjectName(QStringLiteral("programTitle"));
            c.title->setWordWrap(true);
            titles->addWidget(c.title);
            top->addLayout(titles, 1);
            cl->addLayout(top);
            c.desc = new QLabel(card);
            c.desc->setObjectName(QStringLiteral("programDesc"));
            c.desc->setWordWrap(true);
            c.desc->setAlignment(Qt::AlignTop | Qt::AlignLeft);
            cl->addWidget(c.desc, 1);
            auto* tagRow = new QHBoxLayout();
            tagRow->setSpacing(6);
            for (const QString& tag : def.tags) {
                auto* chip = new QLabel(tag, card);
                chip->setObjectName(QStringLiteral("tagChip"));
                tagRow->addWidget(chip);
            }
            tagRow->addStretch(1);
            cl->addLayout(tagRow);
            // 引擎选择
            auto* engineRow = new QHBoxLayout();
            engineRow->setSpacing(8);
            c.engineLabel = new QLabel(card);
            c.engineLabel->setObjectName(QStringLiteral("valueLabel"));
            c.engine = new QComboBox(card);
            c.engine->addItem(QStringLiteral("NVIDIA GPU"), QStringLiteral("gpu"));
            c.engine->addItem(QStringLiteral("CPU (AVX2)"), QStringLiteral("cpu"));
            c.engine->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            engineRow->addWidget(c.engineLabel);
            engineRow->addWidget(c.engine, 1);
            cl->addLayout(engineRow);
            // 并行线程 + 自动测试
            auto* threadRow = new QHBoxLayout();
            threadRow->setSpacing(8);
            c.threadsLabel = new QLabel(card);
            c.threadsLabel->setObjectName(QStringLiteral("valueLabel"));
            c.threads = new QSpinBox(card);
            c.threads->setRange(1, hostThreadCount());
            c.threads->setValue(hostThreadCount());
            c.threads->setFixedWidth(74);
            c.testButton = new QPushButton(card);
            c.testButton->setObjectName(QStringLiteral("chipButton"));
            c.testButton->setCursor(Qt::PointingHandCursor);
            threadRow->addWidget(c.threadsLabel);
            threadRow->addWidget(c.threads);
            threadRow->addWidget(c.testButton);
            threadRow->addStretch(1);
            cl->addLayout(threadRow);
            auto* row = new QHBoxLayout();
            c.status = new QLabel(card);
            c.status->setObjectName(QStringLiteral("programStatus"));
            row->addWidget(c.status);
            row->addStretch(1);
            c.button = new QPushButton(card);
            c.button->setObjectName(QStringLiteral("launchButton"));
            c.button->setCursor(Qt::PointingHandCursor);
            row->addWidget(c.button);
            cl->addLayout(row);
            auto* shadow = new QGraphicsDropShadowEffect(card);
            shadow->setBlurRadius(30);
            shadow->setOffset(0, 8);
            shadow->setColor(QColor(0, 0, 0, 120));
            card->setGraphicsEffect(shadow);
            card->watchDescendants();
            cardsLayout->addWidget(card, 1);
            QObject::connect(c.button, &QPushButton::clicked, this, [this, id = c.id]() { launch(id); });
            QObject::connect(c.engine, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                             [this, id = c.id](int) { onCardSettingsChanged(id); });
            QObject::connect(c.threads, QOverload<int>::of(&QSpinBox::valueChanged), this,
                             [this, id = c.id](int) { onCardSettingsChanged(id); });
            QObject::connect(c.testButton, &QPushButton::clicked, this,
                             [this, id = c.id]() { onAutoTest(id); });
            m_cards.append(c);
        }
        root->addLayout(cardsLayout);
        root->addStretch(1);

        m_footer = new QLabel(this);
        m_footer->setObjectName(QStringLiteral("footerInfo"));
        m_footer->setWordWrap(true);
        root->addWidget(m_footer);

        QObject::connect(m_pluginButton, &QPushButton::clicked, this, [this]() { showPluginManager(); });

        retranslate();
    }

    void showPluginManager() {
        PluginDialog dlg(this, [this]() { retranslate(); });
        dlg.exec();
    }

    void retranslate() {
        setWindowTitle(ps::tr(QString::fromUtf8("物理仿真套件 · Physics Simulator")));
        m_title->setText(ps::tr(QString::fromUtf8("物理仿真套件")));
        m_subtitle->setText(ps::tr(QString::fromUtf8("一系列物理仿真软件 · Physics Simulator")));
        m_section->setText(ps::tr(QString::fromUtf8("程序")));
        m_pluginButton->setText(ps::tr(QString::fromUtf8("插件管理")));
        for (Card& c : m_cards) {
            c.title->setText(ps::tr(c.nameSource));
            c.desc->setText(ps::tr(c.descSource));
            c.icon->setPixmap(makeProgramIcon(c.id));
            c.button->setText(ps::tr(QString::fromUtf8("启动")));
            c.engineLabel->setText(ps::tr(QString::fromUtf8("引擎")));
            c.threadsLabel->setText(ps::tr(QString::fromUtf8("并行线程")));
            c.testButton->setText(ps::tr(QString::fromUtf8("自动测试")));
            c.engine->setToolTip(ps::tr(QString::fromUtf8("启动时使用的计算引擎。缺少所选引擎的可执行文件时自动回退到另一个已构建的引擎。")));
            c.threads->setToolTip(ps::tr(QString::fromUtf8("CPU 引擎的并行线程数（OpenMP）。")));
            c.testButton->setToolTip(ps::tr(QString::fromUtf8("立即运行 CPU 线程自动测试，并将最快线程数保存到并行线程设置。")));
            c.frame->setThemeColors(QColor(ps::paletteValue(QStringLiteral("cardHoverFrom"))),
                                    QColor(ps::paletteValue(QStringLiteral("cardHoverTo"))),
                                    QColor(ps::paletteValue(QStringLiteral("borderHover"))));
        }
        refreshPrograms();
        QString lang = activeLanguageName();
        if (lang.isEmpty()) lang = ps::tr(QString::fromUtf8("中文（内置）"));
        if (ps::languageIsAuto()) lang += ps::tr(QString::fromUtf8("（自动）"));
        const QString theme = ps::activeUiId().isEmpty()
            ? ps::tr(QString::fromUtf8("基础主题")) : activeUiName();
        QString info = ps::tr(QString::fromUtf8("语言：")) + lang
            + QStringLiteral("    ") + ps::tr(QString::fromUtf8("主题：")) + theme
            + QStringLiteral("    ") + ps::tr(QString::fromUtf8("字体：")) + displayFontName()
            + QStringLiteral("    ") + ps::tr(QString::fromUtf8("插件：")) + QString::number(ps::plugins().size());
        if (!ps::pluginErrors().isEmpty())
            info += QStringLiteral("    ") + ps::tr(QString::fromUtf8("加载错误：")) + QString::number(ps::pluginErrors().size());
        m_footer->setText(info);
        ps::applyUnifiedUi(this);
        refreshLogo();
    }

private:
    struct Card {
        QString id;
        QString nameSource;
        QString descSource;
        ProgramCard* frame = nullptr;
        QLabel* icon = nullptr;
        QLabel* eyebrow = nullptr;
        QLabel* title = nullptr;
        QLabel* desc = nullptr;
        QLabel* status = nullptr;
        QPushButton* button = nullptr;
        QLabel* engineLabel = nullptr;
        QComboBox* engine = nullptr;
        QLabel* threadsLabel = nullptr;
        QSpinBox* threads = nullptr;
        QPushButton* testButton = nullptr;
    };

    void refreshPrograms() {
        for (Card& c : m_cards) {
            const QString gpuExe = programBinaryForEngine(c.id, QStringLiteral("gpu"));
            const QString cpuExe = programBinaryForEngine(c.id, QStringLiteral("cpu"));
            const bool gpuOk = !gpuExe.isEmpty();
            const bool cpuOk = !cpuExe.isEmpty();
            LaunchSettings s = loadLaunchSettings(c.id);
            QString engine = s.engine;
            if (engine == QLatin1String("cpu") && !cpuOk && gpuOk) engine = QStringLiteral("gpu");
            if (engine == QLatin1String("gpu") && !gpuOk && cpuOk) engine = QStringLiteral("cpu");
            {
                const QSignalBlocker b1(c.engine), b2(c.threads);
                if (auto* model = qobject_cast<QStandardItemModel*>(c.engine->model())) {
                    if (QStandardItem* g = model->item(c.engine->findData(QStringLiteral("gpu")))) g->setEnabled(gpuOk);
                    if (QStandardItem* cpu = model->item(c.engine->findData(QStringLiteral("cpu")))) cpu->setEnabled(cpuOk);
                }
                c.engine->setCurrentIndex(c.engine->findData(engine));
                c.threads->setRange(1, hostThreadCount());
                c.threads->setValue(qBound(1, s.threads, hostThreadCount()));
                const bool cpu = (engine == QLatin1String("cpu"));
                c.threads->setEnabled(cpu && cpuOk);
                c.testButton->setEnabled(cpu && cpuOk);
            }
            const bool anyOk = gpuOk || cpuOk;
            c.status->setProperty("built", anyOk);
            c.status->setText((anyOk ? QStringLiteral("● ") : QStringLiteral("○ "))
                + ps::tr(anyOk ? QString::fromUtf8("已构建") : QString::fromUtf8("未构建")));
            repolish(c.status);
            QString tip;
            tip += ps::tr(QString::fromUtf8("GPU：")) + (gpuOk ? gpuExe : ps::tr(QString::fromUtf8("(未构建)")));
            tip += QStringLiteral("\n") + ps::tr(QString::fromUtf8("CPU：")) + (cpuOk ? cpuExe : ps::tr(QString::fromUtf8("(未构建)")));
            if (!anyOk)
                tip = ps::tr(QString::fromUtf8("未找到可执行文件。请在仓库根目录运行 ./build.sh 构建全部程序。"));
            c.status->setToolTip(tip);
            c.engine->setToolTip(tip);
        }
    }

    void onCardSettingsChanged(const QString& id) {
        for (Card& c : m_cards) {
            if (c.id != id) continue;
            LaunchSettings s;
            s.engine = c.engine->currentData().toString();
            if (s.engine.isEmpty()) s.engine = QStringLiteral("gpu");
            s.threads = c.threads->value();
            saveLaunchSettings(id, s);
            const bool cpu = (s.engine == QLatin1String("cpu"));
            const bool cpuOk = !programBinaryForEngine(id, QStringLiteral("cpu")).isEmpty();
            c.threads->setEnabled(cpu && cpuOk);
            c.testButton->setEnabled(cpu && cpuOk);
            return;
        }
    }

    // 运行 CPU 引擎的 --autotune (异步, 不阻塞界面), 解析最快线程数并写入并行线程设置。
    void onAutoTest(const QString& id) {
        Card* card = nullptr;
        for (Card& c : m_cards) if (c.id == id) { card = &c; break; }
        if (!card) return;
        const QString exe = programBinaryForEngine(id, QStringLiteral("cpu"));
        if (exe.isEmpty()) {
            showPlainMessage(this, QMessageBox::Warning, ps::tr(QString::fromUtf8("自动测试")),
                ps::tr(QString::fromUtf8("未找到 CPU 引擎可执行文件。\n\n请在仓库根目录运行 ./build.sh 构建全部程序。")));
            return;
        }
        card->testButton->setEnabled(false);
        card->testButton->setText(ps::tr(QString::fromUtf8("测试中…")));
        auto* proc = new QProcess(this);
        auto restoreCard = [this, id]() {
            for (Card& c : m_cards) {
                if (c.id != id) continue;
                const bool cpu = c.engine->currentData().toString() == QLatin1String("cpu");
                const bool cpuOk = !programBinaryForEngine(id, QStringLiteral("cpu")).isEmpty();
                c.testButton->setEnabled(cpu && cpuOk);
                c.testButton->setText(ps::tr(QString::fromUtf8("自动测试")));
                return;
            }
        };
        QObject::connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, id, proc, restoreCard](int code, QProcess::ExitStatus st) {
                if (proc->property("handled").toBool()) { proc->deleteLater(); return; }
                proc->setProperty("handled", true);
                const bool timedOut = proc->property("timedOut").toBool();
                const QByteArray errOut = proc->readAllStandardError();
                const QByteArray stdOut = proc->readAllStandardOutput();
                restoreCard();
                if (timedOut || st != QProcess::NormalExit || code != 0) {
                    QString err = QString::fromLocal8Bit(errOut).trimmed();
                    if (timedOut) err = ps::tr(QString::fromUtf8("测试超时"));
                    if (err.isEmpty()) err = QString::number(code);
                    showPlainMessage(this, QMessageBox::Warning, ps::tr(QString::fromUtf8("自动测试")),
                        ps::tr(QString::fromUtf8("自动测试失败：%1")).arg(err));
                    proc->deleteLater();
                    return;
                }
                int best = 0;
                const QString out = QString::fromLocal8Bit(stdOut);
                for (const QString& line : out.split(QLatin1Char('\n'))) {
                    const QString key = QStringLiteral("CPU_AUTOTUNE_THREADS=");
                    if (line.trimmed().startsWith(key)) {
                        bool ok = false;
                        const int v = line.trimmed().mid(key.size()).toInt(&ok);
                        if (ok) best = v;
                    }
                }
                if (best < 1) {
                    showPlainMessage(this, QMessageBox::Warning, ps::tr(QString::fromUtf8("自动测试")),
                        ps::tr(QString::fromUtf8("自动测试失败：未获得有效结果")));
                    proc->deleteLater();
                    return;
                }
                for (Card& c : m_cards) {
                    if (c.id != id) continue;
                    best = qBound(1, best, c.threads->maximum());
                    {
                        const QSignalBlocker b(c.threads);
                        c.threads->setValue(best);
                    }
                    LaunchSettings s;
                    s.engine = c.engine->currentData().toString();
                    if (s.engine.isEmpty()) s.engine = QStringLiteral("gpu");
                    s.threads = best;
                    saveLaunchSettings(id, s);
                    break;
                }
                proc->deleteLater();
            });
        QObject::connect(proc, &QProcess::errorOccurred, this,
            [this, proc, restoreCard](QProcess::ProcessError e) {
                if (e != QProcess::FailedToStart || proc->property("handled").toBool()) return;
                proc->setProperty("handled", true);
                restoreCard();
                showPlainMessage(this, QMessageBox::Warning, ps::tr(QString::fromUtf8("自动测试")),
                    ps::tr(QString::fromUtf8("自动测试失败：%1")).arg(proc->errorString()));
                proc->deleteLater();
            });
        QTimer::singleShot(30000, proc, [proc]() {
            if (proc->state() != QProcess::NotRunning) {
                proc->setProperty("timedOut", true);
                proc->kill();
            }
        });
        proc->start(exe, QStringList() << QStringLiteral("--autotune"));
    }

    void refreshLogo() {
        const QPixmap pm = ps::uiLogoPixmap();
        if (pm.isNull()) {
            m_logo->clear();
            m_logo->hide();
        } else {
            m_logo->setPixmap(pm.scaled(m_logo->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
            m_logo->show();
        }
    }

    void launch(const QString& id) {
        const ProgramDef* def = findProgramDef(id);
        const QString name = def ? ps::tr(def->name) : id;
        const ProgramStart start = resolveProgramStart(id);
        if (start.exe.isEmpty()) {
            showPlainMessage(this, QMessageBox::Warning, ps::tr(QString::fromUtf8("未找到程序")),
                ps::tr(QString::fromUtf8("未找到 %1 的可执行文件。\n\n请在仓库根目录运行 ./build.sh 构建全部程序。")).arg(name));
            return;
        }
        if (!QProcess::startDetached(start.exe, start.args, QFileInfo(start.exe).absolutePath())) {
            showPlainMessage(this, QMessageBox::Warning, ps::tr(QString::fromUtf8("启动失败")),
                ps::tr(QString::fromUtf8("无法启动 %1：\n%2")).arg(name, start.exe));
        }
    }

    QLabel* m_title = nullptr;
    QLabel* m_subtitle = nullptr;
    QLabel* m_section = nullptr;
    QLabel* m_logo = nullptr;
    QLabel* m_footer = nullptr;
    QPushButton* m_pluginButton = nullptr;
    QVector<Card> m_cards;
};

// 终端安全输出: 转义控制字符 (ESC/C0/C1/换行) 并限制长度, 避免插件元数据注入终端控制序列。
QString terminalSafe(const QString& in) {
    QString out;
    out.reserve(in.size());
    for (const QChar ch : in) {
        const ushort u = ch.unicode();
        if (u == 0x1b) out += QStringLiteral("\\e");
        else if (u == '\n') out += QStringLiteral("\\n");
        else if (u == '\r') out += QStringLiteral("\\r");
        else if (u == '\t') out += QStringLiteral("\\t");
        else if (u < 0x20 || (u >= 0x7f && u <= 0x9f))
            out += QStringLiteral("\\x") + QString::number(u, 16).rightJustified(2, QLatin1Char('0'));
        else out += ch;
        if (out.size() >= 512) { out += QStringLiteral("..."); break; }
    }
    return out;
}

void printList() {
    QTextStream out(stdout);
    out.setCodec("UTF-8");
    out << QString::fromUtf8("程序:\n");
    for (const ProgramDef& d : programDefs()) {
        const QString gpu = programBinaryForEngine(d.id, QStringLiteral("gpu"));
        const QString cpu = programBinaryForEngine(d.id, QStringLiteral("cpu"));
        const LaunchSettings s = loadLaunchSettings(d.id);
        out << QStringLiteral("  ") << d.id << QStringLiteral("  ") << d.name
            << QStringLiteral("  [engine=") << s.engine
            << QStringLiteral(", threads=") << QString::number(s.threads)
            << QStringLiteral("]") << QStringLiteral("\n");
        out << QStringLiteral("      GPU: ") << (gpu.isEmpty() ? QString::fromUtf8("(未构建)") : gpu) << QStringLiteral("\n");
        out << QStringLiteral("      CPU: ") << (cpu.isEmpty() ? QString::fromUtf8("(未构建)") : cpu) << QStringLiteral("\n");
    }
    out << QString::fromUtf8("插件 (") << ps::plugins().size() << QString::fromUtf8("):\n");
    for (const ps::PluginInfo& p : ps::plugins()) {
        out << QStringLiteral("  [") << terminalSafe(p.type) << QStringLiteral("] ") << terminalSafe(p.id)
            << QStringLiteral(" ") << terminalSafe(p.version) << QStringLiteral("  ") << terminalSafe(p.name)
            << QStringLiteral("  <- ") << terminalSafe(displayPathForUi(p.sourcePath)) << QStringLiteral("\n");
    }
    const QStringList errs = ps::pluginErrors();
    if (!errs.isEmpty()) {
        out << QString::fromUtf8("插件错误:\n");
        for (const QString& e : errs) out << QStringLiteral("  ") << terminalSafe(e) << QStringLiteral("\n");
    }
    QString lang = activeLanguageName();
    if (lang.isEmpty()) lang = QString::fromUtf8("简体中文(内置)");
    if (ps::languageIsAuto()) lang += QString::fromUtf8(" (自动)");
    out << QString::fromUtf8("语言: ") << terminalSafe(lang) << QStringLiteral(" [") << terminalSafe(ps::languageSelection())
        << QString::fromUtf8("] (系统检测: ") << terminalSafe(ps::systemLanguageId()) << QStringLiteral(")\n");
    const QString theme = activeUiName();
    out << QString::fromUtf8("主题: ") << (theme.isEmpty() ? QString::fromUtf8("基础主题") : terminalSafe(theme))
        << QStringLiteral(" [") << (ps::activeUiId().isEmpty() ? QStringLiteral("builtin") : terminalSafe(ps::activeUiId()))
        << QStringLiteral("]\n");
    QString fontName = ps::effectiveFontFamily();
    if (fontName.isEmpty() || fontName == ps::systemFontFamily()) fontName = QString::fromUtf8("系统默认");
    out << QString::fromUtf8("字体: ") << terminalSafe(fontName) << QStringLiteral(" [") << terminalSafe(ps::fontSelection()) << QStringLiteral("]\n");
    out.flush();
}

} // namespace

int main(int argc, char** argv) {
    // Windows: 默认无终端窗口; 带 --debug 时附加/新建控制台并立即显示日志
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--debug")) {
            g_debugConsole = true;
            ps::setupDebugConsole();
            break;
        }
    }
#if QT_VERSION >= QT_VERSION_CHECK(5, 6, 0) && QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    // 高 DPI 屏幕启用缩放与高分图标: 避免系统位图拉伸导致字体/界面发虚
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
#endif
    QApplication app(argc, argv);
    ps::initialize(&app);

    QCommandLineParser parser;
    parser.setApplicationDescription(QString::fromUtf8("物理仿真套件主入口：启动各物理仿真程序并管理语言/UI 插件"));
    parser.addHelpOption();
    QCommandLineOption listOpt(QStringList() << QStringLiteral("l") << QStringLiteral("list"),
        QString::fromUtf8("列出子程序与插件后退出"));
    QCommandLineOption openOpt(QStringLiteral("open"),
        QString::fromUtf8("启动指定子程序后退出 (nbody-gravity | micro-particles | fluid-particles | math-toolbox)"), QStringLiteral("id"));
    QCommandLineOption pluginDirOpt(QStringLiteral("plugin-dir"),
        QString::fromUtf8("打印用户插件目录后退出"));
    QCommandLineOption manageOpt(QStringList() << QStringLiteral("p") << QStringLiteral("plugins"),
        QString::fromUtf8("打开插件管理窗口"));
    QCommandLineOption debugOpt(QStringLiteral("debug"),
        QString::fromUtf8("显示调试终端窗口，并让启动的子程序也显示终端 (Windows 默认无终端窗口)"));
    parser.addOption(listOpt);
    parser.addOption(openOpt);
    parser.addOption(pluginDirOpt);
    parser.addOption(manageOpt);
    parser.addOption(debugOpt);
    parser.process(app);

    if (parser.isSet(pluginDirOpt)) {
        QTextStream out(stdout);
        out.setCodec("UTF-8");
        out << ps::pluginUserDir() << QStringLiteral("\n");
        return 0;
    }
    if (parser.isSet(listOpt)) {
        printList();
        return 0;
    }
    if (parser.isSet(openOpt)) {
        const QString id = normalizeProgramId(parser.value(openOpt));
        const ProgramStart start = resolveProgramStart(id);
        if (start.exe.isEmpty()) {
            fprintf(stderr, "error: program not built: %s\n", id.toUtf8().constData());
            return 1;
        }
        if (!QProcess::startDetached(start.exe, start.args, QFileInfo(start.exe).absolutePath())) {
            fprintf(stderr, "error: failed to start: %s\n", start.exe.toUtf8().constData());
            return 1;
        }
        return 0;
    }

    LauncherWindow win;
    win.show();
    if (parser.isSet(manageOpt)) {
        QTimer::singleShot(0, &win, [&win]() { win.showPluginManager(); });
    }
    return app.exec();
}
