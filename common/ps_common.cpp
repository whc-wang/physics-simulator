#include "ps_common.h"

#include <QAbstractButton>
#include <QAction>
#include <QComboBox>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGroupBox>
#include <QHash>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLabel>
#include <QLocale>
#include <QLineEdit>
#include <QMenu>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QTabWidget>
#include <QUrl>
#include <QWidget>
#include <zlib.h>

namespace {

struct PsState {
    QStringList errors;
    QVector<ps::PluginInfo> valid;
    QHash<QString, QString> translations;
    QString activeLanguage;
    QString languageSetting = QStringLiteral("auto");
    QString activeUi;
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
    quint16 method = 0;
    quint32 crc = 0;
    quint32 compSize = 0;
    quint32 uncompSize = 0;
    quint32 localOffset = 0;
};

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
    entries->clear();
    int pos = static_cast<int>(cdOffset);
    const int end = static_cast<int>(cdOffset + cdSize);
    for (int i = 0; i < count; ++i) {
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
        if (pos + 46 + nameLen > end) { if (err) *err = QStringLiteral("ZIP 文件名越界"); return false; }
        e.name = QString::fromUtf8(data.constData() + pos + 46, nameLen);
        entries->append(e);
        pos += 46 + nameLen + extraLen + commentLen;
    }
    return true;
}

bool extractZip(const QString& zipPath, const QString& destDir, QString* err) {
    QFile zf(zipPath);
    if (!zf.open(QIODevice::ReadOnly)) { if (err) *err = QStringLiteral("无法打开 ZIP"); return false; }
    const QByteArray data = zf.readAll();
    QVector<ZipEntry> entries;
    if (!parseZip(data, &entries, err)) return false;
    if (entries.size() > 1000) { if (err) *err = QStringLiteral("ZIP 文件数过多"); return false; }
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
        QFile of(target);
        if (!of.open(QIODevice::WriteOnly | QIODevice::Truncate)) { if (err) *err = QStringLiteral("无法写入 ") + target; return false; }
        if (of.write(out) != out.size()) { if (err) *err = QStringLiteral("写入失败 ") + target; return false; }
        of.close();
    }
    return true;
}
// ---- meta.json 解析与校验 ----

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
        if (out->stylesheet.isEmpty() && out->logo.isEmpty()) {
            if (err) *err = QStringLiteral("ui 插件至少需要 stylesheet 或 logo 之一");
            return false;
        }
        if (!out->stylesheet.isEmpty()) {
            if (!isSafeRelativePath(out->stylesheet) || !out->stylesheet.startsWith("ui/")) {
                if (err) *err = QStringLiteral("ui.stylesheet 必须位于 ui/ 目录") + QStringLiteral(": ") + out->stylesheet;
                return false;
            }
            if (!QFileInfo(rootDir + "/" + out->stylesheet).isFile()) {
                if (err) *err = QStringLiteral("ui.stylesheet 文件不存在: ") + out->stylesheet;
                return false;
            }
        }
        if (!out->logo.isEmpty()) {
            if (!isSafeRelativePath(out->logo) || !out->logo.startsWith(out->imagesDir + "/")) {
                if (err) *err = QStringLiteral("ui.logo 必须位于 ") + out->imagesDir + QStringLiteral("/ 目录: ") + out->logo;
                return false;
            }
            if (!QFileInfo(rootDir + "/" + out->logo).isFile()) {
                if (err) *err = QStringLiteral("ui.logo 文件不存在: ") + out->logo;
                return false;
            }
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
    const QString rootAbs = QDir(rootDir).absolutePath();
    css.replace(QStringLiteral("${PLUGIN_DIR}"), rootAbs);
    css.replace(QStringLiteral("$PLUGIN_DIR"), rootAbs);
    int pos = 0;
    while (true) {
        const int startUrl = css.indexOf(QStringLiteral("url("), pos);
        if (startUrl < 0) break;
        const int start = startUrl + 4;
        const int end = css.indexOf(QStringLiteral(")"), start);
        if (end < 0) break;
        QString raw = css.mid(start, end - start).trimmed();
        QString path = raw;
        if (path.size() >= 2 && path.startsWith(QStringLiteral("\"")) && path.endsWith(QStringLiteral("\""))) {
            path = path.mid(1, path.size() - 2).trimmed();
        }
        const bool skip = path.isEmpty() || path.startsWith(QStringLiteral("file:")) || path.startsWith(QStringLiteral("http:"))
            || path.startsWith(QStringLiteral("https:")) || path.startsWith(QStringLiteral("qrc:"))
            || path.startsWith(QStringLiteral("data:")) || path.startsWith(QStringLiteral("/"));
        if (!skip) {
            const QString abs = QDir(rootAbs).absoluteFilePath(path);
            path = abs;   // Qt 样式表直接使用本地绝对路径 (file:// URI 可能无法加载)
            css.replace(start, end - start, QStringLiteral("\"") + path + QStringLiteral("\""));
            pos = start + path.size() + 2;
        } else {
            pos = end + 1;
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
    QStringList bases;
    bases.append(QCoreApplication::applicationDirPath());
    bases.append(QDir::currentPath());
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
    refreshPlugins();
}

QString ps::baseStyleSheet() {
    return QStringLiteral(R"QSS(
QWidget { background-color:#0a1019; color:#cfd8ea; font-size:12px; }
QLabel { background: transparent; }
QToolTip { background-color:#101b2e; color:#cfd8ea; border:1px solid #2b4772; padding:3px; }
QPushButton { background:#16233a; border:1px solid #2b4772; border-radius:6px; padding:5px 9px; color:#cfd8ea; }
QPushButton:hover { background:#1f3352; border-color:#3d6298; }
QPushButton:pressed { background:#132036; }
QPushButton:disabled { color:#5a6a85; background:#0f1828; border-color:#1c2b45; }
QPushButton:checked { background:#24406b; border-color:#4b7fc4; }
QPushButton#launchButton { background:#214a7d; border-color:#3f73b8; padding:8px 18px; font-weight:600; }
QPushButton#launchButton:hover { background:#2a5c97; }
QFrame#programCard { background:#0d1624; border:1px solid #1b2a44; border-radius:10px; }
QFrame#programCard:hover { border-color:#3b5f95; }
QLabel#launcherTitle { font-size:24px; font-weight:700; color:#e8eefc; }
QLabel#launcherSubtitle { font-size:12px; color:#7f92b5; }
QLabel#programTitle { font-size:15px; font-weight:600; color:#e8eefc; }
QLabel#programSubtitle { color:#64769a; font-size:10px; }
QLabel#programDesc { color:#9fb2d4; }
QLabel#launcherSection { color:#8aa0c6; font-size:11px; }
QLabel#dialogSectionTitle { font-weight:600; color:#e8eefc; }
QLabel#dialogHint { color:#7f92b5; font-size:11px; }
QLabel#pluginErrors { color:#d98383; font-size:11px; }
QLabel#programStatus { color:#7f92b5; font-size:11px; }
QLabel#footerInfo { color:#64769a; font-size:11px; }
QSlider { background: transparent; }
QSlider::groove:horizontal { height:3px; background:#22314d; border-radius:1px; }
QSlider::sub-page:horizontal { background:#3b6fb5; border-radius:1px; }
QSlider::handle:horizontal { width:12px; margin:-5px 0; border-radius:6px; background:#5aa2ff; }
QSlider::handle:horizontal:hover { background:#7fb6ff; }
QCheckBox { background: transparent; spacing:6px; }
QListWidget { background:#0f1726; color:#9fb2d4; border:1px solid #1b2a44; border-radius:4px; }
QListWidget::item { padding:4px; }
QListWidget::item:selected { background:#1d3355; color:#dbe6fb; }
QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox { background:#0f1726; color:#cfd8ea; border:1px solid #1b2a44; border-radius:4px; padding:3px 6px; }
QComboBox QAbstractItemView { background:#0f1726; color:#cfd8ea; selection-background-color:#1d3355; }
QMenu { background:#101b2e; border:1px solid #2b4772; padding:4px; }
QMenu::item { padding:4px 18px; }
QMenu::item:selected { background:#1f3352; }
QScrollBar:vertical { background:#0a1019; width:10px; margin:0; }
QScrollBar::handle:vertical { background:#243a5e; min-height:20px; border-radius:4px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
QDialog { background:#0a1019; }
)QSS");
}

QString ps::combinedStyleSheet() {
    QString qss = baseStyleSheet();
    if (const ps::PluginInfo* p = findPlugin(g.activeUi, "ui")) {
        if (!p->stylesheet.isEmpty()) {
            QFile f(p->rootDir + "/" + p->stylesheet);
            if (f.open(QIODevice::ReadOnly)) {
                qss += QStringLiteral("\n/* UI 插件: ") + p->id + QStringLiteral(" */\n");
                qss += resolveQssUrls(QString::fromUtf8(f.readAll()), p->rootDir);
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
        const QPixmap logo = uiLogoPixmap();
        if (!logo.isNull()) qApp->setWindowIcon(QIcon(logo));
    }
    if (window) translateWidgets(window);
}

bool ps::refreshPlugins() {
    g.errors.clear();
    g.valid.clear();
    const QString cache = pluginCacheDir();
    QDir(cache).removeRecursively();
    QDir().mkpath(cache);
    QSet<QString> seenIds;
    int cacheIndex = 0;
    for (const QString& dirPath : pluginSearchDirs()) {
        QDir dir(dirPath);
        const QFileInfoList zips = dir.entryInfoList(QStringList() << QStringLiteral("*.zip"), QDir::Files, QDir::Name);
        for (const QFileInfo& zi : zips) {
            const QString abs = zi.absoluteFilePath();
            const QString key = QCryptographicHash::hash(abs.toUtf8(), QCryptographicHash::Sha1).toHex().left(10);
            const QString dest = cache + QStringLiteral("/") + key + QStringLiteral("-") + QString::number(cacheIndex++);
            QString e;
            if (!extractZip(abs, dest, &e)) {
                g.errors.append(QStringLiteral("插件包无效: ") + abs + QStringLiteral(": ") + e);
                continue;
            }
            ps::PluginInfo info;
            if (!parsePluginDir(dest, abs, &info, &e)) {
                g.errors.append(QStringLiteral("插件清单无效: ") + abs + QStringLiteral(": ") + e);
                continue;
            }
            if (seenIds.contains(info.id)) continue;
            seenIds.insert(info.id);
            g.valid.append(info);
        }
        const QFileInfoList subdirs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo& si : subdirs) {
            const QString subAbs = si.absoluteFilePath();
            if (!QFileInfo::exists(subAbs + QStringLiteral("/meta.json"))) continue;
            ps::PluginInfo info;
            QString e;
            if (!parsePluginDir(subAbs, subAbs, &info, &e)) {
                g.errors.append(QStringLiteral("插件目录清单无效: ") + subAbs + QStringLiteral(": ") + e);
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
    return true;
}

bool ps::importPluginZip(const QString& zipPath, QString* error) {
    if (!QFileInfo(zipPath).isFile()) {
        if (error) *error = QStringLiteral("找不到文件: ") + zipPath;
        return false;
    }
    const QString cache = pluginCacheDir();
    QDir().mkpath(cache);
    const QString tmp = cache + QStringLiteral("/import-tmp");
    QDir(tmp).removeRecursively();
    QString e;
    if (!extractZip(zipPath, tmp, &e)) { if (error) *error = e; return false; }
    ps::PluginInfo info;
    if (!parsePluginDir(tmp, zipPath, &info, &e)) { if (error) *error = e; return false; }
    QDir().mkpath(pluginUserDir());
    const QString target = pluginUserDir() + QStringLiteral("/") + info.id + QStringLiteral(".zip");
    const QString tmpTarget = target + QStringLiteral(".new");
    QFile::remove(tmpTarget);
    if (!QFile::copy(zipPath, tmpTarget)) {
        if (error) *error = QStringLiteral("无法复制插件到用户插件目录");
        return false;
    }
    QFile::remove(target);
    if (!QFile::rename(tmpTarget, target)) {
        if (error) *error = QStringLiteral("无法写入用户插件目录") + QStringLiteral(": ") + target;
        return false;
    }
    QDir(tmp).removeRecursively();
    refreshPlugins();
    return true;
}

QString ps::findProgramBinary(const QString& id) {
    QStringList names;
    QStringList envVars;
    if (id == "nbody-gravity") {
        names << QStringLiteral("nbody-gravity") << QStringLiteral("nbodyqt");
        envVars << QStringLiteral("PHYSICS_SIM_GRAVITY_BIN");
    } else if (id == "micro-particles") {
        names << QStringLiteral("micro-particles") << QStringLiteral("nbodyqt-test") << QStringLiteral("nbodyqt");
        envVars << QStringLiteral("PHYSICS_SIM_MICRO_BIN");
    } else {
        names << id;
    }
    for (const QString& var : envVars) {
        const QString v = qEnvironmentVariable(var.toUtf8().constData());
        if (!v.isEmpty()) {
            QFileInfo fi(v);
            if (fi.isFile() && fi.isExecutable()) return fi.absoluteFilePath();
        }
    }
    QStringList bases;
    bases << QCoreApplication::applicationDirPath() << QDir::currentPath();
    for (const QString& base : bases) {
        QDir d(base);
        for (int up = 0; up < 7; ++up) {
            const QString a = d.absolutePath();
            for (const QString& name : names) {
                const QStringList cands = {
                    a + QStringLiteral("/programs/") + id + QStringLiteral("/qt/") + name,
                    a + QStringLiteral("/programs/") + id + QStringLiteral("/") + name,
                    a + QStringLiteral("/") + id + QStringLiteral("/qt/") + name,
                    a + QStringLiteral("/") + id + QStringLiteral("/") + name,
                    a + QStringLiteral("/") + name,
                    a + QStringLiteral("/bin/") + name,
                };
                for (const QString& c : cands) {
                    QFileInfo fi(c);
                    if (fi.isFile() && fi.isExecutable()) return fi.absoluteFilePath();
                }
            }
            if (!d.cdUp()) break;
        }
    }
    for (const QString& name : names) {
        const QString found = QStandardPaths::findExecutable(name);
        if (!found.isEmpty()) return found;
    }
    return QString();
}
