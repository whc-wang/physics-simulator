// physics-simulator 公共模块: 统一主题、语言插件、UI 插件、ZIP 插件包加载。
// 供主入口 launcher 与两个子程序共同使用。
#pragma once

#include <QApplication>
#include <QPixmap>
#include <QString>
#include <QStringList>
#include <QVector>

namespace ps {

inline constexpr const char* kPluginSchema = "physics-simulator.plugin/1";

struct PluginInfo {
    QString id;
    QString name;
    QString version;
    QString type;          // "language" 或 "ui"
    QString description;
    QString author;
    QString license;
    QString homepage;
    QString sourcePath;    // 原始 .zip 或插件目录
    QString rootDir;       // 解包后的插件根目录
    QString locale;        // 语言插件: locale (如 en)
    QString languageName;  // 语言插件: 显示名 (如 English)
    QStringList languageFiles;
    QString stylesheet;    // UI 插件: 相对插件根目录的 QSS 路径
    QString logo;          // UI 插件: 相对插件根目录的 logo 路径 (images/)
    QString imagesDir;     // UI 插件: 图片目录 (默认 images)
    QString error;
    bool valid = false;

    bool isLanguage() const { return type == QLatin1String("language"); }
    bool isUi() const { return type == QLatin1String("ui"); }
};

// 初始化 (在 QApplication 构造之后调用一次): 设置应用元数据并扫描插件。
void initialize(QApplication* app);
QString appVersion();

// 统一基础主题 + 当前启用的 UI 插件样式 (按插件顺序覆盖基础主题)。
QString baseStyleSheet();
QString combinedStyleSheet();

// 语言插件翻译: source 为程序内置中文原文, 找不到时报原样返回。
QString tr(const QString& source);
// 递归翻译控件树的静态文本/提示/窗口标题。
void translateWidgets(QWidget* root);
// 应用应用级统一主题 (含当前 UI 插件) 并翻译窗口内控件。
void applyUnifiedUi(QWidget* window);

// 当前 UI 插件的 logo (未启用或未提供时为 null)。
QPixmap uiLogoPixmap();
QString uiLogoPath();

// 插件目录与配置。
QString configFilePath();
QString pluginUserDir();
QString pluginCacheDir();
QStringList pluginSearchDirs();

// 已扫描到的有效插件 (按搜索优先级去重) 与无效插件/加载错误信息。
QVector<PluginInfo> plugins();
QVector<PluginInfo> pluginsOfType(const QString& type);
QStringList pluginErrors();
bool refreshPlugins();
// 校验并导入一个 .zip 插件包到用户插件目录 (文件名 = <id>.zip); 成功后刷新。
bool importPluginZip(const QString& zipPath, QString* error = nullptr);

// 当前启用的语言 / UI 插件 id; 语言为空字符串 = 使用内置中文源文本, UI 为空 = 基础主题。
// activeLanguageId 为自动解析后的有效语言插件 id。
QString activeLanguageId();
QString activeUiId();
// 语言选择: "auto" (跟随系统) 或某个语言插件 id。
QString languageSelection();
bool languageIsAuto();
// 系统语言识别结果 ("zh-hans" / "zh-hant" / "english"; 未知回退 english)。
QString systemLanguageId();
bool setActiveLanguage(const QString& id);   // id 可为 "auto" 或语言插件 id; 空串等同 auto
bool setActiveUi(const QString& id);

// 在仓库/安装布局中定位子程序可执行文件; 找不到返回空字符串。
QString findProgramBinary(const QString& id);

} // namespace ps
