# 插件系统

`physics-simulator` 的插件是单个 **`.zip`** 文件。目前支持两种类型：

| `type` | 作用 |
|---|---|
| `language` | 通过 `lang/` 下的 JSON 翻译文件替换界面文字 |
| `ui` | 在基础主题之后追加 QSS 样式表，并可提供 logo / 图片 |

插件可由主入口的「插件管理」窗口导入并启用；插件系统作用于主入口与两个 Qt 桌面子程序。
Web 版保留原有 Web 界面，不加载 Qt 插件。

## 目录与发现规则

- 仓库自带示例源：`plugins/examples/`；已打包的示例：`plugins/dist/*.zip`。
- 用户插件目录（Linux）：`~/.local/share/physics-simulator/plugins`。
- 搜索顺序（从高到低）：
  1. 环境变量 `PHYSICS_SIM_PLUGIN_DIR`（多个目录用 `:` 分隔）；
  2. 用户插件目录；
  3. 从程序所在目录逐级向上查找的 `plugins/dist/` 与 `plugins/`。
- 搜索目录中的 `*.zip` 会被解包读取；也支持把「顶层有 meta.json 的目录」直接放入搜索目录（便于开发调试）。
- **同一 `id` 只保留优先级最高的一份**（高优先级目录先被扫描）。
- 每个 zip 会解压到 `~/.cache/physics-simulator/plugins/`，每次重新扫描都会重建缓存。
- 插件 zip 限制：不支持加密与 ZIP64；最多 1000 个条目、解压后总大小 ≤ 64 MiB、单文件 ≤ 32 MiB。

## 插件包结构

语言、图片等资源必须放在各自独立的目录：

```text
my-plugin.zip
├── meta.json          # 必需，且必须在 zip 顶层
├── lang/              # 语言插件的翻译文件
│   └── xx.json
├── ui/                # UI 插件的样式表
│   └── theme.qss
└── images/            # UI 插件的图片（logo 等）
    └── logo.png
```

- 语言插件的每个翻译文件必须位于 `lang/` 下；
- UI 插件的 `stylesheet` 必须位于 `ui/` 下；`logo` 必须位于图片目录（默认 `images/`）下；
- 路径必须为相对路径，不能包含 `..`；
- 打包时 `meta.json` 必须在 zip 的**顶层**（不要再套一层目录）：

```bash
cd examples/my-plugin
zip -r ../../dist/my-plugin.zip .    # 或使用 plugins/package.sh
```

## meta.json 规范

顶层是一个 JSON 对象，所有文本使用 UTF-8。

### 通用字段

| 字段 | 必需 | 说明 |
|---|---|---|
| `schema` | 是 | 固定为 `physics-simulator.plugin/1` |
| `id` | 是 | 插件唯一标识：小写字母或数字开头，仅含 `a-z 0-9 . _ -`，长度 1~64 |
| `name` | 是 | 显示名称 |
| `version` | 是 | 版本号字符串（建议 SemVer，如 `1.0.0`） |
| `type` | 是 | `language` 或 `ui` |
| `description` | 否 | 一句话说明 |
| `author` | 否 | 作者 |
| `license` | 否 | 协议（建议 SPDX 标识，如 `MIT`） |
| `homepage` | 否 | 主页 URL |

未知的额外字段会被忽略，以便将来扩展；schema 不匹配的包会被拒绝。

### `language` 对象（`type = language` 时必需）

| 字段 | 必需 | 说明 |
|---|---|---|
| `locale` | 是 | 语言区域标签，如 `en`、`zh-Hans`、`zh-Hant`（匹配 `[A-Za-z0-9_-]+`） |
| `name` | 否 | 该语言的自称（如 `English`、`简体中文`）；缺省时使用插件 `name` |
| `files` | 是 | 翻译文件数组；每项都必须以 `lang/` 开头且文件存在 |

### `ui` 对象（`type = ui` 时必需）

| 字段 | 必需 | 说明 |
|---|---|---|
| `stylesheet` | 否* | 相对插件根的 QSS 文件路径，必须位于 `ui/` 下 |
| `logo` | 否* | 相对插件根的图片路径，必须位于图片目录下；用作主入口 logo 与窗口图标 |
| `images_dir` | 否 | 图片目录名（插件根的单个目录名），默认 `images` |

\* `stylesheet` 与 `logo` 至少提供一个。

### 示例：语言插件（English）

```json
{
  "schema": "physics-simulator.plugin/1",
  "id": "english",
  "name": "English",
  "version": "1.0.0",
  "type": "language",
  "description": "English translations for the launcher and both simulation programs.",
  "author": "physics-simulator",
  "license": "MIT",
  "language": {
    "locale": "en",
    "name": "English",
    "files": ["lang/common.json", "lang/launcher.json", "lang/nbody-gravity.json", "lang/micro-particles.json"]
  }
}
```

### 示例：UI 插件（Aurora Theme）

```json
{
  "schema": "physics-simulator.plugin/1",
  "id": "aurora",
  "name": "Aurora Theme",
  "version": "1.0.0",
  "type": "ui",
  "description": "Purple-cyan aurora theme with a custom logo and card artwork.",
  "author": "physics-simulator",
  "license": "MIT",
  "ui": {
    "stylesheet": "ui/aurora.qss",
    "logo": "images/logo.png",
    "images_dir": "images"
  }
}
```

## 语言插件文件格式

`language.files` 中每个文件是一个 JSON 对象，键为程序内置的**简体中文原文**，值为对应语言的译文：

```json
{
  "启动": "Launch",
  "插件管理": "Plugin Manager",
  "N体万有引力系统模拟": "N-Body Gravity Simulator",
  "存档_%1": "save_%1"
}
```

- 键必须与程序中的原文完全一致（包括空格、换行与 `%1` 这类占位符）；
- 未提供的键回退到简体中文原文；
- 多个文件按 `files` 顺序合并，后出现的条目覆盖前面的同名条目；
- 也支持把键值对包在 `{ "strings": { ... } }` 中；
- 当前程序在构造界面与更新动态状态文本时调用同一翻译表；插件能翻译的范围取决于程序是否把文本交给翻译系统（主入口、两个 Qt 程序的静态界面与主要动态文本已接入）。

### 打包语言包示例

```json
{
  "schema": "physics-simulator.plugin/1",
  "id": "english",
  "name": "English",
  "version": "1.0.0",
  "type": "language",
  "language": {
    "locale": "en",
    "name": "English",
    "files": ["lang/en.json"]
  }
}
```

## UI 插件

UI 插件在基础主题**之后**追加自己的 QSS，因此只需写要覆盖的规则。可用的应用级样式表作用于主入口、两个 Qt 子程序及其对话框；控件选择器包括：

`QWidget`、`QLabel`、`QPushButton`、`QSlider`、`QCheckBox`、`QListWidget`、`QLineEdit`、`QComboBox`、`QMenu`、`QToolTip`、`QDialog` 等；
项目自定义的对象名有：`programCard`、`launchButton`、`launcherTitle`、`launcherSubtitle`、`programTitle`、`programSubtitle`、`programDesc`、`programStatus`、`footerInfo`、`dialogSectionTitle`、`dialogHint`、`pluginErrors`。

QSS 中的图片路径支持两种写法：

- 相对路径：`background-image: url(images/card-glow.png);` 会自动解析到插件根目录；
- 占位符：`$PLUGIN_DIR/images/logo.png`（或 `${PLUGIN_DIR}`）会替换为插件根目录。

`ui.logo` 会显示在主入口标题左侧，并作为应用窗口图标；未提供 logo 时主入口不显示 logo。

示例 `ui-aurora` 的 QSS 片段：

```css
QFrame#programCard {
    background-color:#12102c;
    background-image: url(images/card-glow.png);
    background-position: bottom right;
    background-repeat: no-repeat;
}
QPushButton#launchButton { background:#3a2c8a; border-color:#7c6cff; }
```

## 语言自动识别（内置行为）

语言选择默认为「自动（跟随系统）」，也可以在主入口的插件管理里固定为某个语言插件。自动模式使用 Qt 的 `QLocale::system()`（`uiLanguages()` 与 locale 名）；识别规则：

- `zh-CN`、`zh-SG`、`zh-Hans*` 等 → `zh-hans`（简体中文）；
- `zh-TW`、`zh-HK`、`zh-MO`、`zh-Hant*` 等 → `zh-hant`（繁體中文）；
- `en` 或任何 `en-*` → `english`；
- 其它语言（或无法识别）→ **回退 `english`**；
- 如果解析到的语言包不存在，再回退 `english`；若仍不存在，则使用程序内置的简体中文原文。

仓库自带三份语言包：`zh-hans`、`zh-hant`、`english`（见 `examples/language-*` 与 `dist/*.zip`）。界面语言在子程序下次启动时生效；主入口切换后即时刷新。

手动设置方式（Linux 路径）：`~/.config/physics-simulator/config.ini`

```ini
[plugins]
language=auto            # auto | zh-hans | zh-hant | english | 其它已安装语言插件 id
ui=aurora               # 空 = 基础主题；或 UI 插件 id
```

## 示例与打包

| 示例 | 类型 | 说明 |
|---|---|---|
| `examples/language-zh-hans` | language | 简体中文（`zh-hans`） |
| `examples/language-zh-hant` | language | 繁體中文（`zh-hant`） |
| `examples/language-en` | language | English（`english`） |
| `examples/ui-aurora` | ui | 紫青极光主题 + logo + 卡片背景图 |

重新打包：

```bash
bash plugins/package.sh
ls plugins/dist/
```

主入口操作：

```bash
./physics-simulator --plugins   # 打开插件管理窗口
./physics-simulator --list      # 命令行列出程序、已发现插件与当前语言/主题
./physics-simulator --plugin-dir # 打印用户插件目录
```

在插件管理窗口中：

- 「语言插件」列表第一项是「自动（系统语言）」，后面列出已安装语言包；选择后主入口立即切换；
- 「UI 插件」可选择基础主题或任意 UI 插件；
- 点击「导入插件 (.zip)...」会校验包、复制到用户插件目录并加载；
- 「重新扫描」会重新读取所有搜索目录；「打开插件目录」打开用户目录。

## 校验与排错

以下情况会在插件管理窗口的「加载错误」区域列出：

- zip 顶层缺少 `meta.json`，或不是合法 JSON 对象；
- `schema`、`id`、`type`、`version` 等必填字段不合规；
- 语言文件不在 `lang/`、不存在或不是 JSON 对象；
- UI 的 `stylesheet` 不在 `ui/`、`logo` 不在图片目录，或两者都没有；
- ZIP 损坏、CRC 失败、使用了不支持的压缩方式等。

主入口 `--list` 也会打印插件错误。

## 限制（当前版本）

- 仅支持 `language` 与 `ui` 两类插件；
- 一个插件包只有一个 `meta.json`，没有按子程序分别生效的逻辑（语言/UI 对所有 Qt 程序统一生效）；
- 目前 UI 插件通过追加 QSS 工作，不支持注入自定义 C++ 控件或程序逻辑；
- Web 版本不加载插件。
