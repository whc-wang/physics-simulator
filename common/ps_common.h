// physics-simulator 公共模块: 统一主题、语言插件、UI 插件、ZIP 插件包加载。
// 供主入口 launcher 与两个子程序共同使用。
#pragma once

#include <QApplication>
#include <QHash>
#include <QPixmap>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdio>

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
    QHash<QString, QString> colors;  // UI 插件: 配色令牌覆盖 (含渐变 stop)
    QString fontFamily;    // UI 插件: 默认字体族 (空 = 系统默认字体)
    QStringList fonts;     // UI 插件: 推荐字体族 (字体选择器用)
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

// 主题配色令牌 (由 UI 插件 meta.json 的 ui.colors / ui.gradients 覆盖)。
// 令牌名如 text / accent / cardFrom / cardTo ... 见 plugins/README.md。
QHash<QString, QString> defaultPalette();
QHash<QString, QString> activePalette();
QString paletteValue(const QString& key);
// 把 CSS 片段里的 @token@ 替换为当前配色值 (供程序内联样式使用)。
QString themed(const QString& css);

// 字体: "auto" (跟随主题) / "system" (系统默认) / 字体族名。
// 默认 auto; 主题未指定字体时即系统默认字体。
QString fontSelection();
bool setFontSelection(const QString& selection);
QString systemFontFamily();
QString effectiveFontFamily();
QStringList themeFonts();
QStringList selectableFontFamilies();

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
// 按引擎变体定位: variant 为空 = GPU 版, "cpu" = CPU 版 (<name>-cpu)。
QString findProgramBinaryVariant(const QString& id, const QString& variant);

// Windows 下 GUI 子系统程序默认没有控制台窗口。带 --debug 启动时调用本函数:
// 若父进程已有控制台则附加到该控制台, 否则新建一个控制台窗口, 并把
// stdout/stderr/stdin 重新绑定到控制台 (已重定向到文件/管道的流保持不变),
// 控制台代码页切到 UTF-8 避免中文日志乱码。非 Windows 平台为空操作。
void setupDebugConsole();

// ---- 跨平台路径/文件辅助 (Windows 下使用宽字符 API, 支持中文等非 ASCII 路径) ----
// 命令行路径参数 (argv) 转 QString: Windows 下 argv 为 ANSI 代码页, 其它平台为 UTF-8。
QString pathFromArgv(const char* arg);
// 按 Unicode 路径打开文件 (Windows 用 _wfopen, POSIX 用 UTF-8 路径)。
FILE* fopenPath(const QString& path, const char* mode);
// 原子替换目标文件 (目标已存在时覆盖; Windows 用 MoveFileExW, POSIX 用 rename)。
bool replaceFile(const QString& src, const QString& dst);
// 删除文件。
bool removePath(const QString& path);

// 把 stdin 的二进制数据读入已打开的临时文件 out (供 --load-from - 使用):
// 管道场景最多等待 timeoutMs 毫秒 (发送方可能尚未启动), 读到 EOF 即结束;
// 超过 maxBytes 或发生 I/O 错误时提前停止。返回读取到的总字节数。
// POSIX 用 O_NONBLOCK + select 轮询, Windows 用 PeekNamedPipe 轮询。
long long readStdinToTmp(FILE* out, long long maxBytes, int timeoutMs,
                         bool* tooBig = nullptr, bool* ioErr = nullptr);

} // namespace ps
