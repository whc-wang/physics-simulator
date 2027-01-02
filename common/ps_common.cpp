#include "ps_common.h"

#include <QAbstractButton>
#include <QAction>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontInfo>
#include <QGroupBox>
#include <QHash>
#include <QIcon>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLabel>
#include <QLocale>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPen>
#include <QRegularExpression>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QUrl>
#include <QWidget>
#include <zlib.h>

#include <cerrno>
#include <cstdio>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <io.h>
#include <fcntl.h>
#include <cwchar>
#else
#include <sys/stat.h>
#include <sys/select.h>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace {

struct PsState {
    QStringList errors;
    QVector<ps::PluginInfo> valid;
    QHash<QString, QString> translations;
    QString activeLanguage;
    QString languageSetting = QStringLiteral("auto");
    QString activeUi;
    QString fontSetting = QStringLiteral("auto");   // auto / system / 字体族
    QString systemFontFamily;                       // 启动时记录的系统默认字体族
    QString defaultUiFontFamily;                    // 自动模式下的默认界面字体 (现代无衬线字体)
};

PsState g;

const ps::PluginInfo* findPlugin(const QString& id, const QString& type) {
    if (id.isEmpty()) return nullptr;
    for (const ps::PluginInfo& p : g.valid) {
        if (p.id == id && p.type == type) return &p;
    }
    return nullptr;
}

// 把 QLocale 名称 (如 zh-CN / zh-Hant-TW / en_US) 映射为语言插件 id。
// 只识别中文 (简/繁) 与英文; 其它语言返回空串。
QString languageIdFromLocale(const QString& raw) {
    QString l = raw;
    l.replace(QStringLiteral("_"), QStringLiteral("-"));
    l = l.toLower();
    if (l.contains(QStringLiteral("hant")) || l.startsWith(QStringLiteral("zh-tw"))
        || l.startsWith(QStringLiteral("zh-hk")) || l.startsWith(QStringLiteral("zh-mo"))) {
        return QStringLiteral("zh-hant");
    }
    if (l.contains(QStringLiteral("hans")) || l == QStringLiteral("zh")
        || l.startsWith(QStringLiteral("zh-cn")) || l.startsWith(QStringLiteral("zh-sg"))
        || l.startsWith(QStringLiteral("zh-"))) {
        return QStringLiteral("zh-hans");
    }
    if (l == QStringLiteral("en") || l.startsWith(QStringLiteral("en-"))) return QStringLiteral("english");
    return QString();
}

// 读取系统语言: 优先 QLocale::uiLanguages (例如 zh-CN, zh, zh-Hans-CN), 再退到 locale 名。
// 未知语言回退 english (按需求)。
QString detectSystemLanguageId() {
    const QLocale sys = QLocale::system();
    QStringList candidates = sys.uiLanguages();
    candidates.append(sys.name());
    for (const QString& raw : candidates) {
        const QString id = languageIdFromLocale(raw);
        if (!id.isEmpty()) return id;
    }
    return QStringLiteral("english");
}

// ---- 默认界面字体 ----
// 系统默认字体在中文 Windows 上常为宋体 (SimSun), 与深色主题搭配观感较差。
// 这里按平台/当前语言挑选一款已安装的现代无衬线界面字体, 找不到时回退系统默认字体。
bool fontFamilyInstalled(const QString& family) {
    if (family.isEmpty()) return false;
    static const QSet<QString> installed = [] {
        QSet<QString> s;
        const QStringList fams = QFontDatabase().families();
        for (const QString& f : fams) s.insert(f.toCaseFolded());
        return s;
    }();
    return installed.contains(family.toCaseFolded());
}

QString pickDefaultUiFontFamily() {
    QStringList prefs;
#if defined(Q_OS_WIN)
    const QString lang = g.activeLanguage.isEmpty() ? detectSystemLanguageId() : g.activeLanguage;
    if (lang == QStringLiteral("zh-hant")) {
        prefs << QStringLiteral("Microsoft JhengHei UI") << QStringLiteral("Microsoft JhengHei")
              << QStringLiteral("Microsoft YaHei UI") << QStringLiteral("Microsoft YaHei");
    } else if (lang == QStringLiteral("english")) {
        prefs << QStringLiteral("Segoe UI") << QStringLiteral("Microsoft YaHei UI")
              << QStringLiteral("Microsoft YaHei");
    } else {
        prefs << QStringLiteral("Microsoft YaHei UI") << QStringLiteral("Microsoft YaHei")
              << QStringLiteral("Segoe UI");
    }
#elif defined(Q_OS_MACOS)
    prefs << QStringLiteral("PingFang SC") << QStringLiteral("Helvetica Neue");
#else
    prefs << QStringLiteral("Noto Sans CJK SC") << QStringLiteral("Noto Sans SC")
          << QStringLiteral("Source Han Sans SC") << QStringLiteral("WenQuanYi Micro Hei")
          << QStringLiteral("Noto Sans") << QStringLiteral("DejaVu Sans");
#endif
    for (const QString& fam : prefs) {
        if (fontFamilyInstalled(fam)) return fam;
    }
    return QString();
}

QString defaultUiFontFamily() {
    if (g.defaultUiFontFamily.isEmpty()) g.defaultUiFontFamily = pickDefaultUiFontFamily();
    if (!g.defaultUiFontFamily.isEmpty()) return g.defaultUiFontFamily;
    if (g.systemFontFamily.isEmpty())
        g.systemFontFamily = QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
    return g.systemFontFamily;
}

// 根据当前选择 (auto 或显式插件 id) 解析出有效语言插件 id。
QString resolveActiveLanguageId() {
    const bool autoMode = g.languageSetting.isEmpty() || g.languageSetting == QStringLiteral("auto");
    const QString desired = autoMode ? detectSystemLanguageId() : g.languageSetting;
    if (findPlugin(desired, "language")) return desired;
    // 检测到/选择的语言包不存在时回退英文 (若英文包也缺失, 再退简体/内置中文源文本)。
    if (findPlugin(QStringLiteral("english"), "language")) return QStringLiteral("english");
    if (findPlugin(QStringLiteral("zh-hans"), "language")) return QStringLiteral("zh-hans");
    return QString();
}

QString lc(const char* s) { return QString::fromLatin1(s); }

QString jsonString(const QJsonObject& obj, const QString& key) {
    return obj.value(key).toString();
}

bool isSafeRelativePath(const QString& rel) {
    if (rel.isEmpty() || rel.startsWith("/") || rel.contains("\\")) return false;
    const QStringList parts = rel.split("/");
    for (const QString& part : parts) {
        if (part.isEmpty() || part == "." || part == "..") return false;
    }
    return true;
}

bool readJsonObject(const QString& path, QJsonObject* out, QString* err) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (err) *err = QStringLiteral("无法读取 ") + path;
        return false;
    }
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        if (err) *err = QStringLiteral("不是合法 JSON 对象: ") + path;
        return false;
    }
    *out = doc.object();
    return true;
}

// ---- ZIP 读取 (只支持插件所需的 stored/deflate; 从中央目录读取, 兼容 data descriptor) ----

quint16 rd16(const QByteArray& d, int off) {
    return static_cast<quint16>(static_cast<quint8>(d.at(off))
                              | (static_cast<quint16>(static_cast<quint8>(d.at(off + 1))) << 8));
}

quint32 rd32(const QByteArray& d, int off) {
    return static_cast<quint32>(static_cast<quint8>(d.at(off)))
         | (static_cast<quint32>(static_cast<quint8>(d.at(off + 1))) << 8)
         | (static_cast<quint32>(static_cast<quint8>(d.at(off + 2))) << 16)
         | (static_cast<quint32>(static_cast<quint8>(d.at(off + 3))) << 24);
}

struct ZipEntry {
    QString name;
    QByteArray rawName;
    quint16 method = 0;
    quint32 crc = 0;
    quint32 compSize = 0;
    quint32 uncompSize = 0;
    quint32 localOffset = 0;
};

constexpr int MAX_ZIP_ENTRIES = 1000;

bool parseZip(const QByteArray& data, QVector<ZipEntry>* entries, QString* err) {
    if (data.size() < 22) { if (err) *err = QStringLiteral("ZIP 太小"); return false; }
    int eocd = -1;
    const int minOff = qMax(0, data.size() - 22 - 65535);
    for (int i = data.size() - 22; i >= minOff; --i) {
        if (rd32(data, i) == 0x06054b50u) {
            const int commentLen = rd16(data, i + 20);
            if (i + 22 + commentLen <= data.size()) { eocd = i; break; }
        }
    }
    if (eocd < 0) { if (err) *err = QStringLiteral("未找到 ZIP 目录结尾"); return false; }
    const int count = rd16(data, eocd + 10);
    const quint32 cdSize = rd32(data, eocd + 12);
    const quint32 cdOffset = rd32(data, eocd + 16);
    if (count == 0xffff || cdSize == 0xffffffffu || cdOffset == 0xffffffffu) {
        if (err) *err = QStringLiteral("暂不支持 ZIP64 插件包");
        return false;
    }
    if (static_cast<quint64>(cdOffset) + cdSize > static_cast<quint64>(data.size())) {
        if (err) *err = QStringLiteral("ZIP 中央目录越界");
        return false;
    }
    // 条目数上限在解析前检查, 避免按 count 无条件建表
    if (count > MAX_ZIP_ENTRIES) { if (err) *err = QStringLiteral("ZIP 文件数过多"); return false; }
    entries->clear();
    entries->reserve(count);
    int pos = static_cast<int>(cdOffset);
    const int end = static_cast<int>(cdOffset + cdSize);
    for (int i = 0; i < count; ++i) {
        if (entries->size() >= MAX_ZIP_ENTRIES) { if (err) *err = QStringLiteral("ZIP 文件数过多"); return false; }
        if (pos + 46 > end || rd32(data, pos) != 0x02014b50u) {
            if (err) *err = QStringLiteral("ZIP 中央目录损坏");
            return false;
        }
        ZipEntry e;
        e.method = rd16(data, pos + 10);
        e.crc = rd32(data, pos + 16);
        e.compSize = rd32(data, pos + 20);
        e.uncompSize = rd32(data, pos + 24);
        const int nameLen = rd16(data, pos + 28);
        const int extraLen = rd16(data, pos + 30);
        const int commentLen = rd16(data, pos + 32);
        e.localOffset = rd32(data, pos + 42);
        // 中央目录条目必须完整落在中央目录范围内 (文件名 + extra + comment)
        if (pos + 46 + nameLen + extraLen + commentLen > end) {
            if (err) *err = QStringLiteral("ZIP 中央目录条目越界");
            return false;
        }
        e.rawName = data.mid(pos + 46, nameLen);
        e.name = QString::fromUtf8(e.rawName);
        entries->append(e);
        pos += 46 + nameLen + extraLen + commentLen;
    }
    return true;
}

bool extractZipData(const QByteArray& data, const QString& destDir, QString* err) {
    constexpr qint64 MAX_ZIP_BYTES = 128LL * 1024 * 1024;
    if (data.size() > MAX_ZIP_BYTES) {
        if (err) *err = QStringLiteral("ZIP 文件过大 (上限 128 MiB)");
        return false;
    }
    QVector<ZipEntry> entries;
    if (!parseZip(data, &entries, err)) return false;
    if (entries.size() > MAX_ZIP_ENTRIES) { if (err) *err = QStringLiteral("ZIP 文件数过多"); return false; }
    const quint64 MAX_TOTAL = 64ull * 1024ull * 1024ull;
    const quint64 MAX_ONE = 32ull * 1024ull * 1024ull;
    quint64 total = 0;
    for (const ZipEntry& e : entries) {
        if (e.uncompSize > MAX_ONE) { if (err) *err = QStringLiteral("ZIP 单文件过大"); return false; }
        total += e.uncompSize;
        if (total > MAX_TOTAL) { if (err) *err = QStringLiteral("ZIP 解压总大小过大"); return false; }
    }
    QDir().mkpath(destDir);
    for (const ZipEntry& e : entries) {
        QString raw = e.name;
        raw.replace("\\", "/");
        const bool isDir = raw.endsWith("/");
        if (raw.startsWith("/")) { if (err) *err = QStringLiteral("ZIP 包含绝对路径"); return false; }
        QStringList clean;
        for (const QString& part : raw.split("/", Qt::SkipEmptyParts)) {
            if (part == ".") continue;
            if (part == "..") { if (err) *err = QStringLiteral("ZIP 包含 .. 路径"); return false; }
            clean.append(part);
        }
        if (clean.isEmpty()) continue;
        const QString rel = clean.join("/");
        const QString target = destDir + "/" + rel;
        if (isDir) { QDir().mkpath(target); continue; }
        if (static_cast<quint64>(e.localOffset) + 30ull > static_cast<quint64>(data.size())
            || rd32(data, e.localOffset) != 0x04034b50u) {
            if (err) *err = QStringLiteral("ZIP 本地文件头损坏");
            return false;
        }
        const int lNameLen = rd16(data, e.localOffset + 26);
        const int lExtraLen = rd16(data, e.localOffset + 28);
        if (static_cast<quint64>(e.localOffset) + 30ull + lNameLen + lExtraLen > static_cast<quint64>(data.size())) {
            if (err) *err = QStringLiteral("ZIP 本地文件头越界");
            return false;
        }
        // 本地文件头文件名必须与中央目录完全一致, 防止 ZIP parser differential
        const QByteArray localName = data.mid(e.localOffset + 30, lNameLen);
        if (localName != e.rawName) {
            if (err) *err = QStringLiteral("ZIP 本地文件头文件名与中央目录不一致");
            return false;
        }
        const quint64 dOff = static_cast<quint64>(e.localOffset) + 30ull + lNameLen + lExtraLen;
        if (dOff + e.compSize > static_cast<quint64>(data.size())) {
            if (err) *err = QStringLiteral("ZIP 数据越界");
            return false;
        }
        QByteArray out;
        if (e.method == 0) {
            out = data.mid(static_cast<int>(dOff), static_cast<int>(e.compSize));
        } else if (e.method == 8) {
            z_stream zs{};
            if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) { if (err) *err = QStringLiteral("zlib 初始化失败"); return false; }
            zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.constData() + dOff));
            zs.avail_in = e.compSize;
            char buf[32768];
            int rc = Z_OK;
            while (rc == Z_OK) {
                zs.next_out = reinterpret_cast<Bytef*>(buf);
                zs.avail_out = sizeof(buf);
                rc = inflate(&zs, Z_NO_FLUSH);
                if (rc != Z_OK && rc != Z_STREAM_END) break;
                out.append(buf, static_cast<int>(sizeof(buf) - zs.avail_out));
                if (static_cast<quint64>(out.size()) > MAX_ONE) { rc = Z_DATA_ERROR; break; }
            }
            inflateEnd(&zs);
            if (rc != Z_STREAM_END) { if (err) *err = QStringLiteral("ZIP deflate 解压失败"); return false; }
        } else {
            if (err) *err = QStringLiteral("不支持的 ZIP 压缩方式 ") + QString::number(e.method);
            return false;
        }
        if (static_cast<quint32>(out.size()) != e.uncompSize) {
            if (err) *err = QStringLiteral("ZIP 解压大小不符");
            return false;
        }
        const quint32 actualCrc = crc32(0L, reinterpret_cast<const Bytef*>(out.constData()), static_cast<uInt>(out.size()));
        if (actualCrc != e.crc) { if (err) *err = QStringLiteral("ZIP CRC 校验失败"); return false; }
        const QString parent = QFileInfo(target).path();
        if (!parent.isEmpty() && parent != ".") QDir().mkpath(parent);
        if (QFileInfo(target).isSymLink()) { if (err) *err = QStringLiteral("ZIP 目标为符号链接"); return false; }
        QFile of(target);
        if (!of.open(QIODevice::WriteOnly | QIODevice::Truncate)) { if (err) *err = QStringLiteral("无法写入 ") + target; return false; }
        if (of.write(out) != out.size()) { if (err) *err = QStringLiteral("写入失败 ") + target; return false; }
        of.close();
    }
    return true;
}

bool extractZip(const QString& zipPath, const QString& destDir, QString* err) {
    constexpr qint64 MAX_ZIP_BYTES = 128LL * 1024 * 1024;
    QFile zf(zipPath);
    if (!zf.open(QIODevice::ReadOnly)) { if (err) *err = QStringLiteral("无法打开 ZIP"); return false; }
    if (zf.size() > MAX_ZIP_BYTES) {
        if (err) *err = QStringLiteral("ZIP 文件过大 (上限 128 MiB)");
        return false;
    }
    const QByteArray data = zf.readAll();
    if (data.size() > MAX_ZIP_BYTES) {
        if (err) *err = QStringLiteral("ZIP 文件过大 (上限 128 MiB)");
        return false;
    }
    return extractZipData(data, destDir, err);
}
// ---- 主题配色令牌 / 渐变 / 字体 ----

struct GradientGroup { const char* name; const char* from; const char* to; };
static const GradientGroup kGradientGroups[] = {
    { "window",      "windowFrom",      "windowTo" },
    { "panel",       "panelFrom",       "panelTo" },
    { "card",        "cardFrom",        "cardTo" },
    { "cardHover",   "cardHoverFrom",   "cardHoverTo" },
    { "button",      "buttonFrom",      "buttonTo" },
    { "buttonHover", "buttonHoverFrom", "buttonHoverTo" },
    { "primary",     "primaryFrom",     "primaryTo" },
    { "primaryHover","primaryHoverFrom","primaryHoverTo" },
    { "slider",      "sliderFrom",      "sliderTo" },
};

const QHash<QString, QString>& paletteDefaults() {
    static const QHash<QString, QString> d = {
        // 渐变起止色 (窗口 / 侧栏 / 卡片 / 按钮 / 主按钮 / 滑块)
        { QStringLiteral("windowFrom"), QStringLiteral("#0d1728") },
        { QStringLiteral("windowTo"), QStringLiteral("#070b13") },
        { QStringLiteral("panelFrom"), QStringLiteral("#0e182a") },
        { QStringLiteral("panelTo"), QStringLiteral("#090f1a") },
        { QStringLiteral("cardFrom"), QStringLiteral("#15243e") },
        { QStringLiteral("cardTo"), QStringLiteral("#0c1526") },
        { QStringLiteral("cardHoverFrom"), QStringLiteral("#1b2e4d") },
        { QStringLiteral("cardHoverTo"), QStringLiteral("#0f1b30") },
        { QStringLiteral("buttonFrom"), QStringLiteral("#1a2944") },
        { QStringLiteral("buttonTo"), QStringLiteral("#111c30") },
        { QStringLiteral("buttonHoverFrom"), QStringLiteral("#233a58") },
        { QStringLiteral("buttonHoverTo"), QStringLiteral("#172742") },
        { QStringLiteral("primaryFrom"), QStringLiteral("#3e80e6") },
        { QStringLiteral("primaryTo"), QStringLiteral("#2b5ab8") },
        { QStringLiteral("primaryHoverFrom"), QStringLiteral("#5b9cf5") },
        { QStringLiteral("primaryHoverTo"), QStringLiteral("#3671d4") },
        { QStringLiteral("sliderFrom"), QStringLiteral("#3f7fe0") },
        { QStringLiteral("sliderTo"), QStringLiteral("#6cc6ff") },
        // 纯色
        { QStringLiteral("bg"), QStringLiteral("#0a1019") },
        { QStringLiteral("input"), QStringLiteral("#0b1422") },
        { QStringLiteral("border"), QStringLiteral("#1b2a44") },
        { QStringLiteral("borderStrong"), QStringLiteral("#2f4a76") },
        { QStringLiteral("borderHover"), QStringLiteral("#4f7cc4") },
        { QStringLiteral("text"), QStringLiteral("#cfd8ea") },
        { QStringLiteral("textBright"), QStringLiteral("#eef4ff") },
        { QStringLiteral("textDim"), QStringLiteral("#8ea3c4") },
        { QStringLiteral("textMuted"), QStringLiteral("#62769a") },
        { QStringLiteral("accent"), QStringLiteral("#4d8dff") },
        { QStringLiteral("accentHover"), QStringLiteral("#74abff") },
        { QStringLiteral("accentPressed"), QStringLiteral("#3a73dd") },
        { QStringLiteral("accentText"), QStringLiteral("#ffffff") },
        { QStringLiteral("selection"), QStringLiteral("#1e3b68") },
        { QStringLiteral("selectionText"), QStringLiteral("#eaf2ff") },
        { QStringLiteral("tooltip"), QStringLiteral("#101b2e") },
        { QStringLiteral("menu"), QStringLiteral("#101b2e") },
        { QStringLiteral("danger"), QStringLiteral("#ff8585") },
        { QStringLiteral("success"), QStringLiteral("#6fdc9a") },
        { QStringLiteral("warning"), QStringLiteral("#ffcf6e") },
        { QStringLiteral("scrollHandle"), QStringLiteral("#2a4267") },
        { QStringLiteral("scrollHandleHover"), QStringLiteral("#3d6298") },
        { QStringLiteral("sliderGroove"), QStringLiteral("#22314d") },
        { QStringLiteral("sliderHandle"), QStringLiteral("#7ab6ff") },
        { QStringLiteral("sliderHandleHover"), QStringLiteral("#a5cdff") },
        { QStringLiteral("handle"), QStringLiteral("#243a5e") },
        { QStringLiteral("handleHover"), QStringLiteral("#3a5c92") },
    };
    return d;
}

bool isValidCssColor(const QString& v) {
    if (v.isEmpty() || v.size() > 64) return false;
    if (v.contains(';') || v.contains('{') || v.contains('}') || v.contains('\n')) return false;
    if (QColor(v).isValid()) return true;
    static const QRegularExpression fn(QStringLiteral("^(rgba?|hsla?)\\([^()]*\\)$"), QRegularExpression::CaseInsensitiveOption);
    return fn.match(v).hasMatch();
}

QString themeAssetDir() {
    QString cache = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    if (cache.isEmpty()) cache = QDir::homePath() + QStringLiteral("/.cache");
    return cache + QStringLiteral("/physics-simulator/theme");
}

QString qssPathValue(const QString& path) {
    QString p = path;
    p.replace('\\', QStringLiteral("\\\\"));
    p.replace('"', QStringLiteral("\\\""));
    return p;
}

void ensureThemeAssets(const QHash<QString, QString>& pal, QHash<QString, QString>* tokens) {
    const QColor stroke(pal.value(QStringLiteral("textDim"), QStringLiteral("#8ea3c4")));
    const QColor check(pal.value(QStringLiteral("accentText"), QStringLiteral("#ffffff")));
    const QString hash = QCryptographicHash::hash((stroke.name() + check.name()).toUtf8(),
        QCryptographicHash::Sha1).toHex().left(10);
    const QString dir = themeAssetDir();
    QDir().mkpath(dir);
    const QString downPath = dir + QStringLiteral("/chevron-down-") + hash + QStringLiteral(".png");
    const QString upPath = dir + QStringLiteral("/chevron-up-") + hash + QStringLiteral(".png");
    const QString checkPath = dir + QStringLiteral("/check-") + hash + QStringLiteral(".png");
    auto paintChevron = [&](const QString& path, bool up) {
        if (QFileInfo::exists(path)) return;
        QImage img(12, 12, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPen pen(stroke);
        pen.setWidthF(1.8);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        p.setPen(pen);
        if (up) {
            p.drawLine(QPointF(2.5, 7.5), QPointF(6.0, 4.0));
            p.drawLine(QPointF(6.0, 4.0), QPointF(9.5, 7.5));
        } else {
            p.drawLine(QPointF(2.5, 4.5), QPointF(6.0, 8.0));
            p.drawLine(QPointF(6.0, 8.0), QPointF(9.5, 4.5));
        }
        p.end();
        img.save(path);
    };
    paintChevron(downPath, false);
    paintChevron(upPath, true);
    if (!QFileInfo::exists(checkPath)) {
        QImage img(14, 14, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        QPen pen(check);
        pen.setWidthF(2.0);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        p.setPen(pen);
        p.drawLine(QPointF(2.8, 7.2), QPointF(5.8, 10.2));
        p.drawLine(QPointF(5.8, 10.2), QPointF(11.4, 3.8));
        p.end();
        img.save(checkPath);
    }
    if (tokens) {
        tokens->insert(QStringLiteral("assetChevronDown"), qssPathValue(downPath));
        tokens->insert(QStringLiteral("assetChevronUp"), qssPathValue(upPath));
        tokens->insert(QStringLiteral("assetCheck"), qssPathValue(checkPath));
        tokens->insert(QStringLiteral("assetDir"), qssPathValue(dir));
    }
}

// 把 @token@ 替换为配色值 / 资源路径; 未知令牌保持原样。
QString substituteThemeTokens(const QString& css, const QHash<QString, QString>& palette, const QString& fontRule) {
    QHash<QString, QString> tokens = palette;
    ensureThemeAssets(palette, &tokens);
    tokens.insert(QStringLiteral("fontRule"), fontRule);
    static const QRegularExpression re(QStringLiteral("@([A-Za-z][A-Za-z0-9_]*)@"));
    QString out;
    out.reserve(css.size() + 128);
    int last = 0;
    auto it = re.globalMatch(css);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += css.mid(last, m.capturedStart() - last);
        const auto found = tokens.constFind(m.captured(1));
        out += found != tokens.constEnd() ? found.value() : m.captured(0);
        last = m.capturedEnd();
    }
    out += css.mid(last);
    return out;
}

QString qssFontFamilyRule() {
    const QString fam = ps::effectiveFontFamily();
    if (fam.isEmpty() || fam == ps::systemFontFamily()) return QString();
    QString f = fam;
    f.replace('\\', QStringLiteral("\\\\"));
    f.replace('"', QStringLiteral("\\\""));
    return QStringLiteral("font-family: \"%1\";").arg(f);
}

// 错误信息脱敏: 把用户主目录替换为 ~, 避免界面/日志暴露本机用户名与绝对路径
QString redactHome(QString s) {
    const QString home = QDir::homePath();
    if (!home.isEmpty() && home != QLatin1String("/")) {
        s.replace(home, QStringLiteral("~"));
#ifdef _WIN32
        // Windows 下错误信息里可能是反斜杠路径, 一并脱敏
        QString homeBs = home;
        homeBs.replace(QLatin1Char('/'), QLatin1Char('\\'));
        if (homeBs != home) s.replace(homeBs, QStringLiteral("~"));
#endif
    }
    return s;
}

// ---- meta.json 解析与校验 ----

// 图片解码前置校验: 只读头部尺寸, 不解码像素; 限制单边 4096、总像素 <= 16M、文件 <= 32 MiB
constexpr int MAX_IMAGE_DIM = 4096;
constexpr qint64 MAX_IMAGE_PIXELS = 16LL * 1024 * 1024;
constexpr qint64 MAX_IMAGE_FILE_BYTES = 32LL * 1024 * 1024;
bool imageWithinLimits(const QString& path) {
    const QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile()) return false;
    if (fi.size() <= 0 || fi.size() > MAX_IMAGE_FILE_BYTES) return false;
    QImageReader reader(path);
    if (!reader.canRead()) return false;
    const QSize sz = reader.size();
    if (!sz.isValid() || sz.width() <= 0 || sz.height() <= 0) return false;
    if (sz.width() > MAX_IMAGE_DIM || sz.height() > MAX_IMAGE_DIM) return false;
    if (static_cast<qint64>(sz.width()) * static_cast<qint64>(sz.height()) > MAX_IMAGE_PIXELS) return false;
    return true;
}

QString resolveQssUrls(QString css, const QString& rootDir);

// 校验 QSS 中引用的本地图片 (先经 resolveQssUrls 归一化到插件根目录内, 外部/越界引用会被清空)
bool validateQssImages(const QString& css, const QString& rootDir, QString* err) {
    const QString resolved = resolveQssUrls(css, rootDir);
    int pos = 0;
    while (true) {
        const int startUrl = resolved.indexOf(QStringLiteral("url("), pos);
        if (startUrl < 0) break;
        const int start = startUrl + 4;
        const int end = resolved.indexOf(QStringLiteral(")"), start);
        if (end < 0) break;
        QString raw = resolved.mid(start, end - start).trimmed();
        pos = end + 1;
        if (raw.size() >= 2 && ((raw.startsWith(QLatin1Char('"')) && raw.endsWith(QLatin1Char('"')))
                             || (raw.startsWith(QLatin1Char('\'')) && raw.endsWith(QLatin1Char('\''))))) {
            raw = raw.mid(1, raw.size() - 2).trimmed();
        }
        if (raw.isEmpty()) continue;
        const QFileInfo fi(raw);
        if (!fi.isAbsolute()) continue;   // 已被清空或非本地资源
        if (!fi.exists()) continue;       // 缺失图片不阻断加载
        if (!fi.isFile() || !imageWithinLimits(raw)) {
            if (err) *err = QStringLiteral("图片尺寸过大或无法解码: ") + fi.fileName();
            return false;
        }
    }
    return true;
}

bool parsePluginDir(const QString& rootDir, const QString& sourcePath, ps::PluginInfo* out, QString* err) {
    *out = ps::PluginInfo();
    out->rootDir = rootDir;
    out->sourcePath = sourcePath;
    const QString metaPath = rootDir + "/meta.json";
    if (!QFileInfo::exists(metaPath)) { if (err) *err = QStringLiteral("缺少顶层 meta.json"); return false; }
    QJsonObject meta;
    if (!readJsonObject(metaPath, &meta, err)) return false;
    out->id = jsonString(meta, "id").trimmed();
    const QString schema = jsonString(meta, "schema").trimmed();
    if (schema != lc(ps::kPluginSchema)) {
        if (err) *err = QStringLiteral("schema 必须为 ") + lc(ps::kPluginSchema);
        return false;
    }
    static const QRegularExpression idRe(QStringLiteral("^[a-z0-9][a-z0-9._-]{0,63}$"));
    if (!idRe.match(out->id).hasMatch()) {
        if (err) *err = QStringLiteral("id 必须为小写字母/数字开头, 仅含 a-z 0-9 . _ -, 长度 1~64");
        return false;
    }
    out->name = jsonString(meta, "name").trimmed();
    if (out->name.isEmpty()) { if (err) *err = QStringLiteral("缺少 name"); return false; }
    out->version = jsonString(meta, "version").trimmed();
    if (out->version.isEmpty()) { if (err) *err = QStringLiteral("缺少 version"); return false; }
    out->type = jsonString(meta, "type").trimmed();
    if (out->type != "language" && out->type != "ui") {
        if (err) *err = QStringLiteral("type 必须为 language 或 ui");
        return false;
    }
    out->description = jsonString(meta, "description");
    out->author = jsonString(meta, "author");
    out->license = jsonString(meta, "license");
    out->homepage = jsonString(meta, "homepage");

    if (out->type == "language") {
        if (!meta.value("language").isObject()) { if (err) *err = QStringLiteral("language 插件缺少 language 对象"); return false; }
        const QJsonObject lang = meta.value("language").toObject();
        out->locale = jsonString(lang, "locale").trimmed();
        static const QRegularExpression localeRe(QStringLiteral("^[A-Za-z0-9_-]+$"));
        if (!localeRe.match(out->locale).hasMatch()) { if (err) *err = QStringLiteral("language.locale 非法"); return false; }
        out->languageName = jsonString(lang, "name").trimmed();
        if (out->languageName.isEmpty()) out->languageName = out->name;
        const QJsonArray files = lang.value("files").toArray();
        if (files.isEmpty()) { if (err) *err = QStringLiteral("language.files 至少需要一个文件"); return false; }
        QSet<QString> uniq;
        for (const QJsonValue& fv : files) {
            if (!fv.isString()) { if (err) *err = QStringLiteral("language.files 只能包含路径字符串"); return false; }
            const QString rel = fv.toString();
            if (!isSafeRelativePath(rel) || !rel.startsWith("lang/")) {
                if (err) *err = QStringLiteral("语言文件必须位于 lang/ 目录: ") + rel;
                return false;
            }
            if (uniq.contains(rel)) continue;
            uniq.insert(rel);
            const QString abs = rootDir + "/" + rel;
            if (!QFileInfo(abs).isFile()) { if (err) *err = QStringLiteral("语言文件不存在: ") + rel; return false; }
            QJsonObject strings;
            if (!readJsonObject(abs, &strings, err)) return false;
            out->languageFiles.append(rel);
        }
    } else {
        if (!meta.value("ui").isObject()) { if (err) *err = QStringLiteral("ui 插件缺少 ui 对象"); return false; }
        const QJsonObject ui = meta.value("ui").toObject();
        out->imagesDir = jsonString(ui, "images_dir").trimmed();
        if (out->imagesDir.isEmpty()) out->imagesDir = QStringLiteral("images");
        if (!isSafeRelativePath(out->imagesDir) || out->imagesDir.contains("/")) {
            if (err) *err = QStringLiteral("ui.images_dir 必须是插件根目录下的单独目录名");
            return false;
        }
        out->stylesheet = jsonString(ui, "stylesheet").trimmed();
        out->logo = jsonString(ui, "logo").trimmed();
        if (!out->stylesheet.isEmpty()) {
            if (!isSafeRelativePath(out->stylesheet) || !out->stylesheet.startsWith("ui/")) {
                if (err) *err = QStringLiteral("ui.stylesheet 必须位于 ui/ 目录") + QStringLiteral(": ") + out->stylesheet;
                return false;
            }
            const QString cssPath = rootDir + "/" + out->stylesheet;
            if (!QFileInfo(cssPath).isFile()) {
                if (err) *err = QStringLiteral("ui.stylesheet 文件不存在: ") + out->stylesheet;
                return false;
            }
            QFile cssFile(cssPath);
            if (!cssFile.open(QIODevice::ReadOnly)) {
                if (err) *err = QStringLiteral("ui.stylesheet 无法读取: ") + out->stylesheet;
                return false;
            }
            if (!validateQssImages(QString::fromUtf8(cssFile.readAll()), rootDir, err)) return false;
        }
        if (!out->logo.isEmpty()) {
            if (!isSafeRelativePath(out->logo) || !out->logo.startsWith(out->imagesDir + "/")) {
                if (err) *err = QStringLiteral("ui.logo 必须位于 ") + out->imagesDir + QStringLiteral("/ 目录: ") + out->logo;
                return false;
            }
            const QString logoPath = rootDir + "/" + out->logo;
            if (!QFileInfo(logoPath).isFile()) {
                if (err) *err = QStringLiteral("ui.logo 文件不存在: ") + out->logo;
                return false;
            }
            if (!imageWithinLimits(logoPath)) {
                if (err) *err = QStringLiteral("ui.logo 尺寸过大或无法解码: ") + out->logo;
                return false;
            }
        }
        // 配色覆盖: ui.colors 按令牌名覆盖基础主题; ui.gradients 按渐变组名覆盖起止色。
        const QJsonObject colors = ui.value("colors").toObject();
        for (auto it = colors.constBegin(); it != colors.constEnd(); ++it) {
            if (!it.value().isString()) continue;
            const QString key = it.key().trimmed();
            const QString value = it.value().toString().trimmed();
            if (!paletteDefaults().contains(key) || !isValidCssColor(value)) continue;
            out->colors.insert(key, value);
        }
        const QJsonObject gradients = ui.value("gradients").toObject();
        for (const GradientGroup& gg : kGradientGroups) {
            const QJsonValue gv = gradients.value(QString::fromLatin1(gg.name));
            if (!gv.isObject()) continue;
            const QJsonObject go = gv.toObject();
            const QString from = jsonString(go, "from").trimmed();
            const QString to = jsonString(go, "to").trimmed();
            if (isValidCssColor(from)) out->colors.insert(QString::fromLatin1(gg.from), from);
            if (isValidCssColor(to)) out->colors.insert(QString::fromLatin1(gg.to), to);
        }
        // 字体: ui.font (字符串或 {family}) 为默认字体; ui.fonts 为字体选择器推荐列表。
        const QJsonValue fontVal = ui.value("font");
        if (fontVal.isString()) out->fontFamily = fontVal.toString().trimmed();
        else if (fontVal.isObject()) out->fontFamily = jsonString(fontVal.toObject(), "family").trimmed();
        for (const QJsonValue& fv : ui.value("fonts").toArray()) {
            if (!fv.isString()) continue;
            const QString fam = fv.toString().trimmed();
            if (!fam.isEmpty() && !out->fonts.contains(fam)) out->fonts.append(fam);
        }
        if (!out->fontFamily.isEmpty() && !out->fonts.contains(out->fontFamily)) out->fonts.prepend(out->fontFamily);
        if (out->stylesheet.isEmpty() && out->logo.isEmpty() && out->colors.isEmpty() && out->fontFamily.isEmpty()) {
            if (err) *err = QStringLiteral("ui 插件至少需要 stylesheet、logo、colors、gradients 或 font 之一");
            return false;
        }
    }
    out->valid = true;
    return true;
}

// ---- 语言翻译 ----

void loadTranslationsLocked() {
    g.translations.clear();
    const ps::PluginInfo* p = findPlugin(g.activeLanguage, "language");
    if (!p) return;
    for (const QString& rel : p->languageFiles) {
        QJsonObject obj;
        if (!readJsonObject(p->rootDir + "/" + rel, &obj, nullptr)) continue;
        const QJsonValue stringsVal = obj.value("strings");
        if (stringsVal.isObject()) obj = stringsVal.toObject();
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
            if (it.value().isString()) g.translations.insert(it.key(), it.value().toString());
        }
    }
}

// ---- 样式: 相对 URL 解析 (支持 url(images/x.png) 与 $PLUGIN_DIR 占位符) ----

QString resolveQssUrls(QString css, const QString& rootDir) {
    const QString rootAbs = QDir::cleanPath(QDir(rootDir).absolutePath());
    int pos = 0;
    while (true) {
        const int startUrl = css.indexOf(QStringLiteral("url("), pos);
        if (startUrl < 0) break;
        const int start = startUrl + 4;
        const int end = css.indexOf(QStringLiteral(")"), start);
        if (end < 0) break;
        QString path = css.mid(start, end - start).trimmed();
        if (path.size() >= 2 && ((path.startsWith(QLatin1Char('"')) && path.endsWith(QLatin1Char('"')))
                              || (path.startsWith(QLatin1Char('\'')) && path.endsWith(QLatin1Char('\''))))) {
            path = path.mid(1, path.size() - 2).trimmed();
        }
        bool reject = path.isEmpty() || path.contains(QLatin1Char('\\')) || path.contains(QLatin1Char(':'))
            || path.startsWith(QStringLiteral("//"));
        if (!reject) {
            if (path.startsWith(QStringLiteral("${PLUGIN_DIR}"))) path = path.mid(13);
            else if (path.startsWith(QStringLiteral("$PLUGIN_DIR"))) path = path.mid(11);
            else if (path.startsWith(QLatin1Char('/'))) reject = true;
            while (path.startsWith(QLatin1Char('/'))) path.remove(0, 1);
            if (path.isEmpty() || path.contains(QStringLiteral(".."))
                || path.contains(QStringLiteral("%2e"), Qt::CaseInsensitive)) reject = true;
        }
        QString abs;
        if (!reject) {
            abs = QDir::cleanPath(rootAbs + QLatin1Char('/') + path);
            if (abs == rootAbs || !abs.startsWith(rootAbs + QLatin1Char('/'))) reject = true;
        }
        if (!reject) {
            css.replace(start, end - start, QStringLiteral("\"") + abs + QStringLiteral("\""));
            pos = start + abs.size() + 2;
        } else {
            // 越界或外部资源 (file:/http:/data:/绝对路径/..) 一律清空, 不允许样式表加载插件根目录之外的内容
            css.replace(startUrl, end + 1 - startUrl, QStringLiteral("url(\"\")"));
            pos = startUrl + 7;
        }
    }
    return css;
}

} // namespace

// ======================================================================
// 公共 API
// ======================================================================

QString ps::appVersion() { return QStringLiteral("1.0.0"); }

QString ps::configFilePath() {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/physics-simulator");
    QDir().mkpath(dir);
    return dir + QStringLiteral("/config.ini");
}

QString ps::pluginUserDir() {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/physics-simulator/plugins");
    return dir;
}

QString ps::pluginCacheDir() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QStringLiteral("/physics-simulator/plugins");
}

QStringList ps::pluginSearchDirs() {
    QStringList out;
    QSet<QString> seen;
    auto add = [&](const QString& path) {
        if (path.isEmpty()) return;
        QFileInfo fi(path);
        if (!fi.exists() || !fi.isDir()) return;
        const QString canon = fi.canonicalFilePath();
        if (canon.isEmpty() || seen.contains(canon)) return;
        seen.insert(canon);
        out.append(canon);
    };
    const QString env = qEnvironmentVariable("PHYSICS_SIM_PLUGIN_DIR");
    if (!env.isEmpty()) {
        for (const QString& d : env.split(QDir::listSeparator(), Qt::SkipEmptyParts)) add(d);
    }
    add(pluginUserDir());
    // 只信任程序自身所在目录及其上级 (安装/仓库布局); 不搜索当前工作目录, 与插件文档一致
    QStringList bases;
    bases.append(QCoreApplication::applicationDirPath());
    for (const QString& base : bases) {
        QDir d(base);
        for (int up = 0; up < 7; ++up) {
            const QString a = d.absolutePath();
            add(a + QStringLiteral("/plugins/dist"));
            add(a + QStringLiteral("/plugins"));
            if (!d.cdUp()) break;
        }
    }
    return out;
}

void ps::initialize(QApplication* app) {
    Q_UNUSED(app);
    QCoreApplication::setOrganizationName(QStringLiteral("physics-simulator"));
    QCoreApplication::setOrganizationDomain(QStringLiteral("physics-simulator.local"));
    QCoreApplication::setApplicationName(QStringLiteral("physics-simulator"));
    QCoreApplication::setApplicationVersion(appVersion());
    QSettings st(configFilePath(), QSettings::IniFormat);
    g.languageSetting = st.value(QStringLiteral("plugins/language"), QStringLiteral("auto")).toString();
    if (g.languageSetting.isEmpty()) g.languageSetting = QStringLiteral("auto");
    g.activeUi = st.value(QStringLiteral("plugins/ui")).toString();
    g.fontSetting = st.value(QStringLiteral("plugins/font"), QStringLiteral("auto")).toString().trimmed();
    if (g.fontSetting.isEmpty()) g.fontSetting = QStringLiteral("auto");
    g.systemFontFamily = QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
    refreshPlugins();
}

QHash<QString, QString> ps::defaultPalette() {
    return paletteDefaults();
}

QHash<QString, QString> ps::activePalette() {
    QHash<QString, QString> palette = paletteDefaults();
    if (const ps::PluginInfo* p = findPlugin(g.activeUi, QStringLiteral("ui"))) {
        for (auto it = p->colors.constBegin(); it != p->colors.constEnd(); ++it) palette.insert(it.key(), it.value());
    }
    return palette;
}

QString ps::paletteValue(const QString& key) {
    return activePalette().value(key);
}

QString ps::themed(const QString& css) {
    return substituteThemeTokens(css, activePalette(), QString());
}

QString ps::fontSelection() {
    return g.fontSetting.isEmpty() ? QStringLiteral("auto") : g.fontSetting;
}

bool ps::setFontSelection(const QString& selection) {
    const QString sel = selection.trimmed().isEmpty() ? QStringLiteral("auto") : selection.trimmed();
    g.fontSetting = sel;
    QSettings st(configFilePath(), QSettings::IniFormat);
    st.setValue(QStringLiteral("plugins/font"), sel);
    return true;
}

QString ps::systemFontFamily() {
    if (g.systemFontFamily.isEmpty())
        g.systemFontFamily = QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
    return g.systemFontFamily;
}

QString ps::effectiveFontFamily() {
    const QString sel = fontSelection();
    if (sel == QStringLiteral("system")) return systemFontFamily();
    if (sel != QStringLiteral("auto")) {
        // 用户显式选择的字体未安装时回退默认界面字体
        return fontFamilyInstalled(sel) ? sel : defaultUiFontFamily();
    }
    if (const ps::PluginInfo* p = findPlugin(g.activeUi, QStringLiteral("ui"))) {
        // 主题指定的字体未安装时 (例如 Windows 上没有 Noto Sans CJK SC) 回退默认界面字体
        if (!p->fontFamily.isEmpty() && fontFamilyInstalled(p->fontFamily)) return p->fontFamily;
    }
    return defaultUiFontFamily();
}

QStringList ps::themeFonts() {
    QStringList out;
    if (const ps::PluginInfo* p = findPlugin(g.activeUi, QStringLiteral("ui"))) {
        out = p->fonts;
        if (!p->fontFamily.isEmpty() && !out.contains(p->fontFamily)) out.prepend(p->fontFamily);
    }
    return out;
}

QStringList ps::selectableFontFamilies() {
    static QStringList families;
    if (families.isEmpty()) {
        QFontDatabase db;
        const QStringList all = db.families();
        for (const QString& fam : all) {
            if (fam.startsWith('@')) continue;
            const QList<QFontDatabase::WritingSystem> ws = db.writingSystems(fam);
            if (ws.contains(QFontDatabase::Latin) || ws.contains(QFontDatabase::SimplifiedChinese)
                || ws.contains(QFontDatabase::TraditionalChinese)) {
                families.append(fam);
            }
        }
    }
    return families;
}

QString ps::baseStyleSheet() {
    const QString templ = QStringLiteral(R"QSS(
/* ===== physics-simulator 统一基础主题 (可被 UI 插件覆盖) ===== */
QWidget {
    background-color: @bg@;
    color: @text@;
    font-size: 12px;
    @fontRule@
}
QWidget#launcherRoot, QWidget#programWindow, QDialog#pluginDialog {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 @windowFrom@, stop:1 @windowTo@);
}
QDialog { background-color: @bg@; }
QWidget#sidePanel {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 @panelFrom@, stop:1 @panelTo@);
}
QScrollArea { background: transparent; border: none; }
QScrollArea#sideScroll, QScrollArea#sideScroll > QWidget { background: transparent; border: none; }
QScrollArea#sideScroll > QWidget > QWidget { background: transparent; }
QLabel { background: transparent; }
QToolTip { background-color: @tooltip@; color: @text@; border: 1px solid @borderStrong@; border-radius: 6px; padding: 5px 8px; }

/* ---- 按钮 ---- */
QPushButton {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 @buttonFrom@, stop:1 @buttonTo@);
    border: 1px solid @border@;
    border-radius: 8px;
    padding: 6px 12px;
    color: @text@;
    min-height: 18px;
}
QPushButton:hover {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 @buttonHoverFrom@, stop:1 @buttonHoverTo@);
    border-color: @borderHover@;
}
QPushButton:pressed { background: @buttonTo@; border-color: @accent@; }
QPushButton:focus { border-color: @accent@; }
QPushButton:disabled { color: @textMuted@; background: @buttonTo@; border-color: @border@; }
QPushButton:checked { background: @selection@; border-color: @accent@; color: @textBright@; }
QPushButton#launchButton, QPushButton#primaryButton {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 @primaryFrom@, stop:1 @primaryTo@);
    border-color: @accent@;
    color: @accentText@;
    font-weight: 600;
    padding: 8px 20px;
}
QPushButton#launchButton:hover, QPushButton#primaryButton:hover {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 @primaryHoverFrom@, stop:1 @primaryHoverTo@);
    border-color: @accentHover@;
}
QPushButton#launchButton:pressed, QPushButton#primaryButton:pressed { background: @accentPressed@; }
QPushButton#chipButton {
    background: @input@;
    border: 1px solid @border@;
    border-radius: 13px;
    padding: 5px 12px;
    color: @textDim@;
    font-size: 11px;
}
QPushButton#chipButton:hover { border-color: @borderHover@; color: @textBright@; background: @buttonTo@; }
QPushButton#chipButton:pressed { background: @selection@; border-color: @accent@; }
QPushButton#switchButton {
    background: @input@;
    border: 1px solid @borderStrong@;
    color: @accentHover@;
    font-weight: 600;
}
QPushButton#switchButton:hover { background: @selection@; border-color: @accent@; color: @textBright@; }

/* ---- 主入口 ---- */
QFrame#programCard {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:1, stop:0 @cardFrom@, stop:1 @cardTo@);
    border: 1px solid @border@;
    border-radius: 14px;
}
QLabel#launcherTitle { color: @textBright@; font-size: 26px; font-weight: 700; }
QLabel#launcherSubtitle { color: @textMuted@; font-size: 12px; }
QLabel#launcherSection { color: @textDim@; font-size: 11px; font-weight: 600; padding-top: 4px; }
QLabel#programTitle { color: @textBright@; font-size: 15px; font-weight: 600; }
QLabel#programSubtitle { color: @textMuted@; font-size: 11px; }
QLabel#cardEyebrow { color: @accentHover@; font-size: 10px; font-weight: 600; }
QLabel#programDesc { color: @textDim@; font-size: 12px; }
QLabel#programStatus { color: @textMuted@; font-size: 11px; }
QLabel#programStatus[built="true"] { color: @success@; }
QLabel#programStatus[built="false"] { color: @warning@; }
QLabel#tagChip {
    background: @input@;
    color: @textMuted@;
    border: 1px solid @border@;
    border-radius: 9px;
    padding: 2px 8px;
    font-size: 10px;
}
QLabel#footerInfo { color: @textMuted@; font-size: 11px; border-top: 1px solid @border@; padding-top: 10px; }

/* ---- 子程序侧栏 ---- */
QLabel#panelTitle { color: @textBright@; font-size: 16px; font-weight: 700; border-left: 3px solid @accent@; padding-left: 9px; }
QLabel#sectionTitle { color: @textDim@; font-size: 11px; font-weight: 600; border-top: 1px solid @border@; padding-top: 9px; }
QLabel#valueLabel { color: @textDim@; font-size: 11px; }
QLabel#hintLabel { color: @textMuted@; font-size: 11px; }
QLabel#statsLabel { color: @textDim@; font-size: 11px; border-top: 1px solid @border@; padding-top: 8px; }
QLabel#legendLabel { color: @textDim@; font-size: 11px; border-top: 1px solid @border@; padding-top: 8px; }
QLabel#fieldStrong { color: @textBright@; font-weight: 600; }

/* ---- 插件管理 ---- */
QLabel#dialogTitle { color: @textBright@; font-size: 20px; font-weight: 700; }
QLabel#dialogSectionTitle { color: @textBright@; font-size: 13px; font-weight: 600; border-left: 3px solid @accent@; padding-left: 8px; }
QLabel#dialogHint { color: @textMuted@; font-size: 11px; }
QLabel#pluginErrors { color: @danger@; font-size: 11px; }

/* ---- 输入控件 ---- */
QLineEdit {
    background-color: @input@;
    color: @text@;
    border: 1px solid @border@;
    border-radius: 7px;
    padding: 5px 9px;
    selection-background-color: @selection@;
    selection-color: @selectionText@;
}
QComboBox, QSpinBox, QDoubleSpinBox {
    background-color: @input@;
    color: @text@;
    border: 1px solid @border@;
    border-radius: 7px;
    padding: 5px 9px;
    padding-right: 26px;
    min-height: 18px;
}
QLineEdit:hover, QComboBox:hover, QSpinBox:hover, QDoubleSpinBox:hover { border-color: @borderHover@; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus { border-color: @accent@; }
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled { color: @textMuted@; background-color: @buttonTo@; }
QComboBox::drop-down { subcontrol-origin: padding; subcontrol-position: center right; width: 24px; border: none; }
QComboBox::down-arrow { image: url("@assetChevronDown@"); width: 12px; height: 12px; }
QComboBox QAbstractItemView {
    background-color: @menu@;
    color: @text@;
    border: 1px solid @borderStrong@;
    border-radius: 8px;
    padding: 5px;
    selection-background-color: @selection@;
    selection-color: @selectionText@;
    outline: 0;
}
QSpinBox::up-button, QDoubleSpinBox::up-button {
    subcontrol-origin: border;
    subcontrol-position: top right;
    width: 20px;
    border: none;
    border-left: 1px solid @border@;
    border-top-right-radius: 7px;
    background: transparent;
}
QSpinBox::down-button, QDoubleSpinBox::down-button {
    subcontrol-origin: border;
    subcontrol-position: bottom right;
    width: 20px;
    border: none;
    border-left: 1px solid @border@;
    border-bottom-right-radius: 7px;
    background: transparent;
}
QSpinBox::up-button:hover, QDoubleSpinBox::up-button:hover,
QSpinBox::down-button:hover, QDoubleSpinBox::down-button:hover { background: @buttonFrom@; }
QSpinBox::up-arrow, QDoubleSpinBox::up-arrow { image: url("@assetChevronUp@"); width: 12px; height: 12px; }
QSpinBox::down-arrow, QDoubleSpinBox::down-arrow { image: url("@assetChevronDown@"); width: 12px; height: 12px; }

/* ---- 复选框 ---- */
QCheckBox { background: transparent; spacing: 8px; color: @text@; }
QCheckBox::indicator {
    width: 18px;
    height: 18px;
    border: 1px solid @borderStrong@;
    border-radius: 5px;
    background-color: @input@;
}
QCheckBox::indicator:hover { border-color: @accent@; }
QCheckBox::indicator:checked { background-color: @accent@; border-color: @accent@; image: url("@assetCheck@"); }
QCheckBox::indicator:checked:hover { background-color: @accentHover@; border-color: @accentHover@; }
QCheckBox::indicator:disabled { background-color: @buttonTo@; border-color: @border@; }

/* ---- 滑块 ---- */
QSlider { background: transparent; }
QSlider::groove:horizontal { height: 4px; background: @sliderGroove@; border-radius: 2px; }
QSlider::sub-page:horizontal {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 @sliderFrom@, stop:1 @sliderTo@);
    border-radius: 2px;
}
QSlider::handle:horizontal { width: 14px; height: 14px; margin: -6px 0; border-radius: 8px; background: @sliderHandle@; border: 1px solid @bg@; }
QSlider::handle:horizontal:hover { background: @sliderHandleHover@; }
QSlider::handle:horizontal:pressed { background: @textBright@; }
QSlider::groove:vertical { width: 4px; background: @sliderGroove@; border-radius: 2px; }
QSlider::sub-page:vertical { background: @sliderFrom@; border-radius: 2px; }
QSlider::handle:vertical { width: 14px; height: 14px; margin: 0 -6px; border-radius: 8px; background: @sliderHandle@; border: 1px solid @bg@; }
QSlider::handle:vertical:hover { background: @sliderHandleHover@; }

/* ---- 列表 / 视图 ---- */
QListWidget {
    background-color: @input@;
    color: @text@;
    border: 1px solid @border@;
    border-radius: 10px;
    padding: 5px;
    outline: 0;
}
QListWidget::item { padding: 7px 9px; border-radius: 6px; margin: 1px 0; }
QListWidget::item:hover { background-color: @buttonTo@; }
QListWidget::item:selected { background-color: @selection@; color: @selectionText@; }
QListWidget#historyList { font-size: 11px; }
QListWidget#historyList::item { padding: 4px 6px; }
QListView, QTreeView, QTableView {
    background-color: @input@;
    color: @text@;
    border: 1px solid @border@;
    border-radius: 8px;
    selection-background-color: @selection@;
    selection-color: @selectionText@;
    alternate-background-color: @buttonTo@;
}
QHeaderView::section { background-color: @buttonTo@; color: @textDim@; border: 0; border-bottom: 1px solid @border@; padding: 5px 8px; }

/* ---- 菜单 ---- */
QMenu { background-color: @menu@; color: @text@; border: 1px solid @borderStrong@; border-radius: 8px; padding: 5px; }
QMenu::item { padding: 6px 22px 6px 14px; border-radius: 5px; }
QMenu::item:selected { background-color: @selection@; color: @selectionText@; }
QMenu::separator { height: 1px; background: @border@; margin: 5px 8px; }

/* ---- 滚动条 ---- */
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px 2px 2px 0; }
QScrollBar::handle:vertical { background: @scrollHandle@; min-height: 24px; border-radius: 3px; }
QScrollBar::handle:vertical:hover { background: @scrollHandleHover@; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 0 2px 2px 2px; }
QScrollBar::handle:horizontal { background: @scrollHandle@; min-width: 24px; border-radius: 3px; }
QScrollBar::handle:horizontal:hover { background: @scrollHandleHover@; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }

/* ---- 分割条 ---- */
QSplitter::handle { background-color: @handle@; }
QSplitter::handle:hover { background-color: @handleHover@; }
QSplitter::handle:horizontal { width: 6px; }
QSplitter::handle:vertical { height: 6px; }

/* ---- 标签页 / 分组框 ---- */
QTabWidget::pane { border: 1px solid @border@; border-radius: 10px; top: -1px; background: @input@; }
QTabBar::tab { background: transparent; color: @textDim@; padding: 7px 14px; border-bottom: 2px solid transparent; }
QTabBar::tab:hover { color: @textBright@; }
QTabBar::tab:selected { color: @textBright@; border-bottom-color: @accent@; }
QGroupBox { border: 1px solid @border@; border-radius: 10px; margin-top: 14px; padding-top: 10px; background: transparent; }
QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; left: 12px; padding: 0 5px; color: @textDim@; }
)QSS");
    return substituteThemeTokens(templ, activePalette(), qssFontFamilyRule());
}

QString ps::combinedStyleSheet() {
    const QHash<QString, QString> palette = activePalette();
    QString qss = baseStyleSheet();
    if (const ps::PluginInfo* p = findPlugin(g.activeUi, QStringLiteral("ui"))) {
        if (!p->stylesheet.isEmpty()) {
            QFile f(p->rootDir + QStringLiteral("/") + p->stylesheet);
            if (f.open(QIODevice::ReadOnly)) {
                const QString extra = resolveQssUrls(QString::fromUtf8(f.readAll()), p->rootDir);
                qss += QStringLiteral("\n/* UI 插件: ") + p->id + QStringLiteral(" */\n");
                qss += substituteThemeTokens(extra, palette, QString());   // 插件 QSS 也可使用 @token@
                qss += QStringLiteral("\n");
            }
        }
    }
    return qss;
}

QString ps::uiLogoPath() {
    if (const ps::PluginInfo* p = findPlugin(g.activeUi, "ui")) {
        if (!p->logo.isEmpty()) return p->rootDir + "/" + p->logo;
    }
    return QString();
}

QPixmap ps::uiLogoPixmap() {
    const QString path = uiLogoPath();
    if (path.isEmpty()) return QPixmap();
    if (!imageWithinLimits(path)) return QPixmap();   // 防御性复查: 不解码超限图片
    return QPixmap(path);
}

QVector<ps::PluginInfo> ps::plugins() { return g.valid; }

QVector<ps::PluginInfo> ps::pluginsOfType(const QString& type) {
    QVector<ps::PluginInfo> out;
    for (const ps::PluginInfo& p : g.valid) if (p.type == type) out.append(p);
    return out;
}

QStringList ps::pluginErrors() { return g.errors; }

QString ps::activeLanguageId() { return g.activeLanguage; }
QString ps::activeUiId() { return g.activeUi; }

QString ps::languageSelection() {
    return g.languageSetting.isEmpty() ? QStringLiteral("auto") : g.languageSetting;
}

bool ps::languageIsAuto() { return g.languageSetting.isEmpty() || g.languageSetting == QStringLiteral("auto"); }

QString ps::systemLanguageId() { return detectSystemLanguageId(); }

bool ps::setActiveLanguage(const QString& id) {
    const QString sel = id.trimmed().isEmpty() ? QStringLiteral("auto") : id.trimmed();
    if (sel != QStringLiteral("auto") && !findPlugin(sel, "language")) return false;
    g.languageSetting = sel;
    QSettings st(configFilePath(), QSettings::IniFormat);
    st.setValue(QStringLiteral("plugins/language"), sel);
    g.activeLanguage = resolveActiveLanguageId();
    g.defaultUiFontFamily = pickDefaultUiFontFamily();
    loadTranslationsLocked();
    return true;
}

bool ps::setActiveUi(const QString& id) {
    if (!id.isEmpty() && !findPlugin(id, "ui")) return false;
    g.activeUi = id;
    QSettings st(configFilePath(), QSettings::IniFormat);
    st.setValue(QStringLiteral("plugins/ui"), id);
    loadTranslationsLocked();
    return true;
}

QString ps::tr(const QString& source) { return g.translations.value(source, source); }

void ps::translateWidgets(QWidget* root) {
    if (!root) return;
    if (!root->windowTitle().isEmpty()) root->setWindowTitle(tr(root->windowTitle()));
    for (QLabel* l : root->findChildren<QLabel*>()) {
        if (l->objectName() == QLatin1String("speciesLegend")) continue;   // 由程序用已翻译名称拼装富文本
        // 翻译是纯文本: 默认 AutoText 会把 <img>/<a> 等解析为富文本, 统一改为 PlainText
        if (l->textFormat() == Qt::AutoText) l->setTextFormat(Qt::PlainText);
        const QString t = l->text();
        if (!t.isEmpty()) l->setText(tr(t));
    }
    for (QAbstractButton* b : root->findChildren<QAbstractButton*>()) {
        const QString t = b->text();
        if (!t.isEmpty()) b->setText(tr(t));
    }
    for (QGroupBox* gb : root->findChildren<QGroupBox*>()) {
        const QString t = gb->title();
        if (!t.isEmpty()) gb->setTitle(tr(t));
    }
    for (QComboBox* c : root->findChildren<QComboBox*>()) {
        for (int i = 0; i < c->count(); ++i) {
            const QString t = c->itemText(i);
            if (!t.isEmpty()) { const QString nt = tr(t); if (nt != t) c->setItemText(i, nt); }
        }
    }
    for (QTabWidget* tw : root->findChildren<QTabWidget*>()) {
        for (int i = 0; i < tw->count(); ++i) tw->setTabText(i, tr(tw->tabText(i)));
    }
    for (QLineEdit* le : root->findChildren<QLineEdit*>()) {
        const QString t = le->placeholderText();
        if (!t.isEmpty()) le->setPlaceholderText(tr(t));
    }
    for (QMenu* m : root->findChildren<QMenu*>()) {
        const QString t = m->title();
        if (!t.isEmpty()) m->setTitle(tr(t));
    }
    for (QAction* a : root->findChildren<QAction*>()) {
        const QString t = a->text();
        if (!t.isEmpty()) a->setText(tr(t));
    }
    QList<QWidget*> widgets = root->findChildren<QWidget*>();
    widgets.append(root);
    for (QWidget* w : widgets) {
        const QString t = w->toolTip();
        if (!t.isEmpty()) { const QString nt = tr(t); if (nt != t) w->setToolTip(nt); }
    }
}

void ps::applyUnifiedUi(QWidget* window) {
    if (qApp) {
        qApp->setStyleSheet(combinedStyleSheet());
        // 字体族: 默认使用系统字体; UI 插件或用户可在插件管理中选择其他字体。
        QFont f = qApp->font();
        const QString fam = effectiveFontFamily();
        if (fam.isEmpty() || fam == systemFontFamily()) {
            f = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
        } else {
            f.setFamily(fam);
        }
        qApp->setFont(f);
        const QPixmap logo = uiLogoPixmap();
        if (!logo.isNull()) qApp->setWindowIcon(QIcon(logo));
    }
    if (window) translateWidgets(window);
}

bool ps::refreshPlugins() {
    g.errors.clear();
    g.valid.clear();
    // 每次进程使用独立的 0700 缓存目录, 避免多实例并发互删缓存与符号链接竞争
    const QString baseCache = pluginCacheDir();
    QDir().mkpath(baseCache);
    static QString instanceCache;
    if (instanceCache.isEmpty()) {
        instanceCache = baseCache + QStringLiteral("/run-")
            + QString::number(QCoreApplication::applicationPid()) + QStringLiteral("-")
            + QString::number(QRandomGenerator::global()->generate(), 16);
    }
    const QString cache = instanceCache;
    QDir(cache).removeRecursively();
    QDir().mkpath(cache);
    QFile::setPermissions(cache, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    QSet<QString> seenIds;
    int cacheIndex = 0;
    constexpr int MAX_SCAN_ENTRIES = 256;
    int scannedEntries = 0;
    for (const QString& dirPath : pluginSearchDirs()) {
        QDir dir(dirPath);
        const QFileInfoList zips = dir.entryInfoList(QStringList() << QStringLiteral("*.zip"), QDir::Files, QDir::Name);
        for (const QFileInfo& zi : zips) {
            if (scannedEntries >= MAX_SCAN_ENTRIES) {
                g.errors.append(QStringLiteral("插件扫描数量超过上限 (") + QString::number(MAX_SCAN_ENTRIES) + QStringLiteral("), 已忽略剩余条目"));
                break;
            }
            ++scannedEntries;
            const QString abs = zi.absoluteFilePath();
            const QString key = QCryptographicHash::hash(abs.toUtf8(), QCryptographicHash::Sha1).toHex().left(10);
            const QString dest = cache + QStringLiteral("/") + key + QStringLiteral("-") + QString::number(cacheIndex++);
            QString e;
            if (!extractZip(abs, dest, &e)) {
                g.errors.append(QStringLiteral("插件包无效: ") + QFileInfo(abs).fileName() + QStringLiteral(": ") + redactHome(e));
                continue;
            }
            ps::PluginInfo info;
            if (!parsePluginDir(dest, abs, &info, &e)) {
                g.errors.append(QStringLiteral("插件清单无效: ") + QFileInfo(abs).fileName() + QStringLiteral(": ") + redactHome(e));
                continue;
            }
            if (seenIds.contains(info.id)) continue;
            seenIds.insert(info.id);
            g.valid.append(info);
        }
        const QFileInfoList subdirs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo& si : subdirs) {
            if (scannedEntries >= MAX_SCAN_ENTRIES) break;
            ++scannedEntries;
            const QString subAbs = si.absoluteFilePath();
            if (!QFileInfo::exists(subAbs + QStringLiteral("/meta.json"))) continue;
            ps::PluginInfo info;
            QString e;
            if (!parsePluginDir(subAbs, subAbs, &info, &e)) {
                g.errors.append(QStringLiteral("插件目录清单无效: ") + QFileInfo(subAbs).fileName() + QStringLiteral(": ") + redactHome(e));
                continue;
            }
            if (seenIds.contains(info.id)) continue;
            seenIds.insert(info.id);
            g.valid.append(info);
        }
    }
    if (g.languageSetting.isEmpty()) g.languageSetting = QStringLiteral("auto");
    if (g.languageSetting != QStringLiteral("auto") && !findPlugin(g.languageSetting, "language")) {
        g.languageSetting = QStringLiteral("auto");
        QSettings st(configFilePath(), QSettings::IniFormat);
        st.setValue(QStringLiteral("plugins/language"), g.languageSetting);
    }
    g.activeLanguage = resolveActiveLanguageId();
    if (!g.activeUi.isEmpty() && !findPlugin(g.activeUi, "ui")) {
        g.activeUi.clear();
        QSettings st(configFilePath(), QSettings::IniFormat);
        st.setValue(QStringLiteral("plugins/ui"), QString());
    }
    loadTranslationsLocked();
    // 语言可能变化 (自动检测或手动切换), 重新解析默认界面字体
    g.defaultUiFontFamily = pickDefaultUiFontFamily();
    return true;
}

bool ps::importPluginZip(const QString& zipPath, QString* error) {
    constexpr qint64 MAX_ZIP_BYTES = 128LL * 1024 * 1024;
    // 只打开源文件一次: 校验/解析/写入都用同一份内存数据, 避免校验后源文件被替换 (TOCTOU)
    QFile src(zipPath);
    if (!src.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("找不到文件: ") + zipPath;
        return false;
    }
    if (src.size() > MAX_ZIP_BYTES) {
        if (error) *error = QStringLiteral("ZIP 文件过大 (上限 128 MiB)");
        return false;
    }
    const QByteArray data = src.readAll();
    if (data.size() > MAX_ZIP_BYTES) {
        if (error) *error = QStringLiteral("ZIP 文件过大 (上限 128 MiB)");
        return false;
    }
    QString pluginId;
    {
        QTemporaryDir tmp;
        if (!tmp.isValid()) {
            if (error) *error = QStringLiteral("无法创建临时解包目录");
            return false;
        }
        QString e;
        if (!extractZipData(data, tmp.path(), &e)) { if (error) *error = redactHome(e); return false; }
        ps::PluginInfo info;
        if (!parsePluginDir(tmp.path(), zipPath, &info, &e)) { if (error) *error = redactHome(e); return false; }
        pluginId = info.id;
    }
    QDir().mkpath(pluginUserDir());
    const QString target = pluginUserDir() + QStringLiteral("/") + pluginId + QStringLiteral(".zip");
    QSaveFile out(target);
    if (!out.open(QIODevice::WriteOnly)) {
        if (error) *error = QStringLiteral("无法写入用户插件目录") + QStringLiteral(": ") + redactHome(target);
        return false;
    }
    if (out.write(data) != data.size() || !out.commit()) {
        if (error) *error = QStringLiteral("无法写入用户插件目录") + QStringLiteral(": ") + target;
        return false;
    }
    refreshPlugins();
    return true;
}

QString ps::findProgramBinary(const QString& id) {
    return findProgramBinaryVariant(id, QString());
}

// 程序查找信任校验: 目录必须属于当前用户或 root, 且不能 world-writable;
// group-writable 仅允许当前进程的 effective group (避免共享组内其他用户替换)。
#ifdef _WIN32
// Windows 没有 POSIX uid/gid/mode 位: 用 ACL 检查目录/文件是否被宽泛用户组 (Everyone/Users/
// Authenticated Users/INTERACTIVE 等) 赋予写权限, 防止在共享可写目录放置恶意子程序。
static bool winSidIsBroadUntrusted(PSID sid) {
    if (!sid) return false;
    LPWSTR str = nullptr;
    if (!ConvertSidToStringSidW(sid, &str) || !str) return true;   // 无法解析时按不可信处理
    static const wchar_t* const bad[] = {
        L"S-1-1-0",      // Everyone
        L"S-1-5-32-545", // BUILTIN\Users
        L"S-1-5-11",     // Authenticated Users
        L"S-1-5-4",      // INTERACTIVE
        L"S-1-5-7",      // ANONYMOUS LOGON
        L"S-1-5-32-546", // Guests
        L"S-1-5-2",      // NETWORK
        L"S-1-15-2-1",   // ALL APPLICATION PACKAGES
        L"S-1-15-2-2",   // ALL RESTRICTED APPLICATION PACKAGES
    };
    bool badSid = false;
    for (const wchar_t* b : bad) {
        if (wcscmp(str, b) == 0) { badSid = true; break; }
    }
    LocalFree(str);
    return badSid;
}

static bool winPathHasUntrustedWrite(const QString& path, bool isDir) {
    const QString native = QDir::toNativeSeparators(path);
    PSID owner = nullptr; PACL dacl = nullptr; PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD rc = GetNamedSecurityInfoW(
        reinterpret_cast<LPCWSTR>(native.utf16()), SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION, &owner, nullptr, &dacl, nullptr, &sd);
    if (rc != ERROR_SUCCESS) return true;   // 无法读取 ACL 时按不可信处理
    bool untrusted = false;
    if (!dacl) {
        untrusted = true;   // NULL DACL = 所有人可访问
    } else {
        ACL_SIZE_INFORMATION asi{};
        if (!GetAclInformation(dacl, &asi, sizeof(asi), AclSizeInformation)) {
            untrusted = true;
        } else {
            const DWORD baseMask = FILE_WRITE_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES |
                DELETE | WRITE_DAC | WRITE_OWNER | FILE_DELETE_CHILD | GENERIC_WRITE | GENERIC_ALL;
            const DWORD mask = isDir ? baseMask : (baseMask | FILE_APPEND_DATA);
            for (DWORD i = 0; i < asi.AceCount && !untrusted; ++i) {
                void* ace = nullptr;
                if (!GetAce(dacl, i, &ace) || !ace) continue;
                const auto* hdr = static_cast<const ACE_HEADER*>(ace);
                if (hdr->AceType != ACCESS_ALLOWED_ACE_TYPE) continue;
                const auto* a = static_cast<const ACCESS_ALLOWED_ACE*>(ace);
                if ((a->Mask & mask) == 0) continue;
                PSID sid = reinterpret_cast<PSID>(const_cast<DWORD*>(&a->SidStart));
                if (winSidIsBroadUntrusted(sid)) untrusted = true;
            }
        }
    }
    if (sd) LocalFree(sd);
    return untrusted;
}

static bool trustedDirComponent(const QString& path, bool checkAcl) {
    const QFileInfo fi(path);
    if (!fi.exists() || !fi.isDir()) return false;
    const QString native = QDir::toNativeSeparators(path);
    const DWORD attrs = GetFileAttributesW(reinterpret_cast<LPCWSTR>(native.utf16()));
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    return !checkAcl || !winPathHasUntrustedWrite(path, true);
}

static bool trustedDirChain(const QString& dir) {
    const QString canon = QFileInfo(dir).canonicalFilePath();
    if (canon.isEmpty()) return false;
    const QString home = QDir::cleanPath(QDir::homePath());
    QString cur = QDir::cleanPath(canon);
    for (;;) {
        // 家目录及其上级由系统/用户自身管理, 默认 ACL 常含宽泛写 ACE;
        // 这些祖先只校验存在性与无重解析点, 对安装目录及其子目录仍执行严格 ACL 校验。
        const QString curTrim = (cur.size() > 3 && cur.endsWith(QLatin1Char('/')))
            ? cur.chopped(1) : cur;
        // 盘符根目录 (如 C:/) 同样由系统管理, 豁免宽泛 ACL 检查
        const bool homeOrAbove = curTrim.size() <= 3 ||
            (!home.isEmpty() && (curTrim.compare(home, Qt::CaseInsensitive) == 0 ||
             home.startsWith(curTrim + QLatin1Char('/'), Qt::CaseInsensitive)));
        if (!trustedDirComponent(cur, !homeOrAbove)) return false;
        const int slash = cur.lastIndexOf(QLatin1Char('/'));
        if (slash < 0) break;
        QString up = cur.left(slash);
        if (up.isEmpty()) break;
        if (up.endsWith(QLatin1Char(':'))) up += QLatin1Char('/');
        if (up == cur) break;
        cur = up;
    }
    return true;
}

static bool trustedExecutableInRoot(const QString& root, const QString& cand) {
    const QFileInfo fi(cand);
    if (!fi.isFile() || !fi.isExecutable()) return false;
    const QString canonFile = fi.canonicalFilePath();
    const QString canonRoot = QFileInfo(root).canonicalFilePath();
    if (canonFile.isEmpty() || canonRoot.isEmpty()) return false;
    const QString prefix = canonRoot.endsWith(QLatin1Char('/'))
        ? canonRoot : canonRoot + QLatin1Char('/');
    if (!canonFile.startsWith(prefix, Qt::CaseInsensitive)) return false;
    const QString native = QDir::toNativeSeparators(canonFile);
    const DWORD attrs = GetFileAttributesW(reinterpret_cast<LPCWSTR>(native.utf16()));
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    return !winPathHasUntrustedWrite(canonFile, false);
}
#else
static bool trustedDirComponent(const QString& path) {
    struct stat st{};
    if (::stat(QFile::encodeName(path).constData(), &st) != 0) return false;
    if (!S_ISDIR(st.st_mode)) return false;
    if (st.st_uid != ::geteuid() && st.st_uid != 0) return false;
    if (st.st_mode & S_IWOTH) return false;
    if ((st.st_mode & S_IWGRP) && st.st_gid != ::getegid()) return false;
    return true;
}

static bool trustedDirChain(const QString& dir) {
    const QString canon = QFileInfo(dir).canonicalFilePath();
    if (canon.isEmpty()) return false;
    if (!trustedDirComponent(QStringLiteral("/"))) return false;
    QString cur;
    for (const QString& part : canon.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        cur += QLatin1Char('/') + part;
        if (!trustedDirComponent(cur)) return false;
    }
    return true;
}

static bool trustedExecutableInRoot(const QString& root, const QString& cand) {
    QFileInfo fi(cand);
    if (!fi.isFile() || !fi.isExecutable()) return false;
    const QString canonFile = fi.canonicalFilePath();
    const QString canonRoot = QFileInfo(root).canonicalFilePath();
    if (canonFile.isEmpty() || canonRoot.isEmpty()) return false;
    if (!canonFile.startsWith(canonRoot + QLatin1Char('/'))) return false;
    struct stat st{};
    if (::stat(QFile::encodeName(canonFile).constData(), &st) != 0) return false;
    if (!S_ISREG(st.st_mode) || (st.st_mode & 0111) == 0) return false;
    if (st.st_uid != ::geteuid()) return false;
    if (st.st_mode & S_IWOTH) return false;
    if ((st.st_mode & S_IWGRP) && st.st_gid != ::getegid()) return false;
    return true;
}
#endif

QString ps::findProgramBinaryVariant(const QString& id, const QString& variant) {
    // id 只允许简单标识符, 防止通过 --open 传入 ../ 之类的路径跳出受信任根目录
    if (id.isEmpty() || id.contains('/') || id.contains('\\') || id.contains(QStringLiteral(".."))) return QString();
    const QString suffix = variant.isEmpty() ? QString() : (QStringLiteral("-") + variant);
    QStringList names;
    QStringList envVars;
    if (id == "nbody-gravity") {
        names << QStringLiteral("nbody-gravity") << QStringLiteral("nbodyqt");
        envVars << QStringLiteral("PHYSICS_SIM_GRAVITY_BIN");
    } else if (id == "micro-particles") {
        names << QStringLiteral("micro-particles") << QStringLiteral("nbodyqt-test") << QStringLiteral("nbodyqt");
        envVars << QStringLiteral("PHYSICS_SIM_MICRO_BIN");
    } else if (id == "fluid-particles") {
        names << QStringLiteral("fluid-particles");
        envVars << QStringLiteral("PHYSICS_SIM_FLUID_BIN");
    } else if (id == "math-toolbox") {
        names << QStringLiteral("math-toolbox");
        envVars << QStringLiteral("PHYSICS_SIM_MATH_BIN");
    } else {
        names << id;
    }
    for (QString& name : names) {
        name += suffix;
#ifdef _WIN32
        name += QStringLiteral(".exe");
#endif
    }
    for (QString var : envVars) {
        if (!variant.isEmpty()) {
            var.chop(4);   // 去掉 "_BIN"
            var += QStringLiteral("_") + variant.toUpper() + QStringLiteral("_BIN");
        }
        const QString v = qEnvironmentVariable(var.toUtf8().constData());
        if (!v.isEmpty()) {
            QFileInfo fi(v);
            if (fi.isFile() && fi.isExecutable()) return fi.absoluteFilePath();
        }
    }
    // 默认只信任程序自身所在目录及其上级 (安装/仓库布局)。当前目录搜索需显式启用,
    // 避免从不可信工作目录意外执行同名程序; 环境变量覆盖是显式入口。
    QStringList roots;
    roots << QCoreApplication::applicationDirPath();
    const QString dev = qEnvironmentVariable("PHYSICS_SIM_DEV_SEARCH");
    if (!dev.isEmpty() && dev != "0") roots << QDir::currentPath();
    QSet<QString> visited;
    for (const QString& base : roots) {
        QDir d(base);
        for (int up = 0; up < 8; ++up) {
            const QString a = d.absolutePath();
            if (!visited.contains(a) && trustedDirChain(a)) {
                visited.insert(a);
                for (const QString& name : names) {
                    // 仅允许明确的程序目录布局, 不再接受 <祖先目录>/<程序名> 或 bin/<程序名>
                    const QStringList cands = {
                        a + QStringLiteral("/programs/") + id + QStringLiteral("/qt/") + name,
                        a + QStringLiteral("/programs/") + id + QStringLiteral("/") + name,
                        a + QStringLiteral("/") + id + QStringLiteral("/qt/") + name,
                        a + QStringLiteral("/") + id + QStringLiteral("/") + name,
                    };
                    for (const QString& c : cands) {
                        if (trustedExecutableInRoot(a, c))
                            return QFileInfo(c).canonicalFilePath();
                    }
                }
            }
            if (!d.cdUp()) break;
        }
    }
    return QString();
}

long long ps::readStdinToTmp(FILE* out, long long maxBytes, int timeoutMs,
                             bool* tooBig, bool* ioErr) {
    if (tooBig) *tooBig = false;
    if (ioErr) *ioErr = false;
    if (!out) { if (ioErr) *ioErr = true; return 0; }
    if (timeoutMs < 0) timeoutMs = 0;
#ifndef _WIN32
    int fd = fileno(stdin);
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    long long total = 0;
    bool eof = false, big = false, err = false;
    for (int waitMs = 0; waitMs < timeoutMs && !eof && !big && !err; waitMs += 20) {
        fd_set rf; FD_ZERO(&rf); FD_SET(fd, &rf);
        struct timeval tv {0, 20000};
        if (select(fd + 1, &rf, nullptr, nullptr, &tv) <= 0) continue;
        char tmp[65536];
        ssize_t got = read(fd, tmp, sizeof(tmp));
        if (got > 0) {
            if (total + (long long)got > maxBytes) { big = true; break; }
            if (fwrite(tmp, 1, (size_t)got, out) != (size_t)got) { err = true; break; }
            total += got;
        } else if (got == 0) {
            eof = true;
        } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            err = true;
        }
    }
    fcntl(fd, F_SETFL, fl);
    if (tooBig) *tooBig = big;
    if (ioErr) *ioErr = err;
    return total;
#else
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    if (h == INVALID_HANDLE_VALUE || h == nullptr) { if (ioErr) *ioErr = true; return 0; }
    const int oldMode = _setmode(_fileno(stdin), _O_BINARY);
    const DWORD type = GetFileType(h);
    long long total = 0;
    bool big = false, err = false;
    char tmp[65536];
    if (type == FILE_TYPE_PIPE) {
        // 管道: 非阻塞窥探 + 轮询等待, 语义与 POSIX 的 O_NONBLOCK + select 一致
        const ULONG_PTR start = GetTickCount64();
        for (;;) {
            DWORD avail = 0;
            if (!PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr)) {
                const DWORD e = GetLastError();
                if (e != ERROR_BROKEN_PIPE) err = true;
                break;
            }
            if (avail == 0) {
                if (GetTickCount64() - start >= (ULONG_PTR)timeoutMs) break;
                Sleep(20);
                continue;
            }
            const DWORD want = avail > (DWORD)sizeof(tmp) ? (DWORD)sizeof(tmp) : avail;
            DWORD got = 0;
            if (!ReadFile(h, tmp, want, &got, nullptr)) {
                const DWORD e = GetLastError();
                if (e != ERROR_BROKEN_PIPE) err = true;
                break;
            }
            if (got == 0) break;
            if (total + (long long)got > maxBytes) { big = true; break; }
            if (fwrite(tmp, 1, (size_t)got, out) != (size_t)got) { err = true; break; }
            total += got;
        }
    } else if (type == FILE_TYPE_DISK) {
        // 重定向自文件: 阻塞读到 EOF
        for (;;) {
            DWORD got = 0;
            if (!ReadFile(h, tmp, (DWORD)sizeof(tmp), &got, nullptr)) {
                const DWORD e = GetLastError();
                if (e != ERROR_BROKEN_PIPE && e != ERROR_HANDLE_EOF) err = true;
                break;
            }
            if (got == 0) break;
            if (total + (long long)got > maxBytes) { big = true; break; }
            if (fwrite(tmp, 1, (size_t)got, out) != (size_t)got) { err = true; break; }
            total += got;
        }
    } else {
        // 控制台 (FILE_TYPE_CHAR) 等无法非阻塞窥探的句柄: 视为无数据 (由调用方报超时)
        total = 0;
    }
    if (oldMode != -1) _setmode(_fileno(stdin), oldMode);
    if (tooBig) *tooBig = big;
    if (ioErr) *ioErr = err;
    return total;
#endif
}

void ps::setupDebugConsole() {
#ifdef _WIN32
    // 已重定向到文件/管道的标准流保持原样 (如 prog --debug > log.txt)
    auto isRedirected = [](int fd) {
        const intptr_t h = _get_osfhandle(fd);
        if (h == -1 || h == -2) return false;
        const DWORD t = GetFileType(reinterpret_cast<HANDLE>(h));
        return t == FILE_TYPE_DISK || t == FILE_TYPE_PIPE;
    };
    const bool outRedirected = isRedirected(_fileno(stdout));
    const bool errRedirected = isRedirected(_fileno(stderr));
    const bool inRedirected = isRedirected(_fileno(stdin));
    // 父进程已有控制台 (cmd / 终端) 时直接附加, 不新开窗口;
    // 否则 (如资源管理器双击) 新建控制台窗口。
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) {
        if (!AllocConsole()) return;
    }
    FILE* f = nullptr;
    if (!outRedirected) freopen_s(&f, "CONOUT$", "w", stdout);
    if (!errRedirected) freopen_s(&f, "CONOUT$", "w", stderr);
    if (!inRedirected) freopen_s(&f, "CONIN$", "r", stdin);
    // 程序以 UTF-8 编译 (/utf-8), 控制台同样切到 UTF-8, 中文日志才能正常显示
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    // 调试日志即时可见 (不等待缓冲区满)
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
#else
    // 非 Windows 平台: 从终端启动本来就有终端, 无需处理
#endif
}

QString ps::pathFromArgv(const char* arg) {
    if (!arg) return QString();
#ifdef _WIN32
    return QString::fromLocal8Bit(arg);   // Windows argv 为 ANSI 代码页
#else
    return QString::fromUtf8(arg);        // Linux/macOS argv 为 UTF-8
#endif
}

FILE* ps::fopenPath(const QString& path, const char* mode) {
#ifdef _WIN32
    const std::wstring wp = path.toStdWString();
    const std::wstring wm = QString::fromLatin1(mode).toStdWString();
    return _wfopen(wp.c_str(), wm.c_str());
#else
    return std::fopen(QFile::encodeName(path).constData(), mode);
#endif
}

bool ps::replaceFile(const QString& src, const QString& dst) {
#ifdef _WIN32
    // MSVC 的 rename 在目标已存在时会失败; MoveFileExW 可原子覆盖同卷目标
    return MoveFileExW(reinterpret_cast<const wchar_t*>(src.utf16()),
                       reinterpret_cast<const wchar_t*>(dst.utf16()),
                       MOVEFILE_REPLACE_EXISTING) != 0;
#else
    return std::rename(QFile::encodeName(src).constData(),
                       QFile::encodeName(dst).constData()) == 0;
#endif
}

bool ps::removePath(const QString& path) {
#ifdef _WIN32
    return _wremove(reinterpret_cast<const wchar_t*>(path.utf16())) == 0;
#else
    return std::remove(QFile::encodeName(path).constData()) == 0;
#endif
}
