# Physics Simulator · 物理仿真套件

> **AI 生成声明**：本仓库的全部代码、文档与构建脚本均由 AI 生成（开发过程使用了多款
> Agent，故不标出具体 Agent）；本人（whc-wang）仅提出需求、描述期望行为并做验收测试。
> 代码未经本人手写，质量与正确性以随附测试与实测数据为准。

一系列物理仿真软件。本仓库由原 NBody 仓库拆分而来：`main` 分支成为「N体万有引力系统模拟」，
`test` 分支成为「微观粒子模拟」；两者共用一个主入口、统一主题与插件系统。
原 NBody README 作为子章节收录在本文末尾（其 AI 声明统一移到本文开头）。
协议：[MIT](LICENSE)。

## 程序一览

| 名称 | 位置 / 可执行文件 | 来源 | 说明 |
|---|---|---|---|
| **N体万有引力系统模拟** | `programs/nbody-gravity/`；`programs/nbody-gravity/qt/nbody-gravity` | NBody `main` 分支 | Qt5 + OpenGL + CUDA 的 N 体引力沙盘；含 Web 版（WebGL2 + Rust/WASM）。预设：双星、八字三体、星团、星云、宇宙。 |
| **微观粒子模拟** | `programs/micro-particles/`；`programs/micro-particles/qt/micro-particles` | NBody `test` 分支 | Qt5 + OpenGL + CUDA；在 N 体模式外增加 3D 微观粒子物理模式（电荷、洛伦兹、强/弱作用、SU(2) 格点等）。Web 版沿用 NBody 的 Web 实现，仅含 N 体引力。 |
| **流体力学（粒子模拟）** | `programs/fluid-particles/`；`programs/fluid-particles/qt/fluid-particles-cpu` | 本仓库新增 | 2D PBF 粒子流体（溃坝 / 液滴 / 对撞水柱 / 波浪池预设），CUDA GPU + CPU AVX2+OpenMP 双引擎，Qt5 QPainter 连续液面渲染（不依赖 OpenGL），可调壁面弹性反弹，实时搅动与加料。 |
| **Desmos离线复刻版 (math-toolbox)** | `programs/math-toolbox/`；`programs/math-toolbox/qt/math-toolbox-cpu` | 本仓库新增 | Desmos 风格数学工具箱：LaTeX 表达式、隐式/不等式/参数/极坐标绘图、定积分/分布/矩阵/列表/统计/推论、滑杆与动作；CPU(AVX2+SLEEF) 与 CUDA 双引擎。 |
| **主入口 launcher** | 根目录 `physics-simulator` | 本仓库新增 | 统一启动四个子程序，管理语言与 UI 插件，显示构建状态与当前语言/主题。 |

两个原 NBody 子程序各自保留完整的原 README（功能、构建、存档格式、测试与性能记录等），见下文子章节；流体力学子程序见 [programs/fluid-particles/README.md](programs/fluid-particles/README.md)，数学工具箱见 [programs/math-toolbox/README.md](programs/math-toolbox/README.md)。

## 快速开始

依赖：Qt5 Widgets（`qtbase5-dev` 等）、`g++`、`pkg-config`、`zlib`；子程序另需 CUDA Toolkit
（`nvcc`）与 NVIDIA GPU，建议 Ampere 及以上。构建脚本会自动探测 `nvcc` 与 GPU 架构。

```bash
# 在仓库根目录: 构建主入口 + 四个 Qt 子程序
bash build.sh
./physics-simulator                 # 启动主入口
./physics-simulator --open nbody-gravity
./physics-simulator --open micro-particles
./physics-simulator --open fluid-particles
./physics-simulator --open math-toolbox

# 直接运行子程序（不经过主入口）
./programs/nbody-gravity/qt/nbody-gravity
./programs/micro-particles/qt/micro-particles --preset 5   # 微观粒子模式
./programs/nbody-gravity/qt/nbody-gravity-cpu             # CPU 引擎 (AVX2+OpenMP)
./programs/micro-particles/qt/micro-particles-cpu --threads auto
./programs/fluid-particles/qt/fluid-particles-cpu --preset 0   # 2D PBF 粒子流体 (CPU)
./programs/math-toolbox/qt/math-toolbox-cpu --preset 0         # Desmos离线复刻版 (CPU)
```

- 构建脚本会输出九个可执行文件：根目录的 `physics-simulator`、四个 GPU 引擎（`nbody-gravity` / `micro-particles` /
  `fluid-particles` / `math-toolbox`，CUDA）与四个 CPU 引擎（`nbody-gravity-cpu` / `micro-particles-cpu` /
  `fluid-particles-cpu` / `math-toolbox-cpu`，AVX2+FMA+OpenMP，不依赖 CUDA）。
- 可用 `NVCC=/path/to/nvcc ARCH=sm_89 bash build.sh` 覆盖自动探测。
- 只构建主入口：`cd launcher && bash build.sh`；只构建某个子程序：在该子程序的 `qt/` 目录执行 `bash build.sh`。
- 默认语言为「自动（跟随系统）」：简体/繁体中文与英文可自动识别，其它语言回退英文；见下文「语言」。
- 子程序的 Qt 版、Web 版构建命令与完整参数说明见各子章节 README。Web 版独立构建（不加载套件的 Qt 插件）。

回归测试（在各子程序 `qt/` 目录运行；原 NBody 测试脚本保留）：

```bash
(cd programs/nbody-gravity/qt && bash run_merge_tests.sh)
(cd programs/micro-particles/qt && bash run_merge_tests.sh)

# CPU 引擎复用同一组回归测试源码，用 g++ 编译即可：
cd programs/nbody-gravity/qt
g++ -O2 -mavx2 -mfma -fopenmp -std=c++17 -x c++ -I. test_merge.cu sim_cpu.cpp -o /tmp/test_merge_cpu && /tmp/test_merge_cpu
```

## Windows 构建 (MSVC)

Windows 使用 MSVC 工具链 + CMake 构建（`build.bat` 一键完成），产物布局与 Linux `build.sh` 一致。

依赖：

- Visual Studio 2019/2022/2026（安装「使用 C++ 的桌面开发」工作负载，含 x64 MSVC 工具集）；
- Qt 5.12+ 的 MSVC 64 位版本（例如 `C:\Qt\5.15.2\msvc2019_64`；`build.bat` 会自动探测，也可用 `QTDIR` 指定）；
- CUDA Toolkit（可选，仅 GPU 引擎需要；未安装或 `NO_GPU=1` 时自动跳过 GPU 引擎，只构建 CPU 引擎）；
- CMake 3.21+（Visual Studio 自带或独立安装均可）；
- zlib：优先 `find_package(ZLIB)`；未找到时由 CMake FetchContent 自动下载 zlib 1.3.1 源码构建
  （需要网络；离线环境可自行安装 zlib 并设置 `ZLIB_ROOT`，或 `-DPS_FETCH_ZLIB=OFF` 禁止自动下载）。

```bat
:: 在仓库根目录
build.bat                 :: 配置并构建 Release（主入口 + 3 个 GPU 引擎 + 3 个 CPU 引擎），并自动部署 Qt 运行时
build.bat --clean         :: 先删除 build/ 再重新构建
build.bat --no-deploy     :: 只构建，不调用 windeployqt（此时需把 %QTDIR%\bin 加入 PATH 才能运行）

:: 环境变量覆盖示例
set QTDIR=C:\Qt\5.15.2\msvc2019_64
set CUDA_PATH=C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v13.5
set ARCH=86
build.bat

:: 也可以直接用 CMake（在「x64 Native Tools Command Prompt for VS」中执行）
cmake -S . -B build -A x64 -DCMAKE_PREFIX_PATH=C:/Qt/5.15.2/msvc2019_64 -DCMAKE_CUDA_ARCHITECTURES=86
cmake --build build --config Release --parallel
```

内存安全加固与回归（默认关闭，不影响常规构建）：

- MSVC 默认启用 `/GS`、`/sdl`（Debug 追加 `/RTC1`），GCC/Clang 保留 `-fstack-protector-strong`、`-D_FORTIFY_SOURCE=2`；
- `-DPS_ENABLE_ASAN=ON` 开启 AddressSanitizer（MSVC 需把 `clang_rt.asan_dynamic-x86_64.dll` 所在目录加入 PATH）；GCC/Clang 另支持 `-DPS_ENABLE_UBSAN=ON`；
- `bash tools/safety/run_sanitizers.sh` 一键构建 ASan 目标并跑预设/实时输入/400 层深嵌套/畸形 LaTeX 边界回归；`PS_RUN_CUDA_SANITIZER=1` 时额外尝试 CUDA `compute-sanitizer --tool memcheck`；
- 解析器、序列化与排版共用深度上限 `mt::kMaxExprDepth = 96`，防止超深嵌套导致栈溢出；命令行数值解析统一走 `common/ps_safe.h`。

安全 Rust 模块：

- **WASM 物理核**（`programs/*/physics/src/lib.rs`）：全部 SoA 状态收进 `#[repr(C)] State`，算法函数均为安全 `&mut State` + 切片访问，`unsafe` 只保留在 WASM 导出边界（零拷贝指针与 `state()`）；`cargo test` 及 `node physics/test_wasm.mjs` 验证，数值与重构前逐位一致。
- **数学工具箱 LaTeX 预处理**（`programs/math-toolbox/rust/`）：safe Rust + `cxx` FFI 替换 `preprocessLatex` 的裸字符串切片；CMake 选项 `PS_USE_RUST_LATEX=ON`（默认，需 cargo；ASan 构建自动回退 C++），可执行文件无需额外运行时依赖。

- `build.bat` 支持的环境变量：`QTDIR`（Qt5 MSVC 路径）、`CUDA_PATH`（CUDA Toolkit）、`ARCH`（GPU 架构，默认用
  `nvidia-smi` 探测计算能力，失败回退 `86`）、`BUILD_TYPE`（默认 `Release`）、`NO_GPU=1` / `NO_CPU=1`（跳过对应引擎）、
  `NO_DEPLOY=1`（等同 `--no-deploy`）、`EXTRA_CMAKE_ARGS`（追加传给 CMake 的参数）。
- 构建产物（Windows 下带 `.exe`，目录与 Linux 一致）：
  - `physics-simulator.exe`（主入口）
  - `programs\nbody-gravity\qt\nbody-gravity.exe`、`nbody-gravity-cpu.exe`
  - `programs\micro-particles\qt\micro-particles.exe`、`micro-particles-cpu.exe`
  - `programs\fluid-particles\qt\fluid-particles.exe`、`fluid-particles-cpu.exe`
- 可执行文件为 Windows GUI 子系统：**默认不弹出终端窗口**（双击或从主入口启动均无黑框）。需要查看日志或命令行输出时加
  `--debug`：从终端启动会直接附加到当前终端，从资源管理器/快捷方式启动会新建一个调试终端窗口；主入口带 `--debug`
  启动时会把 `--debug` 传给由它启动的子程序。`--debug` 在非 Windows 平台无效果。
- `--help`、`--save`、`--stdout`、`--load-from -`、`--bench`、`--autotune` 等命令行用法与 Linux 一致：不加 `--debug`
  时重定向到文件/管道仍正常工作（例如 `nbody-gravity-cpu.exe --autotune > out.txt`、`--stdout` 存档管道），
  想在终端里直接看输出时加 `--debug`（例如 `physics-simulator.exe --debug --list`、`nbody-gravity.exe --debug --help`）。
- 运行时需要 Qt5 的 DLL（`Qt5Core.dll`、`Qt5Gui.dll`、`Qt5Widgets.dll` 及 `platforms\qwindows.dll` 等）：
  `build.bat` 默认会在构建后调用 `windeployqt`，把 Qt 运行时（含 `platforms\`、`styles\`、`vc_redist.x64.exe` 等）
  复制到主入口与各子程序 exe 旁，因此可直接双击或独立运行/分发；如不需要部署可加 `--no-deploy`（此时需把
  `%QTDIR%\bin` 加入 `PATH`）。若直接运行 exe 提示「找不到 Qt5Core.dll」等，执行一次 `build.bat`（或
  `build.bat --deploy`）即可补齐。GPU 引擎静态链接 CUDA 运行时，不依赖 `cudart64_*.dll`。
- Windows 适配点（均以 `#ifdef _WIN32` 隔离，Linux 行为不变）：
  - 进程号改用 `_getpid()`；子程序间切换用 `_execv()`（同样是以新映像覆盖当前进程的语义）；
  - `--load-from -` 的 stdin 读取改用 `PeekNamedPipe` 轮询（语义同 POSIX 的 `O_NONBLOCK + select`，超时仍为 5 秒）；
  - `--stdout` 输出存档前把 stdout 设为二进制模式，避免 Windows 文本模式的 CRLF 转换破坏二进制存档；
  - CPU 引擎用 `GlobalMemoryStatusEx` 估算可用物理内存（对应 Linux 的 `sysconf(_SC_AVPHYS_PAGES)`），
    `max_speed()` 的最大值归约改为 OpenMP 2.0 兼容写法以适配 MSVC `/openmp`；
  - 主入口定位子程序时自动追加 `.exe` 后缀，信任目录校验使用 Windows 路径语义（大小写不敏感、无 POSIX 权限位）；
  - 存档、读档、截图等文件路径使用 Unicode 安全 API（`_wfopen` / `MoveFileExW` / `_wremove`），支持中文等非 ASCII 路径；
    覆盖已有存档用 `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING)`（MSVC 的 `rename` 在目标已存在时会失败）；
  - 存档路径等界面路径使用 Qt 跨平台接口，配置文件与插件目录由 `QStandardPaths` 映射到 `%APPDATA%` / `%LOCALAPPDATA%`。
- 回归测试脚本（`run_merge_tests.sh` 等）仍为 Linux bash/g++ 脚本；Windows 下可用 `build.bat` 构建后通过
  `--autotune`、`--save/--load-from`、`--png` 等命令行做冒烟验证。

## 目录结构

```text
physics-simulator/
├── build.sh                  # 构建全部桌面程序 (Linux)
├── build.bat                 # 构建全部桌面程序 (Windows + MSVC)
├── CMakeLists.txt            # 跨平台 CMake 构建脚本 (Windows/MSVC 主用, Linux 亦可用)
├── physics-simulator         # 主入口可执行文件 (构建产物)
├── launcher/                 # 主入口源码 (Qt5 Widgets)
├── common/
│   ├── ps_common.h           # 统一主题/翻译/插件/程序定位接口
│   └── ps_common.cpp
├── programs/
│   ├── nbody-gravity/        # 来自 NBody main 分支 (Qt + Web)
│   ├── micro-particles/      # 来自 NBody test 分支 (Qt + Web)
│   └── fluid-particles/      # 2D PBF 粒子流体 (Qt 桌面 CPU 引擎)
├── plugins/
│   ├── README.md             # 插件规范 (meta.json 完整格式、示例、校验规则)
│   ├── package.sh
│   ├── examples/             # 语言/UI 插件示例源码
│   └── dist/                 # 打包好的示例插件 (.zip)
├── LICENSE                   # MIT
└── README.md
```

## 主入口

`launcher/` 是 Qt5 Widgets 程序，不需要 CUDA。它列出三个子程序卡片：

- 显示「已构建 / 未构建」状态；启动时用 `QProcess::startDetached` 打开子程序，主入口保持打开；
- 每张程序卡片可选**计算引擎**（`NVIDIA GPU` / `CPU (AVX2)`）、**并行线程数**（1..逻辑核心数）与**自动测试**按钮；
  设置立即写入 `config.ini` 的 `[<程序id>]` 分组（`engine` / `threads`），该程序下次启动沿用；
  所选引擎的可执行文件缺失时自动回退到另一个已构建的引擎；
- 「自动测试」按钮调用 CPU 引擎的 `--autotune`，在 10 万粒子的合成盘面场景上实测 1/2/4/.../全部核心（每档至少 5 次、累计约 300 ms）并选择最快线程数，
  把结果写入并行线程数并保存到 `config.ini`；启动 CPU 引擎时传入 `--threads N`；GPU 引擎不传线程参数；
- 自动在仓库布局中定位可执行文件（默认只信任主入口所在目录及其上级的 `programs/<id>/qt/` 布局；
  开发时可用 `PHYSICS_SIM_DEV_SEARCH=1` 追加当前目录搜索），
  `nbody-gravity` 也兼容旧名 `nbodyqt`，`micro-particles` 也兼容旧名 `nbodyqt-test`；
- 可用环境变量 `PHYSICS_SIM_GRAVITY_BIN` / `PHYSICS_SIM_MICRO_BIN`（GPU）与 `PHYSICS_SIM_GRAVITY_CPU_BIN` /
  `PHYSICS_SIM_MICRO_CPU_BIN`（CPU）分别指定两个引擎的子程序路径；
- `--list` 会分别列出 GPU / CPU 可执行文件路径和保存的引擎/线程偏好；`--open` 按保存的引擎偏好启动并传入线程参数；
- 标题区显示当前 UI 插件的 logo；底部显示语言（自动时显示「（自动）」）、主题、字体与插件数量；
- 「插件管理」窗口：选择语言（自动 / 各语言包）、选择 UI 主题、选择字体、导入 `.zip`、重新扫描、打开用户插件目录；
- 每个子程序面板还有「切换到另一程序」按钮（`execv` 替换当前进程；切换时不复用 `--preset`，其它命令行参数沿用）。

```bash
./physics-simulator                 # 图形主入口
./physics-simulator --plugins       # 直接打开插件管理窗口
./physics-simulator --list          # 命令行列出程序、插件、当前语言/主题/字体与系统检测结果
./physics-simulator --open nbody-gravity
./physics-simulator --open micro-particles
./physics-simulator --plugin-dir    # 打印用户插件目录
```

## 统一 UI

- 公共模块 `common/ps_common.cpp` 定义统一的深色主题与控件样式（按钮 / 滑块 / 复选框 / 下拉框 / 数字框 / 列表 /
  滚动条 / 分割条 / 菜单 / 对话框等），包含卡片与按钮渐变、强调色、圆角与悬停态；主入口与两个子程序在界面构建结尾调用 `ps::applyUnifiedUi()` 应用；
- 主入口卡片显示程序图标、技术标签与构建状态；子程序左侧控制面板有独立滚动区、分组标题、主按钮与数值标签；
- 基础主题采用语义化配色令牌（`text`、`accent`、`cardFrom` 等，完整列表见 [plugins/README.md](plugins/README.md)）；
  UI 插件可在 `meta.json` 的 `ui.colors` / `ui.gradients` 中覆盖任意颜色与渐变起止色，也可追加 QSS、logo 与图片；
- 字体在「跟随主题」（`auto`）下自动挑选已安装的现代无衬线界面字体：Windows 简体中文用 `Microsoft YaHei UI`、
  繁体中文用 `Microsoft JhengHei UI`、英文用 `Segoe UI`；macOS 用 `PingFang SC`；Linux 用 `Noto Sans CJK SC` /
  `Source Han Sans SC` / `WenQuanYi Micro Hei` 等；都没有时回退系统默认字体。UI 插件可用 `ui.font` 指定主题字体
  （未安装时自动回退默认界面字体）；也可在主入口「插件管理 → 字体」中切换为「系统默认」或任意已安装字体
  （主入口立即生效，子程序下次启动生效）；Windows 下同时启用高 DPI 缩放与高分图标，避免高分屏字体发虚；
- Web 版本沿用各自原 Web 样式，不使用 Qt 主题与插件（见各子章节）。

## 语言

随仓库提供三份语言包（源码在 `plugins/examples/`，已打包在 `plugins/dist/`）：

| 语言包 id | 名称 | 文件 |
|---|---|---|
| `zh-hans` | 简体中文 | `dist/zh-hans.zip` |
| `zh-hant` | 繁體中文 | `dist/zh-hant.zip` |
| `english` | English | `dist/english.zip` |

默认选中「自动（系统语言）」：使用 Qt 的系统 locale（`QLocale::system()`）。

- `zh-CN` / `zh-SG` / `zh-Hans*` → 简体中文；
- `zh-TW` / `zh-HK` / `zh-MO` / `zh-Hant*` → 繁體中文；
- `en` / `en-*` → English；
- 其它语言或无法识别 → **回退 English**；如果对应语言包缺失也会回退 English，
  英文包也不存在时使用程序内置的简体中文原文。

可以在主入口的「插件管理」里选择「自动」或固定某个语言（简体 / 繁体 / English 或后续安装的语言插件）。
主入口切换后立即生效；两个子程序在**下次启动**时使用当前设置。当前语言和是否自动显示在主入口底部。

配置文件（Linux）：`~/.config/physics-simulator/config.ini`（Windows：`%APPDATA%\physics-simulator\config.ini`）

```ini
[plugins]
language=auto          # auto | zh-hans | zh-hant | english | 其它语言插件 id
ui=aurora             # 空 = 使用基础主题；或 UI 插件 id
font=auto             # auto（跟随主题）/ system（系统默认）/ 字体族名
```

语言文本格式与插件规范见 [plugins/README.md](plugins/README.md)。

## 插件系统

目前只支持两类插件：**语言插件** (`type: language`) 与 **UI 插件** (`type: ui`)。插件是一个 `.zip`，
`meta.json` 必须位于 zip 顶层；图片与语言文件必须放在独立目录：

```text
my-plugin.zip
├── meta.json
├── lang/            # 语言插件的翻译文件 (JSON)
├── ui/              # UI 插件的 QSS 样式表
└── images/          # UI 插件的图片 (logo 等)
```

`meta.json` 通用字段：`schema`（固定 `physics-simulator.plugin/1`）、`id`、`name`、`version`、`type`（`language`/`ui`），
可选 `description`、`author`、`license`、`homepage`。语言插件使用 `language.locale`、`language.name`、`language.files`（都位于 `lang/`）；
UI 插件使用 `ui.stylesheet`（位于 `ui/`）、`ui.logo`、`ui.images_dir`（默认 `images`），
以及可选的 `ui.colors`（配色令牌）、`ui.gradients`（渐变起止色）、`ui.font` / `ui.fonts`（主题字体与推荐字体）。

- 插件目录：`plugins/dist`（随仓库示例）、`~/.local/share/physics-simulator/plugins`（用户目录）、
  以及 `PHYSICS_SIM_PLUGIN_DIR` 环境变量指定的目录（搜索优先级：环境变量 > 用户目录 > 内置）；
- 主入口「插件管理」中导入 `.zip` 后会复制到用户插件目录并加载；「重新扫描」可重新读取；
- 示例：`language-en`、`language-zh-hans`、`language-zh-hant`、`ui-aurora`（紫青配色、渐变与字体）；`bash plugins/package.sh` 重新打包；
- **完整 `meta.json` 规范、字段约束、语言 JSON 格式、QSS 图片路径、错误信息与限制见 [plugins/README.md](plugins/README.md)**。

## 子项目一：N体万有引力系统模拟

> 源码位置：`programs/nbody-gravity/`（原 NBody **main** 分支）。以下命令均在该目录下执行；
> 原 README 全文如下（标题层级已按本套件调整，AI 声明统一移至本文开头）。
> 文中提到的 test 分支 / 测试版现已拆分为独立子项目 [微观粒子模拟](#子项目二微观粒子模拟)。

用鼠标"发射"质点的 N 体引力模拟器。Qt CUDA 桌面版与 Web Rust/WASM 版是**两套独立实现**
（不是共享同一份物理代码，默认参数与简化程度有差异，详见「三端实现差异与限制」）：

| 前端 | 技术栈 | 状态 |
|---|---|---|
| **Qt 桌面版** (`qt/`) | Qt5 + OpenGL 3.3 + CUDA（Barnes-Hut 四叉树全 GPU 建树） | 最完整，实测 100k 粒子 164 FPS（RTX 3050） |
| **Web 版** (根目录) | WebGL2 + Rust→WASM（CPU Barnes-Hut，简化物理） | 星云 6000 粒子 ≈ 80 FPS |

可复现的物理长时基准：`qt/nbody_bench.cu`（与 Qt 每帧流程一致，不含渲染/上传；`nebula` 对齐预设3
eps=0.06/bound=50，`disk` 对齐 `--bench` 默认 eps=0.03/bound=30；见「性能要点」）。

### 功能

- **发射质点**：拖动瞄准（虚线为预测轨迹，拖得越远初速度越大）。Qt：右键拖动瞄准/发射，左键平移；
  Web：左键拖动瞄准/发射
- **批量星云**：按圆撒轻粒子（气体行为，绕团心缓旋）。Qt：Shift+左键（多团模式见界面）；Web：右键或 Shift+左键
- **星云 / 宇宙预设粒子数各自可调**：各有一个 1e3~引擎上限对数滑块（Qt 版），相互独立；
  上限按空闲显存自动估算（RTX 3050 6GB 实测 ≈1250 万），`--nebula` / `--universe` 支持 `5e6` 科学计数法写法
- **缩放视野**：Qt 0.001×~5000×；Web 0.1×~20×。渲染半径：Web 按屏幕空间钳制 2~25px；Qt 无屏幕半径上限
- **预设**：双星（稳定绕转）、八字三体（Chenciner–Montgomery 周期解）、星团（旋转盘）、星云（气体盘）、
  宇宙（均匀盘 + 位移场扰动 + 哈勃膨胀，膨胀中形成纤维/团块结构）
- **碰撞合并**：`dist < r_A+r_B` 判据，动量守恒合并；轻粒子默认不参与（气体行为），可开关
- **粒子密度 ρ**：碰撞与渲染半径 `r = k·∛(m/ρ)` 同式可调
- 引力常数 G、时间流速、拖尾长度、空间边界可调；自动限速防大位移穿透
- **存档/读档**：二进制 NBSV **v4** 格式：`魔数+版本+天数+bodyStride+metaSize+128B 物理参数块+每体记录`；
  存档**包含当前选中的物理/模拟参数**并在读档时恢复（同步 sim 与 GUI 控件）：
  引力 G、软化 eps、时间流速、空间边界、粒子密度 ρ、轻粒子合并、自动限速、质量滑块、
  星云/宇宙预设粒子数、预设编号、发射团参数（质量/密度/数量/多团）；test 版另含粒子物理模式、
  库仑/洛伦兹/强作用/弦张力/弱作用/截断、发射种类与核/反物质、SU(2) 格点 β/扫描数等。
  旧 **v1** 存档（12B 头 + n×20B，无参数块）仍可读，此时保留当前参数；
  界面"保存"弹框输入名称，写入 `~/saves/` 下的**新文件**（重名自动加 `-1/-2` 后缀），
  左侧"保存历史"列表持久化到 `~/saves/history.json`（重启后仍在，双击打开、右键重命名/移除）；
  存档日志与历史里的 `bytes` 取实际写出的字节数（v4 main：`148 + n×20`；v4 test：`148 + n×32`；v1：`12 + n×20`）；
  "导入"按钮可读任意 `.save`；
  命令行 `--save t` / `--loop-save t` / `--stdout` / `--load-from [file]`（缺省从 stdin，支持管道链）；
  `--no-window` 无窗口模式（不渲染/不碰 GL，由 16ms 定时器按墙钟直接推进物理再存档，不写保存历史）；
  `-h/--help/-?` 查看帮助

### 构建与运行

#### Qt 桌面版（推荐）

依赖：Qt5（`libqt5widgets5` / `qtbase5-dev`）、CUDA Toolkit、NVIDIA GPU（计算能力 ≥ 3.5，建议 Ampere+）。
CPU 引擎额外需要支持 AVX2/FMA 的 x86-64 CPU 与带 OpenMP 的 g++（不依赖 CUDA）。

```bash
cd qt
./build.sh          # 自动探测 nvcc 与 GPU 架构; 可用 NVCC=... ARCH=sm_89 覆盖
                    # 同时用 g++ 构建 CPU 引擎 nbody-gravity-cpu (AVX2+FMA+OpenMP)
./nbody-gravity           # GPU 引擎; 或 ./nbody-gravity --preset 3 --nebula 100000
./nbody-gravity-cpu       # CPU 引擎; --threads N 或 --threads auto 选择并行线程数
```

CPU 引擎优化挡位默认 `-O3 -mavx2 -mfma -fopenmp -funroll-loops`（可用 `CPU_FLAGS="..."` 覆盖）。
实测 `-Ofast` 与 `-fno-math-errno` 会改变 Barnes-Hut / 粒子物理结果的校验和（数值漂移），因此不采用；
默认挡位与 `-O2` 基线数值一致且最快。可用 `qt/cpu_bench.cpp`（`g++ -O3 -mavx2 -mfma -fopenmp -I. cpu_bench.cpp sim_cpu.cpp`）复现基准。

常用命令行参数：`--bench N 秒数`（基准模式）、`--nophys`（冻结物理只测渲染）、
`--light-merge`（轻粒子也合并）、`--rho F`（粒子密度）、`--nebula N`（星云粒子数）、`--universe N`（宇宙粒子数，与星云独立）、`--png 路径`（自截屏）。

存档示例（二进制可管道串联）：

```bash
./nbody-gravity --no-window --preset 3 --nebula 100000 --save 30        # 跑 30s 存档后退出 (~/saves/nbody.save)
./nbody-gravity --no-window --load-from ~/saves/nbody.save --save 5     # 读档续跑 5s 再存
./nbody-gravity --no-window --load-from a.save --stdout 2>/dev/null | \
  ./nbody-gravity --no-window --load-from --save 1                      # 管道转换/验证
./nbody-gravity --no-window --loop-save 10                              # 每 10s 自动存档到 ~/saves/
```

每次保存输出一行日志：`SAVE <路径> ok n=<天体数> days=<模拟天数> bytes=<字节>`（stderr）；
每次成功读档输出 `LOAD <来源> ok n=<天体数> days=<天数> params=restored|legacy-keep-current`。

**NBSV v4 存档布局（小端）**：
`"NBSV"` | `int32 ver=4` | `int32 days` | `int32 bodyStride` | `int32 metaSize=128` |
`PhysicsParams[128B]` | `n × bodyStride`：
- `PhysicsParams`（全部 4B 定长）：`float gravity, softening, timeScale, bound, rho, cloudMass, cloudDensity,
  pkE, pkB, pAlphaS, pSigma, pkW, prConf, prWeak, latticeBeta`；`int massSlider, preset, flags, cloudCount,
  nebulaN, universeN, particleN, fireSpecies, fireCount, fireRU, fireRD, fireRE, nucZ, nucN, nucQ,
  latticeSweeps, daysFrac (旧称 reserved)`；`flags` bit0..6 = 自动限速/轻粒子合并/多团/粒子模式/发射团/反物质/格点模式。
- **精确天数**：头部 `int32 days` 存最近整数天，`daysFrac` 存小数部分（微天，±500000 = ±0.5天）。
  读档 `exact = days + daysFrac*1e-6` 无损恢复小数（旧 v4 `daysFrac=0` 与 v1 仍按整数天）。
- main `bodyStride=20`：`(x,y,vx,vy,m)` float32；test `bodyStride=32`：含 3D/种类/色荷等。
- 读档校验 `bodyStride/metaSize`、参数合法性及天体长度，损坏/截断/未知版本直接拒绝；空天体存档仍写参数块
  （main 固定 148B）。`PhysicsParams` 在 `qt/sim.h` 定义，`sim::set_save_params()` / `loaded_params()` /
  `last_load_had_params()` 供应用层读写；main GUI 读档后由回调把值同步回滑块/复选/全局 P 与 `sim::set_rho/
  set_light_merge`，并抑制预设滑块的即时重建副作用（`g_restoringParams`）。

回归测试：`bash run_merge_tests.sh`（数值核对含质量/位置/速度/动量 + 端到端 + 旋转盘长期行为 +
存档物理参数元数据 v4/v1/损坏/小数天 + 轻合并开关区分断言 + ρ 网格容量切换 + 性能守恒断言；任何断言失败退出码非零）。
`run_merge_tests.sh` / `qt/build.sh` 均自动探测 nvcc/架构并支持 `NVCC=/path ARCH=sm_89` 覆盖。

#### 2026-12-19 审查修复（仅修真实缺陷，设计取舍保留并注明）

- **无窗口/ staging**：`--no-window` 不再依赖隐藏 QOpenGLWidget 的 `paintGL`，物理由主机定时器
  `GLView::advancePhysics()` 按墙钟推进（实测 `--save 1` 天数=1、状态演化）；staging 回退新增
  `sim::fetch_render_buffer()` 显式 D2H 交织，不再把主机指针传给写设备的 kernel；`paintGL` 在无窗口时直接返回。
- **预览轨迹**：`sim::preview()` / JS `preview()` 增加 eps 参数并传实际预设值（不再硬编码 0.03）；
  `g_treeValid` 在 `clear/add_bodies/remove_outside/load_state/merge` 后失效，暂停中加/删/读档后瞄准改用当前点集精确预览。
- **建树越界**：`k_make_link` 在写入 `nF/nC` 前检查 `baseL+nNodes` 容量，超限不写节点并置溢出标志；
  `bh_accel` 自动扩容节点数组（6N→9N 档，理论 D≤16 上界）并从头重建，扩容失败则降低树深重试；补测不再产生半成品内部节点。
- **轻合并网格**：实现 GPU 均匀网格（AABB/rmax 统计 → head/next 原子链 → 8 邻格 claim，10⁶ 桶上限回退），
  替换此前不可达的“虚构网格”说明与死 kernel；200k 轻粒子开关开 merge 6.3ms（原 O(N²) 不可用），
  质量守恒断言通过。轻合并关闭时的重天体分段路径仍为 O(nH²)（nH 通常很小）。
- **Web**：删除链接后 shader；FBO 重建清零；pointerId/pointercancel 校验；WebGL context lost/restored 处理；
  fetch 检查 HTTP 状态；预览 30ms 节流；移除缩放联动放大边界；Rust panic 改 `unreachable` trap；
  Rust `add_body` 去掉 0.01 质量钳制；修正 THETA2 注释（θ=1.0）；WASM 树分裂同象限多旧天体复用子节点
  （不再覆盖槽位产生孤儿）；`preview` 传 eps。
- **Qt 资源**：`releaseGL` 删除全部 program/VAO/VBO/FBO/texture/query；修正 `glGenQueries(4,&sFade.q)`
  写穿 `QSlot` 结构的问题；崩溃处理器仅用 async-signal-safe `write/_exit`；`--rho` 精确值不再被滑块量化覆盖；
  删除只写死变量 `g_fpsAccum/g_physAccum`。
- **测试/脚本/仓库**：`test_merge.cu` 逐体比较质量+坐标+速度并验动量；`test_light_merge.cu` 失守返回非零；
  `test_merge_perf.cu` 加数量/质量断言；移除 `gpu/` 过时 bench/结果/日志，基准改 `qt/nbody_bench.cu`；
  `render_matrix2.sh` 不再硬编码开发机路径。
- **保留的设计取舍**：BH θ=1 单极近似（公开误差）；墙钟步长非严格辛；
  Qt 星团/Web星团等默认值和 Rust 64 合并预算差异已如实文档化，未强行统一以免改变既有手感/性能。

#### 2026-12-19 补充核查与修复（第二轮报告）

逐条基于当前源码核查，只修改确认成立的问题：
- **轻合并网格容量（报告疑越界）**：未复现/不存在。`static d_head/capHead` 中 `capHead` 是已分配
  元素容量；`capHead < cells` 才重分配、否则旧缓冲必 ≥ 新 `cells`，且分配在 `cudaMemsetAsync`/
  `k_grid_link`/`k_merge_claim_grid` 之前。为防回归，`test_light_merge.cu` 新增 ρ=0.05→100→0.05→100
  序列（cells 跨数量级增长→复用→同尺寸不重分配）并校验质量/数量（`compute-sanitizer` 可复跑）。
- **`test_light_merge.cu` 断言无区分力**：属实已修。现在除质量守恒外，断言开关关 `n==6000`、
  开关开 `n < 0.8*6000` 且最大单体 > 开关关的 5 倍；并加入上述 ρ 网格容量回归。
- **`sim.h` 残留测试声明**：当前 main 并未声明 `set_particle_mode/particle_mode`（仅 `PHYS_FLAG_PARTICLEMODE`
  元数据兼容位与一处注释提到该名）；已将注释明确为“test 分支标志，main 无此模式”，避免误判可调用。
- **天数小数截断**：属实已修。`sim_set_days(double)` + `loaded_days()`；v4 用 `daysFrac`（原 reserved，
  微天）存小数、头 `days` 保持最近整数天；旧 v4/v1 `daysFrac=0` 兼容；GUI 读档 `g_simDays=loaded_days()`
  保留小数；`test_save_params` 覆盖 2.375 与 1.8 往返及非法 daysFrac 拒绝。
- **`nbody_bench.cu` eps 不一致**：属实已修。`nebula` 用 0.06（预设3），`disk`/`heavy` 用默认 0.03
  （对齐 `--bench` 默认 Params.eps）；README 同步说明。
- **`render_matrix2.sh` 静默空结果**：属实已修。加 `set -euo pipefail`、`nbody-gravity` 可执行检查、
  每次运行必须包含 `^BENCH` 否则非零退出，并确保锁 fd 退出清理。
- **README 引用已删除的 `gpu/build.sh`**：属实已修，改为当前仅 `run_merge_tests.sh`/`qt/build.sh` 自动探测。
- **Rust 9 条编译警告**：已清零（移除多余 `unsafe`、`RCNT` 下标写替代 `static_mut_refs` 迭代、
  删除 `accel_bh` 死赋值），根 `build.sh` 加 `-D warnings` 防回归；两套独立物理实现仍如实文档化，
  WASM 端有 `physics/test_wasm.mjs` 冒烟，不强行合并实现。

#### 2026-12-20 安全审计修复（22 文件审查报告核实）

- **WASM 四叉树越界写（中危，属实）**：`make_child` 原先无容量检查，内部节点下降两处调用点
  （`insert_body`）可在 `TN == NODE_CAP` 时写越界到 `NCX/NYC`。现在 `make_child` 内统一检查
  `TN >= NODE_CAP`，返回哨兵并置 `TREE_OVERFLOW`；建树中止，`step` 自动回退精确 O(N²) 直和，
  不产生越界且物理结果正确；所有调用点处理哨兵。用临时 `NODE_CAP=16` 强触发树满路径验证
  （200 体步进无 NaN、质量 200 守恒）。
- **存档加载内存耗尽（中危，属实）**：`load_state` 不再先分配 `n×(20/32)B + n×5×4B`；改为
  **固定 16k 体分块两趟读取**（先流式校验全部天体数值，再流式上传 GPU），峰值主机内存
  O(CHUNK) 与 n 无关；恶意稀疏文件（0 质量空洞/NaN/Inf/负质量/超范围）在首块即被拒绝，
  不覆盖当前状态。测试新增零/负/NaN/Inf 质量与 Inf/NaN 坐标拒绝。
- **`--load-from` stdin 无限缓冲（中危，属实）**：不再把 stdin 累积进 `std::vector`；分块直写
  临时文件，并限制总量 `148 + max_bodies×20 + 64` 字节，超限/IO 错/无数据均报错退出。
- **Web 部署加固**：`index.html` 增加最小权限 CSP（`script-src 'self' 'wasm-unsafe-eval'`，
  禁止内联脚本/外部连接/object）；移除内联调试脚本与 `window.__dbg`；顶层/加载错误界面仅显示
  通用提示，详细信息只写控制台。`build.sh` 同时生成 `wasm/nbody.wasm.sha384`，`main.js` 用
  SubtleCrypto 校验 SHA-384 后才实例化 wasm（localhost/HTTPS 安全上下文）；公网部署仍建议 HTTPS
  与响应头固定该清单/资源。
- **CLI 数值解析**：`--nebula/--universe` 先 `strtod` 校验有限与范围再 `llround`（杜绝 `lround`
  整数溢出 UB）；`--add` 校验 `[0,1e8]` 并分块生成、受引擎剩余容量钳制，不再一次性大分配
  `bad_alloc`。
- **历史路径**：`history.json` 读入与双击打开均校验路径位于 `~/saves/` 且为 `.save`（含符号链接
  canonical 检查），篡改的任意路径被忽略/拒绝。
- **空档与原子保存**：`load_state` 空档重置 `g_heavyCount=0`；`do_save` 改为同目录临时文件
  `fflush/fclose` 成功后 `rename` 原子替换，失败清理临时文件且不写历史。
- **非漏洞附注**：`physics/test_wasm.mjs` preview 参数错位已修正为 9 参数
  `(x,y,vx,vy,m,dt,steps,g,eps)` 并断言真实 10 步输出 11 个点；信号处理器保留为调试定位用。

#### Web 版

```bash
./build.sh                                # rustup + wasm32-unknown-unknown; 开启 -D warnings
node physics/test_wasm.mjs                # WASM 冒烟: 分裂/预览 eps/质量守恒/无 NaN
python3 -m http.server 8823 --bind 127.0.0.1
# 浏览器打开 http://127.0.0.1:8823/  (WASM 需 HTTP, 不能 file:// 直开)
```

#### 三端实现差异与限制（如实记录）

- **参数/预设**：Qt 星团 120 个重天体、直和阈值 N≤6000、默认边界 200（星云 50）；
  Web 星团 50 个重天体、直和阈值 64、默认边界 30（星云 8，且缩放不再联动放大边界）。
- **物理简化**：Web 版固定 ρ=1、仅重天体合并且每步最多 64 次、无轻合并/自动限速/自适应树深/存档；
  Qt CUDA 版含上述全部。两者都是半隐式欧拉，但步长由墙钟帧驱动，**不是严格辛积分**
  （bt 固定步长才是辛；墙钟 dt/限速/子步取整会引入能量漂移，自动限速下更明显）。
- **Barnes-Hut 精度**：两端均 θ=1.0、单极近似、无四极矩；公开误差量级 θ=1 时 RMS 3.8%、
  max 49.5%（均匀盘基准）。这是性能/精度取舍，未改成高阶展开。
- **Web 交互**：拖动瞄准预览会全遍历 480 步，已做 30ms 节流并且只在拖动时计算；WebGL 上下文丢失
  进入暂停并提示，恢复后重建资源。
- **Rust 后端**：`collide()` 只处理重天体且带 64 次合并预算（与 Qt 全量网格合并不一致），
  不能期待同初值两前端逐体一致。

#### 可复现基准

```bash
nvcc -O3 -std=c++17 -arch=sm_86 -I qt qt/nbody_bench.cu qt/sim.cu -o qt/nbody_bench
qt/nbody_bench 3000000 200 nebula      # 3M 星云 200 帧: avg/late20 ms/帧
```
（`gpu/` 下旧独立管线基准与一次性 RTX 3050 日志已删除——它们测的是重构前内核，结果无法复现。）

### 架构

```
qt/sim.cu        CUDA 物理: 直和 (N≤6000) / GPU Barnes-Hut (Morton 排序 + CUB 基数排序建树,
                 节点容量守卫+自动扩容重建), 轻合并均匀网格 claim, 双精度累加器, 质量守恒
qt/main.cpp      Qt5 + OpenGL 3.3 渲染: CUDA-GL 互操作零拷贝, 实例化点精灵, ping-pong FBO 拖尾
qt/nbody_bench.cu 可复现长时物理基准 (与 Qt 帧流程一致, 无渲染)
physics/lib.rs   Rust no_std 物理引擎 → WASM (Web 版简化内核, 半隐式欧拉)
main.js          WebGL2 渲染 + 交互 (Web 版)
```

#### 性能要点（Qt 版实测，RTX 3050，2026-12-19 第二轮优化后）

星云预设（全轻粒子、总质量 280、旋转气体盘）长时演化，物理+自动限速（不含渲染/上传），
每"帧"=1/60s 模拟时间、2 子步；avg=全程均值，late20%=最后 20% 帧均值（反映结构形成后期）：

| 粒子数 | 演化帧数 | avg ms/帧 | late20% ms/帧 | 等效 FPS |
|---|---|---|---|---|
| 1k | 1200 | 0.20 | 0.17 | 4989 |
| 10k | 1200 | 0.92 | 1.13 | 1082 |
| 50k | 900 | 1.77 | 3.10 | 565 |
| 100k | 600 | 2.12 | 2.40 | 472 |
| 200k | 400 | 3.46 | 3.79 | 288 |
| 500k | 300 | 7.52 | 8.24 | 133 |
| 1M | 200 | 13.69 | 14.66 | 73 |
| 2M | 100 | 26.84 | 27.48 | 37 |
| 3M | 200 | 41.16 | 43.31 | 24 |
| 5M | 40 | 70.25 | 67.29 | 14 |
| 10M | 20 | 142.57 | 140.39 | 7.0 |

相对最初基线（同样的长时帧数，10k~10M）：平均 1.9×~6.2× 提速；后期（late20%）最高 7.0×
（100k 16.85→2.40ms）。相对第一轮优化（a5e1771）：1M 1.76×、2M 1.86×、3M 1.95×、
5M 1.91×、10M 1.91×。瓶颈在物理侧（占 90%+）；纯渲染可达 560+ FPS。光晕四边形随粒子数
自动降档（quad 8→4）。

#### 算法缺陷分析与 2026-12-19 优化

**发现并修复的正确性缺陷**

- `k_direct`（N ≤ 6000 直和）末块部分线程提前 `return` 后又进入 `__syncthreads()`，且共享
  tile 中退出线程负责的槽位从未填充 → 读到 NaN/残留，随机把整批天体清空（N 非 256 倍数时）。
  改为全体线程参与 barrier、仅用 `active` 控制读写。

**算力 / 带宽瓶颈（nsys 实测，100k / 1M 星云）**

- 优化前 100k：BH 建树占 kernel 时间 ~50%+（每层 9 个 kernel + 3 次全局扫描 + 每层 2 次 D2H
  同步，共 108 次 launch/步）；`k_bh_accel` 仅 ~14%。典型大 kernel（`k_scatter`、`k_starts`、
  `k_make_link`）在 1M 时已达 ~100–150 GB/s，接近 RTX 3050 带宽上限（~168 GB/s），属于
  O(N·D) 多趟显存流量受限；小 N 则受 launch/同步延迟限制。
- 合并流水每子步前后各调用一次 `merge()`；星云/宇宙等全轻粒子场景开关关闭时 `g_heavyCount<2`，
  改动前仍执行 7~10 个 kernel + D2H 同步（含 40B/体清零与整表拷贝），纯浪费。
- 合并写回、`remove_outside` 对每个天体一次全局 `atomicAdd` 竞争；已改为块内 CUB `BlockScan`
  前缀 + 每块一次原子预留。
- 长时演化后期性能悬崖：浅树（如 50k 用 depth=8）在结构形成后最深层 multi-leaf 聚集大量
  粒子，逐体精确两两求和使单帧退化 ~5×；提高最浅树深至 10 后消除。

**内核融合与访存优化（同一树深下保持结果一致，已用排序逐体比对验证 0 误差）**

- `pack_aos + morton + iota` → 单 kernel `k_pack_morton`；`gather + init0 + root + levInfo[0]`
  → 单 kernel `k_gather_init`（去掉每步一次 H2D 拷贝）。
- `k_flags_compact` 不再随机读 `starts`：用相邻 key 前缀相等判多体组，并把父节点号预写入
  `rank[i]`；`k_scatter` 退化为纯流式拷贝，去掉逐元素随机查表。删除 kernel 内调试 `printf`。
- `k_merge_writeback` / `k_remove_outside` 全局原子改块级前缀扫描；重天体数由设备端
  `k_count_heavy` 维护，`merge()` 在无重天体时 O(1) 跳过。
- `k_aggregate` 按层节点数动态网格；自适应树深改为 `10 起步，每 4× 粒子数 +1`（≤1M→10，
  ≤4M→11，≤16M→12，上限 16；`NBHDEPTH` 可覆盖）。

#### 长时演化掉速定位：3M 前期 ~60ms/step → 后期 500+ms/step（2026-12-19 修复）

**复现与量化（星云 3M，RTX 3050，`/tmp/probe3m` 单帧=1/60s 模拟、按限速 1~2 子步）**

- 旧固定树深规则给 3M → `D=11`。前期（f=0~300）`~0.00082` 的 16bit 均匀网格单元、叶子很小：
  建树 26.5ms + 加速 8.5ms/step，整帧 77~84ms（约 40ms/step）。
- f=600（simT≈9.3s）：逃逸晕粒子把 AABB 从 `ext=1.74` 撑到 `25.5`（rootHalf 14），均匀网格
  单元同步放大 **33×**（`ext/2^11=0.0125`）；同时引力坍缩使中心出现致密核：
  3M 中 2.1M 体在 `r<1`、23.2 万体在 `r<0.5`（局部 0.01 邻域中位 400+ 颗）。最深 multi-leaf
  `leafMax=5998`，`Σk²=2.7e9`，加速段已涨到 15.1ms。
- f=1182（simT≈17.0s，首次触发探测慢帧）：`rootHalf=31`、`ext=56.4`（单元 0.0275，初始 33×），
  `leafMax=24,739`，`Σk²=1.27e10`，单步 build 32.5ms + accel 168ms，整帧 296→341ms。
- 继续演化到 simT≈22.4（`ext=77`，存档 `/tmp/late3m_d12.save`）时用旧 `D=11` 回放：
  `leafMax=40,819`、`Σk²=2.17e10`，`k_bh_accel` 单步 **2281ms**、整步 **2320ms**（较前期慢
  ~56×）——与用户观察到的后期 500+ms/step 及持续恶化一致。

**根因（三层叠加，不是带宽峰值而是算法复杂度失控）**

1. 根包围盒取全体粒子 AABB：少量被甩到 `±50` 边界的晕粒子把 `ext` 从 1.7 推到 56~100；
   16bit Morton 均匀网格在固定 D 下所有单元一起变粗（D=11 时单元=ext/2048）。
2. 引力不稳定性长时形成致密核（2M 体挤进 r<1），浅层最深处出现 2 万~4 万体/单元的 multi-leaf。
3. `k_bh_accel` 对 multi-leaf 用逐体精确两两循环 `O(Σk²)`，且无叶节点 MAC：不仅叶内体，
   附近到达该叶的体也会遍历全叶成员。`Σk²=2.17e10` 次 float4 读取+rsqrt/FMA，约 350GB
   缓存访问量；跨过缓存/并行阈值后单步从几十 ms 爆到 2.3s，建树仅 37ms，占比 <2%。
   旁证：抽样 8192 体检查 BH 精度，θ=1 下更深树 RMS 误差 2.0%~3.2%，与仓库既有 θ=1
   基准（均匀盘 3.80% RMS，max 49.5%）同量级——瓶颈确实来自性能悬崖而非精度设置。

**优化：按最深叶子规模自适应加深树（`qt/sim.cu`）**

- 新增 `k_leaf_max`：每步尾随扫描 `nC[0..hostNodes)`（每节点 8B），块内归约 max 后一次
  `atomicMax`；结果异步 D2H 到 pinned 内存。下一步建树 level-1 的既有 `cudaStreamSynchronize`
  顺带等待，无额外阻塞同步。
- 若上一步 `leafMax > 2048`，按 `ceil(log4(leafMax/2048))` 加深当前/后续树深（2D 四叉树每层
  叶子约 /4），上限 16（16bit/轴 Morton 用满）；`hostNodes >= maxNodes/2` 时不再加深防溢出。
  树深只增不减，跨过阈值才改变；建树循环在 level-1 同步后即可用新 D 继续本步更深层。
- 早/中期 `leafMax` 很小，树深维持基线；`NBHADAPT=0` 可关闭自适应，`NBHDEPTH=n` 固定深度
  （并自动关闭自适应）。`shutdown()` 释放 pinned/设备统计缓冲。

**结果**

| 场景 | 旧固定 D=11 | 自适应树深 |
|---|---|---|
| 3M 初始 60 帧均值 | 72.7ms/帧 | 72.9ms/帧（开销 <0.3%） |
| 3M 初始→2500 帧（simT 34.3s，约 4.1min） | 首次慢帧后持续数百 ms→逐步 >2s/step | 全程无任何帧 >150ms；L11→12@f400→13@f700→14@f1200；后期 2 子步帧 110~118ms（55~59ms/step，子步=1 时 59.5ms/帧） |
| 晚态 `ext=77` 存档单步 | 2320ms（`leafMax=40819`） | 1 步滞后后 D=14：49~51ms（约 **46×**） |

- 小/中规模无额外开销（配对实测 100k 600 帧 3.01 vs 2.94ms/帧；10k 1.13 vs 1.09ms/帧；
  1M 600 帧 26.45 vs 26.29ms/帧；2M 300 帧 51.26 vs 51.13ms/帧；10M 100 帧 266.8ms/帧）。
- 质量/正确性：`qt/run_merge_tests.sh` 全部通过；`nbody-gravity --no-window --preset 3 --nebula
  3000000 --save 1` 正常（v4 存档 bytes=60,000,148 = 148+3M×20；旧版为 60,000,012）；自适应仅在
  `leafMax>2048` 时触发，常规场景树深不变。

#### 各部分理论下界 vs 实际表现（3M 星云，RTX 3050，2026-12-19 第二轮）

理论峰值取 RTX 3050 6GB 显存带宽 **168 GB/s**（实测可达成 ~150GB/s：`k_pack_morton` 89%、
`k_integrate` 90%）。下表为 3M 星云初始 `D=11`、单物理步（2 子步/帧）的 nsys kernel 时间与
最小必要流量/工作量下界（流量下界 = 必需读写的全局字节 ÷168GB/s；随机访问按 32B sector 估）：

| 部分 | 关键 kernel | 每步必要流量/工作量（估） | 下界 ms | 实测 ms | 达成率 / 限制 |
|---|---|---|---|---|---|
| 包围盒 | `k_bbox` | 读 x,y 24MB | 0.143 | 0.185 | 77%，近带宽极限 |
| Morton/打包 | `k_pack_morton` | 读 36MB + 写 aos/keys/order 72MB =108MB | 0.643 | 0.718 | 89%，近带宽极限 |
| 基数排序 | CUB RadixSort | 4 sweep + histogram ≈200MB | 1.19 | 1.89 | 63%，CUB 固定 4 趟（D≤12 也需 4 趟；不冒自适应加深后序失效风险） |
| 重排 gather | `k_gather_init` | order 12MB + aos 随机 16B≈96MB + 写 sb/idx 60MB ≈168MB | 1.00 | 2.63 | 38%，随机 16B gather 延迟受限（改成 radix 携带 16B payload 会使排序流量 4 趟×20B 更慢） |
| 分组计数 | `k_count_groups` | 读 keys Σm·4B ≈120MB | 0.71 | 1.02 | 70%，warp ballot+popc 替代 CUB BlockScan |
| 层前哨扫描 | `k_block_off`×2/层 | 20 个小 launch（≤48KB scan） | launch 受限 | 0.25 | 已接近固定 launch 下界 |
| 单趟建层+压缩 | `k_build_level` | 读 keys/idx 8B + 写下一层 keys/idx/par 12B，≈20B×29M≈580MB | 3.45 | 4.16 | 83%，**已近带宽极限**；融合取代旧 4 趟 |
| 建节点/链接 | `k_make_link` | 写节点 24B×2.76M=66MB + 读 starts/par/idx/sb | ~1.0 | 1.35 | 75%，叶节点 sb 访问偏随机 |
| 自底向上聚合 | `k_aggregate` | 节点质量/质心读写 ≈50MB | 0.30 | 0.46 | 65% |
| 树遍历 | `k_bh_accel` | 55 节点/体=165M 次访问；输出 float2 随机写 96MB+order 12MB，逻辑节点数据 4.0GB（依赖 L1/L2 命中） | 纯输出 0.64 | 4.30 | 100% 数据依赖/分支发散 + 随机写延迟；去掉 1GB/步 local stack 后较旧版 6.33ms 降 32% |
| 自适应当前叶 | `k_leaf_max` | 扫节点 nC 22MB | 0.13 | ~0.2 | warp max 归约 + 满 grid |
| 积分 | `k_integrate` | x,y,vx,vy 读+写 32B + acc 8B=120MB | 0.714 | 0.795 | 90%，近带宽极限 |
| 自动限速(每帧) | `k_frame_stats`+`k_hist_speed_rel`+`k_grid_flow` | 两遍 4 数组扫描 ≈96MB | 0.57 | 0.73/帧 | 78%，单遍已 93%/94% 带宽；grid_flow 采样 131k 粒子 |
| 越界移除(每帧) | `k_remove_outside` | 读 5 数组 60MB + 写 5 数组 60MB=120MB | 0.714 | 0.80/帧 | 88%，近带宽极限 |
| 主机同步/launch 间隙 | — | 每步 10 层 stream sync + ~70 次 kernel launch | 延迟受限 | ~1.9/步 (~9%) | 下一阶段可做 persistent 建树/CUDA Graph；本轮保留逐层同步以支持自适应/防溢出 |

**结论**：建树/压缩（≈83-90% 带宽）、积分/限速/移除（≈80-94%）已接近 roofline；
仍显著高于理想下界的只有 **随机 gather（38%）**、**基数排序固定趟数（63%）** 与
**树遍历（缓存/发散受限）**；剩余 ~9% 为逐层主机同步/launch 间延迟。

#### 本轮优化（a5e1771 → 当前，物理结果逐体一致）

1. **去 `k_unscatter` + 交错加速度直写**：加速度改 `float2 dA`（替换 `dAX/dAY` 与
   `dAXs/dAYs`），`k_bh_accel` 直接按 `orderS` 写原序 `float2`（8B 随机写只占 1 个 32B
   sector），删除独立 `k_unscatter` 与中间缓冲；`k_direct`/`k_integrate` 同步改为 float2。
   `k_bh_accel + unscatter`：3.11+5.38=8.49ms → **4.30ms/步**（含遍历本身优化）。
2. **建树流水线重构**：
   - 删除冗余 `k_flags_alive`：被压缩的活跃元素父节点必为内部节点（节点数实测不变），
     节点号直接 `baseL+g`、`k_make_link` 去掉 `gAlive/gRankL/boffB` 查表。
   - `k_starts + k_flags_compact + k_scatter` 融合为 `k_build_level`：一次读 keys(+邻域)/idx，
     双 `block_excl_bits`（warp ballot+popc，一次 `__syncthreads`，替代 CUB BlockScan）求
     组头/活跃前缀，块间用 `k_count_groups + k_block_off` 两趟；一趟写出 `starts` 并散射
     下一层 keys/idx/par。每层旧 6~7 个 kernel/4 趟读写 → 2 kernel/1~2 趟。
   - 删除 `keysA[0]` 拷贝、`parA[0]` 初始化（L=1 父节点固定 0）与未用缓冲
     （rank/rankL/rankL2/gAlive/gRank/boffB/d_nAlive 等）。
   - 建树单步关键路径：旧 flags_head+starts+flags_alive+flags_compact+scatter+make_link
     ≈17.3ms → 新 count+build+make+block_off ≈6.8ms。
3. **遍历栈与调度**：
   - 原 `int st[64]` 每线程 256B local stack：3M 每步 40 push+55 visit/体 ≈1GB 本地栈读写。
     改共享内存栈 `sst[32][SBLK]`（步长 256，无 bank 冲突，D11 max 深 17、D14/D16 28）+ 极
     少数 >32 层用 `ov[64]` 溢出回退（总深度上限 ≤48），正确性保持。
   - 子节点最高优先级直接下探（少一次 push/pop，访问顺序不变）；遍历 grid 取消 160 块上限
     （用满 n/256 块，随机写/读延迟隐藏更好）；`k_make_link` grid 限 512 块 grid-stride；
     `k_leaf_max` 改 warp max + 满 grid。
4. **未采用（实测负收益，均回退）**：
   - 单趟 decoupled lookback 替代 count+block_off：11k blocks 的 lookback 自旋/屏障使
     3M 20 帧 46.3→54.4ms（慢约 8ms/帧），回退两趟。
   - 32B AoS 节点结构（合并 nF/nC）：遍历 sector 减少但建树写合并变差，3M 40.7→44.7ms、1M 变慢，
     回退 SoA。

**第二轮结果**

| 指标 | 第一轮（a5e1771） | 本轮 | 提升 |
|---|---|---|---|
| 3M 20 帧起始均值 | 74.5 ms/帧 | 40.9 ms/帧 | 1.82× |
| 3M 2500 帧（simT 34.3s）采样均值 | 101.1 ms/帧 | 54.9 ms/帧 | 1.84× |
| 3M 2500 帧后期 10 采样均值 | 109.9 ms/帧（max117.8） | 57.9 ms/帧（max62.0） | 1.90× |
| 3M 长时单步 | ~55ms/step（早期~40ms/step） | 早期~21ms/step，后期~29ms/step | ~1.9× |
| 1M 600 帧 | 26.1 ms/帧 | 15.6 ms/帧 | 1.67× |
| 10M 20 帧 | 272.4 ms/帧 | 142.6 ms/帧 | 1.91× |

- 3M 2500 帧全程仍无 >150ms 帧；深度切换 L11→12@f400→13@f600→14@f1200。
- 正确性：100k 5 步优化前后逐体坐标/速度 `max abs diff = 0`（bit-identical）；
  `qt/run_merge_tests.sh` 全部通过；`qt/build.sh` + 3M 无窗口存档 `bytes=60,000,148`（v4）正常。

#### 踩坑记录（摘自开发过程）

1. `preserveDrawingBuffer:true` + 大量加法混合实例会挂死 GPU 合成器 → 改 ping-pong FBO
2. 画布 `alpha:true` 的 premultiplied 合成使加法辉光变黑框 → `alpha:false`
3. 合并必须分两趟：链式吞并（A吞B、B吞C）若单趟处理会丢质量（实测 300→200）
4. `cudaMemset` 按字节填充对 int 数组是 0x01010101，`atomicCAS` 会失效 → 用 kernel 填充
5. 紧凑写回必须双缓冲：原地写会覆盖其它线程尚未读取的槽位
6. 冷旋转盘天然存在引力不稳定性（Jeans 碎裂），观察到的级联合并多数是真实物理
7. 长时演化 BH 掉速不能只靠固定树深：逃逸晕把 AABB 撑大 + 中心坍缩同时压缩网格分辨率，
   必须按实际最深叶子规模自适应加深（3M 案例 `leafMax` 从 10 → 4 万，旧 D=11 单步 2.3s；
   自适应 D14 回到 ~50ms）
8. CUDA 里动态下标的 `int st[64]` 会落到 local memory（每线程 256B）；3M 遍历每步
   40 push/55 visit/体 ≈1GB 本地栈访存，改共享内存栈（+极少数溢出回退）后遍历 -25%~-35%
9. 实测负收益要果断回退：11k blocks 上的 decoupled lookback 比两次 warp scan 慢（自旋/同步）；
   32B AoS 节点遍历 sector 更省但建树写合并损失更大（早/中规模变慢）

### 许可证

[MIT](LICENSE) © 2026 whc-wang

## 子项目二：微观粒子模拟

> 源码位置：`programs/micro-particles/`（原 NBody **test** 分支）。以下命令均在该目录下执行；
> 原 README 内容如下（含本程序补充的「微观粒子物理模式」说明；AI 声明统一移至本文开头）。
> 文中提到的 main 分支 / 主分支现已拆分为独立子项目 [N体万有引力系统模拟](#子项目一n体万有引力系统模拟)。

用鼠标"发射"质点的 N 体引力模拟器。Qt CUDA 桌面版与 Web Rust/WASM 版是**两套独立实现**
（不是共享同一份物理代码，默认参数与简化程度有差异，详见「三端实现差异与限制」）：

| 前端 | 技术栈 | 状态 |
|---|---|---|
| **Qt 桌面版** (`qt/`) | Qt5 + OpenGL 3.3 + CUDA（Barnes-Hut 四叉树全 GPU 建树） | 最完整，实测 100k 粒子 164 FPS（RTX 3050） |
| **Web 版** (根目录) | WebGL2 + Rust→WASM（CPU Barnes-Hut，简化物理） | 星云 6000 粒子 ≈ 80 FPS |

可复现的物理长时基准：`qt/nbody_bench.cu`（与 Qt 每帧流程一致，不含渲染/上传；`nebula` 对齐预设3
eps=0.06/bound=50，`disk` 对齐 `--bench` 默认 eps=0.03/bound=30；见「性能要点」）。

### 功能

- **发射质点**：拖动瞄准（虚线为预测轨迹，拖得越远初速度越大）。Qt：右键拖动瞄准/发射，左键平移；
  Web：左键拖动瞄准/发射
- **批量星云**：按圆撒轻粒子（气体行为，绕团心缓旋）。Qt：Shift+左键（多团模式见界面）；Web：右键或 Shift+左键
- **星云 / 宇宙预设粒子数各自可调**：各有一个 1e3~引擎上限对数滑块（Qt 版），相互独立；
  上限按空闲显存自动估算（RTX 3050 6GB 实测 ≈1250 万），`--nebula` / `--universe` 支持 `5e6` 科学计数法写法
- **缩放视野**：Qt 0.001×~5000×；Web 0.1×~20×。渲染半径：Web 按屏幕空间钳制 2~25px；Qt 无屏幕半径上限
- **预设**：双星（稳定绕转）、八字三体（Chenciner–Montgomery 周期解）、星团（旋转盘）、星云（气体盘）、
  宇宙（均匀盘 + 位移场扰动 + 哈勃膨胀，膨胀中形成纤维/团块结构）
- **碰撞合并**：`dist < r_A+r_B` 判据，动量守恒合并；轻粒子默认不参与（气体行为），可开关
- **粒子密度 ρ**：碰撞与渲染半径 `r = k·∛(m/ρ)` 同式可调
- 引力常数 G、时间流速、拖尾长度、空间边界可调；自动限速防大位移穿透
- **存档/读档**：二进制 NBSV **v4** 格式：`魔数+版本+天数+bodyStride+metaSize+128B 物理参数块+每体记录`；
  存档**包含当前选中的物理/模拟参数**并在读档时恢复（同步 sim 与 GUI 控件）：
  引力 G、软化 eps、时间流速、空间边界、粒子密度 ρ、轻粒子合并、自动限速、质量滑块、
  星云/宇宙预设粒子数、预设编号、发射团参数（质量/密度/数量/多团）；test 版另含粒子物理模式、
  库仑/洛伦兹/强作用/弦张力/弱作用/截断、发射种类与核/反物质、SU(2) 格点 β/扫描数等。
  旧 **v1** 存档（12B 头 + n×20B，无参数块）仍可读，此时保留当前参数；
  界面"保存"弹框输入名称，写入 `~/saves/` 下的**新文件**（重名自动加 `-1/-2` 后缀），
  左侧"保存历史"列表持久化到 `~/saves/history.json`（重启后仍在，双击打开、右键重命名/移除）；
  存档日志与历史里的 `bytes` 取实际写出的字节数（v4 main：`148 + n×20`；v4 test：`148 + n×32`；v1：`12 + n×20`）；
  "导入"按钮可读任意 `.save`；
  命令行 `--save t` / `--loop-save t` / `--stdout` / `--load-from [file]`（缺省从 stdin，支持管道链）；
  `--no-window` 无窗口模式（不渲染/不碰 GL，由 16ms 定时器按墙钟直接推进物理再存档，不写保存历史）；
  `-h/--help/-?` 查看帮助

### 微观粒子物理模式（本程序特有）

- 选择「粒子」预设（`--preset 5`）进入**微观粒子物理模式**：小规模直和、**3D** 视图，
  与 N 体引力模式（Barnes-Hut 四叉树）共用同一个程序，可在界面中切换。
- **粒子种类**：上/下夸克（带 R/G/B 色荷）、电子、正电子、光子、胶子、中微子、反夸克等；
  界面可选择发射种类，或按 u/d/e 比例发射粒子团。
- **核/离子放置**：按质子数 Z、中子数 N、电荷 Q 生成原子核（每个核子按 uud / udd 展开为夸克），
  支持反物质；可一键重置为粒子预设。
- **相互作用**（均可调）：库仑、洛伦兹（磁场）、强作用 Cornell 势（库仑项 + 弦张力、截断）、弱作用。
- **SU(2) 格点规范场**：三维格点（L=12）上采用 Wilson 作用量 + Metropolis 更新，可设置每帧扫描次数、
  格点 β；可选择显示格点规范场。
- **3D 视图**：左键拖动旋转视角，WASD 平移，空格/Ctrl 升降，`[` `]` 调整放置平面，右键拖动发射。
- **存档**：NBSV v4 `bodyStride=32`，在 N 体存档格式基础上保存 3D 坐标/速度、粒子种类、色荷及粒子物理参数。
- **限制**：粒子物理模式为小规模直和（不建树、不合并），适合验证性/交互演示；
  Web 版沿用 NBody 的 Web 实现，仅包含 N 体引力沙盘，不含本微观粒子模式。

### 构建与运行

#### Qt 桌面版（推荐）

依赖：Qt5（`libqt5widgets5` / `qtbase5-dev`）、CUDA Toolkit、NVIDIA GPU（计算能力 ≥ 3.5，建议 Ampere+）。

```bash
cd qt
./build.sh          # 自动探测 nvcc 与 GPU 架构; 可用 NVCC=... ARCH=sm_89 覆盖
                    # 同时用 g++ 构建 CPU 引擎 micro-particles-cpu
./micro-particles           # GPU 引擎; 或 ./micro-particles --preset 3 --nebula 100000
./micro-particles-cpu --threads auto   # CPU 引擎; 粒子物理模式下上限 8192 体
```

CPU 引擎使用与 GPU 引擎相同的物理参数与存档格式，2D 引力在 N > 6000 时同样切换 Barnes-Hut；
3D 粒子物理模式为标量 O(N²)，因此粒子模式存档上限为 8192 体（超出会被读档拒绝）。
CPU 引擎的并行线程由 `--threads N|auto` 选择，默认使用全部逻辑核心。

常用命令行参数：`--bench N 秒数`（基准模式）、`--nophys`（冻结物理只测渲染）、
`--light-merge`（轻粒子也合并）、`--rho F`（粒子密度）、`--nebula N`（星云粒子数）、`--universe N`（宇宙粒子数，与星云独立）、`--png 路径`（自截屏）。

存档示例（二进制可管道串联）：

```bash
./micro-particles --no-window --preset 3 --nebula 100000 --save 30        # 跑 30s 存档后退出 (~/saves/nbody.save)
./micro-particles --no-window --load-from ~/saves/nbody.save --save 5     # 读档续跑 5s 再存
./micro-particles --no-window --load-from a.save --stdout 2>/dev/null | \
  ./micro-particles --no-window --load-from --save 1                      # 管道转换/验证
./micro-particles --no-window --loop-save 10                              # 每 10s 自动存档到 ~/saves/
```

每次保存输出一行日志：`SAVE <路径> ok n=<天体数> days=<模拟天数> bytes=<字节>`（stderr）；
每次成功读档输出 `LOAD <来源> ok n=<天体数> days=<天数> params=restored|legacy-keep-current`。

**NBSV v4 存档布局（小端）**：
`"NBSV"` | `int32 ver=4` | `int32 days` | `int32 bodyStride` | `int32 metaSize=128` |
`PhysicsParams[128B]` | `n × bodyStride`：
- `PhysicsParams`（全部 4B 定长）：`float gravity, softening, timeScale, bound, rho, cloudMass, cloudDensity,
  pkE, pkB, pAlphaS, pSigma, pkW, prConf, prWeak, latticeBeta`；`int massSlider, preset, flags, cloudCount,
  nebulaN, universeN, particleN, fireSpecies, fireCount, fireRU, fireRD, fireRE, nucZ, nucN, nucQ,
  latticeSweeps, daysFrac (旧称 reserved)`；`flags` bit0..6 = 自动限速/轻粒子合并/多团/粒子模式/发射团/反物质/格点模式。
- **精确天数**：头部 `int32 days` 存最近整数天，`daysFrac` 存小数部分（微天，±500000 = ±0.5天）。
  读档 `exact = days + daysFrac*1e-6` 无损恢复小数（旧 v4 `daysFrac=0` 与 v1 仍按整数天）。
- main `bodyStride=20`：`(x,y,vx,vy,m)` float32；test `bodyStride=32`：含 3D/种类/色荷等。
- 读档校验 `bodyStride/metaSize`、参数合法性及天体长度，损坏/截断/未知版本直接拒绝；空天体存档仍写参数块
  （main 固定 148B）。`PhysicsParams` 在 `qt/sim.h` 定义，`sim::set_save_params()` / `loaded_params()` /
  `last_load_had_params()` 供应用层读写；main GUI 读档后由回调把值同步回滑块/复选/全局 P 与 `sim::set_rho/
  set_light_merge`，并抑制预设滑块的即时重建副作用（`g_restoringParams`）。test 版读档后同步粒子数 /
  库仑 / 强作用 / 弦张力 / 洛伦兹 / 弱作用滑块、发射种类与团参数、核放置（Z/N/Q/反物质）、格点 β /
  扫描数与显示开关，以及 `sim::set_particle_mode/set_particle_params`；旧 v1~v3 仍可读（保留当前参数）。

回归测试：`bash run_merge_tests.sh`（数值核对含质量/位置/速度/动量 + 端到端 + 旋转盘长期行为 +
存档物理参数元数据 v4/v1/损坏/小数天 + 轻合并开关区分断言 + ρ 网格容量切换 + 性能守恒断言；任何断言失败退出码非零）。
`run_merge_tests.sh` / `qt/build.sh` 均自动探测 nvcc/架构并支持 `NVCC=/path ARCH=sm_89` 覆盖；
`qt/build_test.sh` 为兼容入口，等价于直接运行 `./build.sh`。

#### 2026-12-19 审查修复（仅修真实缺陷，设计取舍保留并注明）

- **无窗口/ staging**：`--no-window` 不再依赖隐藏 QOpenGLWidget 的 `paintGL`，物理由主机定时器
  `GLView::advancePhysics()` 按墙钟推进（实测 `--save 1` 天数=1、状态演化）；staging 回退新增
  `sim::fetch_render_buffer()` 显式 D2H 交织，不再把主机指针传给写设备的 kernel；`paintGL` 在无窗口时直接返回。
- **预览轨迹**：`sim::preview()` / JS `preview()` 增加 eps 参数并传实际预设值（不再硬编码 0.03）；
  `g_treeValid` 在 `clear/add_bodies/remove_outside/load_state/merge` 后失效，暂停中加/删/读档后瞄准改用当前点集精确预览。
- **建树越界**：`k_make_link` 在写入 `nF/nC` 前检查 `baseL+nNodes` 容量，超限不写节点并置溢出标志；
  `bh_accel` 自动扩容节点数组（6N→9N 档，理论 D≤16 上界）并从头重建，扩容失败则降低树深重试；补测不再产生半成品内部节点。
- **轻合并网格**：实现 GPU 均匀网格（AABB/rmax 统计 → head/next 原子链 → 8 邻格 claim，10⁶ 桶上限回退），
  替换此前不可达的“虚构网格”说明与死 kernel；200k 轻粒子开关开 merge 6.3ms（原 O(N²) 不可用），
  质量守恒断言通过。轻合并关闭时的重天体分段路径仍为 O(nH²)（nH 通常很小）。
- **Web**：删除链接后 shader；FBO 重建清零；pointerId/pointercancel 校验；WebGL context lost/restored 处理；
  fetch 检查 HTTP 状态；预览 30ms 节流；移除缩放联动放大边界；Rust panic 改 `unreachable` trap；
  Rust `add_body` 去掉 0.01 质量钳制；修正 THETA2 注释（θ=1.0）；WASM 树分裂同象限多旧天体复用子节点
  （不再覆盖槽位产生孤儿）；`preview` 传 eps。
- **Qt 资源**：`releaseGL` 删除全部 program/VAO/VBO/FBO/texture/query；修正 `glGenQueries(4,&sFade.q)`
  写穿 `QSlot` 结构的问题；崩溃处理器仅用 async-signal-safe `write/_exit`；`--rho` 精确值不再被滑块量化覆盖；
  删除只写死变量 `g_fpsAccum/g_physAccum`。
- **测试/脚本/仓库**：`test_merge.cu` 逐体比较质量+坐标+速度并验动量；`test_light_merge.cu` 失守返回非零；
  `test_merge_perf.cu` 加数量/质量断言；移除 `gpu/` 过时 bench/结果/日志，基准改 `qt/nbody_bench.cu`；
  `render_matrix2.sh` 不再硬编码开发机路径。
- **保留的设计取舍**：BH θ=1 单极近似（公开误差）；墙钟步长非严格辛；
  Qt 星团/Web星团等默认值和 Rust 64 合并预算差异已如实文档化，未强行统一以免改变既有手感/性能。

#### 2026-12-19 补充核查与修复（第二轮报告）

逐条基于当前源码核查，只修改确认成立的问题：
- **轻合并网格容量（报告疑越界）**：未复现/不存在。`static d_head/capHead` 中 `capHead` 是已分配
  元素容量；`capHead < cells` 才重分配、否则旧缓冲必 ≥ 新 `cells`，且分配在 `cudaMemsetAsync`/
  `k_grid_link`/`k_merge_claim_grid` 之前。为防回归，`test_light_merge.cu` 新增 ρ=0.05→100→0.05→100
  序列（cells 跨数量级增长→复用→同尺寸不重分配）并校验质量/数量（`compute-sanitizer` 可复跑）。
- **`test_light_merge.cu` 断言无区分力**：属实已修。现在除质量守恒外，断言开关关 `n==6000`、
  开关开 `n < 0.8*6000` 且最大单体 > 开关关的 5 倍；并加入上述 ρ 网格容量回归。
- **`sim.h` 残留测试声明**：当前 main 并未声明 `set_particle_mode/particle_mode`（仅 `PHYS_FLAG_PARTICLEMODE`
  元数据兼容位与一处注释提到该名）；已将注释明确为“test 分支标志，main 无此模式”，避免误判可调用。
- **天数小数截断**：属实已修。`sim_set_days(double)` + `loaded_days()`；v4 用 `daysFrac`（原 reserved，
  微天）存小数、头 `days` 保持最近整数天；旧 v4/v1 `daysFrac=0` 兼容；GUI 读档 `g_simDays=loaded_days()`
  保留小数；`test_save_params` 覆盖 2.375 与 1.8 往返及非法 daysFrac 拒绝。
- **`nbody_bench.cu` eps 不一致**：属实已修。`nebula` 用 0.06（预设3），`disk`/`heavy` 用默认 0.03
  （对齐 `--bench` 默认 Params.eps）；README 同步说明。
- **`render_matrix2.sh` 静默空结果**：属实已修。加 `set -euo pipefail`、`micro-particles` 可执行检查、
  每次运行必须包含 `^BENCH` 否则非零退出，并确保锁 fd 退出清理。
- **README 引用已删除的 `gpu/build.sh`**：属实已修，改为当前仅 `run_merge_tests.sh`/`qt/build.sh` 自动探测。
- **Rust 9 条编译警告**：已清零（移除多余 `unsafe`、`RCNT` 下标写替代 `static_mut_refs` 迭代、
  删除 `accel_bh` 死赋值），根 `build.sh` 加 `-D warnings` 防回归；两套独立物理实现仍如实文档化，
  WASM 端有 `physics/test_wasm.mjs` 冒烟，不强行合并实现。

#### 2026-12-20 安全审计修复（22 文件审查报告核实）

- **WASM 四叉树越界写（中危，属实）**：`make_child` 原先无容量检查，内部节点下降两处调用点
  （`insert_body`）可在 `TN == NODE_CAP` 时写越界到 `NCX/NYC`。现在 `make_child` 内统一检查
  `TN >= NODE_CAP`，返回哨兵并置 `TREE_OVERFLOW`；建树中止，`step` 自动回退精确 O(N²) 直和，
  不产生越界且物理结果正确；所有调用点处理哨兵。用临时 `NODE_CAP=16` 强触发树满路径验证
  （200 体步进无 NaN、质量 200 守恒）。
- **存档加载内存耗尽（中危，属实）**：`load_state` 不再先分配 `n×(20/32)B + n×5×4B`；改为
  **固定 16k 体分块两趟读取**（先流式校验全部天体数值，再流式上传 GPU），峰值主机内存
  O(CHUNK) 与 n 无关；恶意稀疏文件（0 质量空洞/NaN/Inf/负质量/超范围）在首块即被拒绝，
  不覆盖当前状态。测试新增零/负/NaN/Inf 质量与 Inf/NaN 坐标拒绝。
- **`--load-from` stdin 无限缓冲（中危，属实）**：不再把 stdin 累积进 `std::vector`；分块直写
  临时文件，并限制总量 `148 + max_bodies×20 + 64` 字节，超限/IO 错/无数据均报错退出。
- **Web 部署加固**：`index.html` 增加最小权限 CSP（`script-src 'self' 'wasm-unsafe-eval'`，
  禁止内联脚本/外部连接/object）；移除内联调试脚本与 `window.__dbg`；顶层/加载错误界面仅显示
  通用提示，详细信息只写控制台。`build.sh` 同时生成 `wasm/nbody.wasm.sha384`，`main.js` 用
  SubtleCrypto 校验 SHA-384 后才实例化 wasm（localhost/HTTPS 安全上下文）；公网部署仍建议 HTTPS
  与响应头固定该清单/资源。
- **CLI 数值解析**：`--nebula/--universe` 先 `strtod` 校验有限与范围再 `llround`（杜绝 `lround`
  整数溢出 UB）；`--add` 校验 `[0,1e8]` 并分块生成、受引擎剩余容量钳制，不再一次性大分配
  `bad_alloc`。
- **历史路径**：`history.json` 读入与双击打开均校验路径位于 `~/saves/` 且为 `.save`（含符号链接
  canonical 检查），篡改的任意路径被忽略/拒绝。
- **空档与原子保存**：`load_state` 空档重置 `g_heavyCount=0`；`do_save` 改为同目录临时文件
  `fflush/fclose` 成功后 `rename` 原子替换，失败清理临时文件且不写历史。
- **非漏洞附注**：`physics/test_wasm.mjs` preview 参数错位已修正为 9 参数
  `(x,y,vx,vy,m,dt,steps,g,eps)` 并断言真实 10 步输出 11 个点；信号处理器保留为调试定位用。

#### Web 版

```bash
./build.sh                                # rustup + wasm32-unknown-unknown; 开启 -D warnings
node physics/test_wasm.mjs                # WASM 冒烟: 分裂/预览 eps/质量守恒/无 NaN
python3 -m http.server 8823 --bind 127.0.0.1
# 浏览器打开 http://127.0.0.1:8823/  (WASM 需 HTTP, 不能 file:// 直开)
```

#### 三端实现差异与限制（如实记录）

- **参数/预设**：Qt 星团 120 个重天体、直和阈值 N≤6000、默认边界 200（星云 50）；
  Web 星团 50 个重天体、直和阈值 64、默认边界 30（星云 8，且缩放不再联动放大边界）。
- **物理简化**：Web 版固定 ρ=1、仅重天体合并且每步最多 64 次、无轻合并/自动限速/自适应树深/存档；
  Qt CUDA 版含上述全部。两者都是半隐式欧拉，但步长由墙钟帧驱动，**不是严格辛积分**
  （bt 固定步长才是辛；墙钟 dt/限速/子步取整会引入能量漂移，自动限速下更明显）。
- **Barnes-Hut 精度**：两端均 θ=1.0、单极近似、无四极矩；公开误差量级 θ=1 时 RMS 3.8%、
  max 49.5%（均匀盘基准）。这是性能/精度取舍，未改成高阶展开。
- **Web 交互**：拖动瞄准预览会全遍历 480 步，已做 30ms 节流并且只在拖动时计算；WebGL 上下文丢失
  进入暂停并提示，恢复后重建资源。
- **Rust 后端**：`collide()` 只处理重天体且带 64 次合并预算（与 Qt 全量网格合并不一致），
  不能期待同初值两前端逐体一致。

#### 可复现基准

```bash
nvcc -O3 -std=c++17 -arch=sm_86 -I qt qt/nbody_bench.cu qt/sim.cu -o qt/nbody_bench
qt/nbody_bench 3000000 200 nebula      # 3M 星云 200 帧: avg/late20 ms/帧
```
（`gpu/` 下旧独立管线基准与一次性 RTX 3050 日志已删除——它们测的是重构前内核，结果无法复现。）

### 架构

```
qt/sim.cu        CUDA 物理: 直和 (N≤6000) / GPU Barnes-Hut (Morton 排序 + CUB 基数排序建树,
                 节点容量守卫+自动扩容重建), 轻合并均匀网格 claim, 双精度累加器, 质量守恒
qt/main.cpp      Qt5 + OpenGL 3.3 渲染: CUDA-GL 互操作零拷贝, 实例化点精灵, ping-pong FBO 拖尾
qt/nbody_bench.cu 可复现长时物理基准 (与 Qt 帧流程一致, 无渲染)
physics/lib.rs   Rust no_std 物理引擎 → WASM (Web 版简化内核, 半隐式欧拉)
main.js          WebGL2 渲染 + 交互 (Web 版)
```

#### 性能要点（Qt 版实测，RTX 3050，2026-12-19 第二轮优化后）

星云预设（全轻粒子、总质量 280、旋转气体盘）长时演化，物理+自动限速（不含渲染/上传），
每"帧"=1/60s 模拟时间、2 子步；avg=全程均值，late20%=最后 20% 帧均值（反映结构形成后期）：

| 粒子数 | 演化帧数 | avg ms/帧 | late20% ms/帧 | 等效 FPS |
|---|---|---|---|---|
| 1k | 1200 | 0.20 | 0.17 | 4989 |
| 10k | 1200 | 0.92 | 1.13 | 1082 |
| 50k | 900 | 1.77 | 3.10 | 565 |
| 100k | 600 | 2.12 | 2.40 | 472 |
| 200k | 400 | 3.46 | 3.79 | 288 |
| 500k | 300 | 7.52 | 8.24 | 133 |
| 1M | 200 | 13.69 | 14.66 | 73 |
| 2M | 100 | 26.84 | 27.48 | 37 |
| 3M | 200 | 41.16 | 43.31 | 24 |
| 5M | 40 | 70.25 | 67.29 | 14 |
| 10M | 20 | 142.57 | 140.39 | 7.0 |

相对最初基线（同样的长时帧数，10k~10M）：平均 1.9×~6.2× 提速；后期（late20%）最高 7.0×
（100k 16.85→2.40ms）。相对第一轮优化（a5e1771）：1M 1.76×、2M 1.86×、3M 1.95×、
5M 1.91×、10M 1.91×。瓶颈在物理侧（占 90%+）；纯渲染可达 560+ FPS。光晕四边形随粒子数
自动降档（quad 8→4）。

#### 算法缺陷分析与 2026-12-19 优化

**发现并修复的正确性缺陷**

- `k_direct`（N ≤ 6000 直和）末块部分线程提前 `return` 后又进入 `__syncthreads()`，且共享
  tile 中退出线程负责的槽位从未填充 → 读到 NaN/残留，随机把整批天体清空（N 非 256 倍数时）。
  改为全体线程参与 barrier、仅用 `active` 控制读写。

**算力 / 带宽瓶颈（nsys 实测，100k / 1M 星云）**

- 优化前 100k：BH 建树占 kernel 时间 ~50%+（每层 9 个 kernel + 3 次全局扫描 + 每层 2 次 D2H
  同步，共 108 次 launch/步）；`k_bh_accel` 仅 ~14%。典型大 kernel（`k_scatter`、`k_starts`、
  `k_make_link`）在 1M 时已达 ~100–150 GB/s，接近 RTX 3050 带宽上限（~168 GB/s），属于
  O(N·D) 多趟显存流量受限；小 N 则受 launch/同步延迟限制。
- 合并流水每子步前后各调用一次 `merge()`；星云/宇宙等全轻粒子场景开关关闭时 `g_heavyCount<2`，
  改动前仍执行 7~10 个 kernel + D2H 同步（含 40B/体清零与整表拷贝），纯浪费。
- 合并写回、`remove_outside` 对每个天体一次全局 `atomicAdd` 竞争；已改为块内 CUB `BlockScan`
  前缀 + 每块一次原子预留。
- 长时演化后期性能悬崖：浅树（如 50k 用 depth=8）在结构形成后最深层 multi-leaf 聚集大量
  粒子，逐体精确两两求和使单帧退化 ~5×；提高最浅树深至 10 后消除。

**内核融合与访存优化（同一树深下保持结果一致，已用排序逐体比对验证 0 误差）**

- `pack_aos + morton + iota` → 单 kernel `k_pack_morton`；`gather + init0 + root + levInfo[0]`
  → 单 kernel `k_gather_init`（去掉每步一次 H2D 拷贝）。
- `k_flags_compact` 不再随机读 `starts`：用相邻 key 前缀相等判多体组，并把父节点号预写入
  `rank[i]`；`k_scatter` 退化为纯流式拷贝，去掉逐元素随机查表。删除 kernel 内调试 `printf`。
- `k_merge_writeback` / `k_remove_outside` 全局原子改块级前缀扫描；重天体数由设备端
  `k_count_heavy` 维护，`merge()` 在无重天体时 O(1) 跳过。
- `k_aggregate` 按层节点数动态网格；自适应树深改为 `10 起步，每 4× 粒子数 +1`（≤1M→10，
  ≤4M→11，≤16M→12，上限 16；`NBHDEPTH` 可覆盖）。

#### 长时演化掉速定位：3M 前期 ~60ms/step → 后期 500+ms/step（2026-12-19 修复）

**复现与量化（星云 3M，RTX 3050，`/tmp/probe3m` 单帧=1/60s 模拟、按限速 1~2 子步）**

- 旧固定树深规则给 3M → `D=11`。前期（f=0~300）`~0.00082` 的 16bit 均匀网格单元、叶子很小：
  建树 26.5ms + 加速 8.5ms/step，整帧 77~84ms（约 40ms/step）。
- f=600（simT≈9.3s）：逃逸晕粒子把 AABB 从 `ext=1.74` 撑到 `25.5`（rootHalf 14），均匀网格
  单元同步放大 **33×**（`ext/2^11=0.0125`）；同时引力坍缩使中心出现致密核：
  3M 中 2.1M 体在 `r<1`、23.2 万体在 `r<0.5`（局部 0.01 邻域中位 400+ 颗）。最深 multi-leaf
  `leafMax=5998`，`Σk²=2.7e9`，加速段已涨到 15.1ms。
- f=1182（simT≈17.0s，首次触发探测慢帧）：`rootHalf=31`、`ext=56.4`（单元 0.0275，初始 33×），
  `leafMax=24,739`，`Σk²=1.27e10`，单步 build 32.5ms + accel 168ms，整帧 296→341ms。
- 继续演化到 simT≈22.4（`ext=77`，存档 `/tmp/late3m_d12.save`）时用旧 `D=11` 回放：
  `leafMax=40,819`、`Σk²=2.17e10`，`k_bh_accel` 单步 **2281ms**、整步 **2320ms**（较前期慢
  ~56×）——与用户观察到的后期 500+ms/step 及持续恶化一致。

**根因（三层叠加，不是带宽峰值而是算法复杂度失控）**

1. 根包围盒取全体粒子 AABB：少量被甩到 `±50` 边界的晕粒子把 `ext` 从 1.7 推到 56~100；
   16bit Morton 均匀网格在固定 D 下所有单元一起变粗（D=11 时单元=ext/2048）。
2. 引力不稳定性长时形成致密核（2M 体挤进 r<1），浅层最深处出现 2 万~4 万体/单元的 multi-leaf。
3. `k_bh_accel` 对 multi-leaf 用逐体精确两两循环 `O(Σk²)`，且无叶节点 MAC：不仅叶内体，
   附近到达该叶的体也会遍历全叶成员。`Σk²=2.17e10` 次 float4 读取+rsqrt/FMA，约 350GB
   缓存访问量；跨过缓存/并行阈值后单步从几十 ms 爆到 2.3s，建树仅 37ms，占比 <2%。
   旁证：抽样 8192 体检查 BH 精度，θ=1 下更深树 RMS 误差 2.0%~3.2%，与仓库既有 θ=1
   基准（均匀盘 3.80% RMS，max 49.5%）同量级——瓶颈确实来自性能悬崖而非精度设置。

**优化：按最深叶子规模自适应加深树（`qt/sim.cu`）**

- 新增 `k_leaf_max`：每步尾随扫描 `nC[0..hostNodes)`（每节点 8B），块内归约 max 后一次
  `atomicMax`；结果异步 D2H 到 pinned 内存。下一步建树 level-1 的既有 `cudaStreamSynchronize`
  顺带等待，无额外阻塞同步。
- 若上一步 `leafMax > 2048`，按 `ceil(log4(leafMax/2048))` 加深当前/后续树深（2D 四叉树每层
  叶子约 /4），上限 16（16bit/轴 Morton 用满）；`hostNodes >= maxNodes/2` 时不再加深防溢出。
  树深只增不减，跨过阈值才改变；建树循环在 level-1 同步后即可用新 D 继续本步更深层。
- 早/中期 `leafMax` 很小，树深维持基线；`NBHADAPT=0` 可关闭自适应，`NBHDEPTH=n` 固定深度
  （并自动关闭自适应）。`shutdown()` 释放 pinned/设备统计缓冲。

**结果**

| 场景 | 旧固定 D=11 | 自适应树深 |
|---|---|---|
| 3M 初始 60 帧均值 | 72.7ms/帧 | 72.9ms/帧（开销 <0.3%） |
| 3M 初始→2500 帧（simT 34.3s，约 4.1min） | 首次慢帧后持续数百 ms→逐步 >2s/step | 全程无任何帧 >150ms；L11→12@f400→13@f700→14@f1200；后期 2 子步帧 110~118ms（55~59ms/step，子步=1 时 59.5ms/帧） |
| 晚态 `ext=77` 存档单步 | 2320ms（`leafMax=40819`） | 1 步滞后后 D=14：49~51ms（约 **46×**） |

- 小/中规模无额外开销（配对实测 100k 600 帧 3.01 vs 2.94ms/帧；10k 1.13 vs 1.09ms/帧；
  1M 600 帧 26.45 vs 26.29ms/帧；2M 300 帧 51.26 vs 51.13ms/帧；10M 100 帧 266.8ms/帧）。
- 质量/正确性：`qt/run_merge_tests.sh` 全部通过；`micro-particles --no-window --preset 3 --nebula
  3000000 --save 1` 正常（v4 存档 bytes=60,000,148 = 148+3M×20；旧版为 60,000,012）；自适应仅在
  `leafMax>2048` 时触发，常规场景树深不变。

#### 各部分理论下界 vs 实际表现（3M 星云，RTX 3050，2026-12-19 第二轮）

理论峰值取 RTX 3050 6GB 显存带宽 **168 GB/s**（实测可达成 ~150GB/s：`k_pack_morton` 89%、
`k_integrate` 90%）。下表为 3M 星云初始 `D=11`、单物理步（2 子步/帧）的 nsys kernel 时间与
最小必要流量/工作量下界（流量下界 = 必需读写的全局字节 ÷168GB/s；随机访问按 32B sector 估）：

| 部分 | 关键 kernel | 每步必要流量/工作量（估） | 下界 ms | 实测 ms | 达成率 / 限制 |
|---|---|---|---|---|---|
| 包围盒 | `k_bbox` | 读 x,y 24MB | 0.143 | 0.185 | 77%，近带宽极限 |
| Morton/打包 | `k_pack_morton` | 读 36MB + 写 aos/keys/order 72MB =108MB | 0.643 | 0.718 | 89%，近带宽极限 |
| 基数排序 | CUB RadixSort | 4 sweep + histogram ≈200MB | 1.19 | 1.89 | 63%，CUB 固定 4 趟（D≤12 也需 4 趟；不冒自适应加深后序失效风险） |
| 重排 gather | `k_gather_init` | order 12MB + aos 随机 16B≈96MB + 写 sb/idx 60MB ≈168MB | 1.00 | 2.63 | 38%，随机 16B gather 延迟受限（改成 radix 携带 16B payload 会使排序流量 4 趟×20B 更慢） |
| 分组计数 | `k_count_groups` | 读 keys Σm·4B ≈120MB | 0.71 | 1.02 | 70%，warp ballot+popc 替代 CUB BlockScan |
| 层前哨扫描 | `k_block_off`×2/层 | 20 个小 launch（≤48KB scan） | launch 受限 | 0.25 | 已接近固定 launch 下界 |
| 单趟建层+压缩 | `k_build_level` | 读 keys/idx 8B + 写下一层 keys/idx/par 12B，≈20B×29M≈580MB | 3.45 | 4.16 | 83%，**已近带宽极限**；融合取代旧 4 趟 |
| 建节点/链接 | `k_make_link` | 写节点 24B×2.76M=66MB + 读 starts/par/idx/sb | ~1.0 | 1.35 | 75%，叶节点 sb 访问偏随机 |
| 自底向上聚合 | `k_aggregate` | 节点质量/质心读写 ≈50MB | 0.30 | 0.46 | 65% |
| 树遍历 | `k_bh_accel` | 55 节点/体=165M 次访问；输出 float2 随机写 96MB+order 12MB，逻辑节点数据 4.0GB（依赖 L1/L2 命中） | 纯输出 0.64 | 4.30 | 100% 数据依赖/分支发散 + 随机写延迟；去掉 1GB/步 local stack 后较旧版 6.33ms 降 32% |
| 自适应当前叶 | `k_leaf_max` | 扫节点 nC 22MB | 0.13 | ~0.2 | warp max 归约 + 满 grid |
| 积分 | `k_integrate` | x,y,vx,vy 读+写 32B + acc 8B=120MB | 0.714 | 0.795 | 90%，近带宽极限 |
| 自动限速(每帧) | `k_frame_stats`+`k_hist_speed_rel`+`k_grid_flow` | 两遍 4 数组扫描 ≈96MB | 0.57 | 0.73/帧 | 78%，单遍已 93%/94% 带宽；grid_flow 采样 131k 粒子 |
| 越界移除(每帧) | `k_remove_outside` | 读 5 数组 60MB + 写 5 数组 60MB=120MB | 0.714 | 0.80/帧 | 88%，近带宽极限 |
| 主机同步/launch 间隙 | — | 每步 10 层 stream sync + ~70 次 kernel launch | 延迟受限 | ~1.9/步 (~9%) | 下一阶段可做 persistent 建树/CUDA Graph；本轮保留逐层同步以支持自适应/防溢出 |

**结论**：建树/压缩（≈83-90% 带宽）、积分/限速/移除（≈80-94%）已接近 roofline；
仍显著高于理想下界的只有 **随机 gather（38%）**、**基数排序固定趟数（63%）** 与
**树遍历（缓存/发散受限）**；剩余 ~9% 为逐层主机同步/launch 间延迟。

#### 本轮优化（a5e1771 → 当前，物理结果逐体一致）

1. **去 `k_unscatter` + 交错加速度直写**：加速度改 `float2 dA`（替换 `dAX/dAY` 与
   `dAXs/dAYs`），`k_bh_accel` 直接按 `orderS` 写原序 `float2`（8B 随机写只占 1 个 32B
   sector），删除独立 `k_unscatter` 与中间缓冲；`k_direct`/`k_integrate` 同步改为 float2。
   `k_bh_accel + unscatter`：3.11+5.38=8.49ms → **4.30ms/步**（含遍历本身优化）。
2. **建树流水线重构**：
   - 删除冗余 `k_flags_alive`：被压缩的活跃元素父节点必为内部节点（节点数实测不变），
     节点号直接 `baseL+g`、`k_make_link` 去掉 `gAlive/gRankL/boffB` 查表。
   - `k_starts + k_flags_compact + k_scatter` 融合为 `k_build_level`：一次读 keys(+邻域)/idx，
     双 `block_excl_bits`（warp ballot+popc，一次 `__syncthreads`，替代 CUB BlockScan）求
     组头/活跃前缀，块间用 `k_count_groups + k_block_off` 两趟；一趟写出 `starts` 并散射
     下一层 keys/idx/par。每层旧 6~7 个 kernel/4 趟读写 → 2 kernel/1~2 趟。
   - 删除 `keysA[0]` 拷贝、`parA[0]` 初始化（L=1 父节点固定 0）与未用缓冲
     （rank/rankL/rankL2/gAlive/gRank/boffB/d_nAlive 等）。
   - 建树单步关键路径：旧 flags_head+starts+flags_alive+flags_compact+scatter+make_link
     ≈17.3ms → 新 count+build+make+block_off ≈6.8ms。
3. **遍历栈与调度**：
   - 原 `int st[64]` 每线程 256B local stack：3M 每步 40 push+55 visit/体 ≈1GB 本地栈读写。
     改共享内存栈 `sst[32][SBLK]`（步长 256，无 bank 冲突，D11 max 深 17、D14/D16 28）+ 极
     少数 >32 层用 `ov[64]` 溢出回退（总深度上限 ≤48），正确性保持。
   - 子节点最高优先级直接下探（少一次 push/pop，访问顺序不变）；遍历 grid 取消 160 块上限
     （用满 n/256 块，随机写/读延迟隐藏更好）；`k_make_link` grid 限 512 块 grid-stride；
     `k_leaf_max` 改 warp max + 满 grid。
4. **未采用（实测负收益，均回退）**：
   - 单趟 decoupled lookback 替代 count+block_off：11k blocks 的 lookback 自旋/屏障使
     3M 20 帧 46.3→54.4ms（慢约 8ms/帧），回退两趟。
   - 32B AoS 节点结构（合并 nF/nC）：遍历 sector 减少但建树写合并变差，3M 40.7→44.7ms、1M 变慢，
     回退 SoA。

**第二轮结果**

| 指标 | 第一轮（a5e1771） | 本轮 | 提升 |
|---|---|---|---|
| 3M 20 帧起始均值 | 74.5 ms/帧 | 40.9 ms/帧 | 1.82× |
| 3M 2500 帧（simT 34.3s）采样均值 | 101.1 ms/帧 | 54.9 ms/帧 | 1.84× |
| 3M 2500 帧后期 10 采样均值 | 109.9 ms/帧（max117.8） | 57.9 ms/帧（max62.0） | 1.90× |
| 3M 长时单步 | ~55ms/step（早期~40ms/step） | 早期~21ms/step，后期~29ms/step | ~1.9× |
| 1M 600 帧 | 26.1 ms/帧 | 15.6 ms/帧 | 1.67× |
| 10M 20 帧 | 272.4 ms/帧 | 142.6 ms/帧 | 1.91× |

- 3M 2500 帧全程仍无 >150ms 帧；深度切换 L11→12@f400→13@f600→14@f1200。
- 正确性：100k 5 步优化前后逐体坐标/速度 `max abs diff = 0`（bit-identical）；
  `qt/run_merge_tests.sh` 全部通过；`qt/build.sh` + 3M 无窗口存档 `bytes=60,000,148`（v4）正常。

#### 踩坑记录（摘自开发过程）

1. `preserveDrawingBuffer:true` + 大量加法混合实例会挂死 GPU 合成器 → 改 ping-pong FBO
2. 画布 `alpha:true` 的 premultiplied 合成使加法辉光变黑框 → `alpha:false`
3. 合并必须分两趟：链式吞并（A吞B、B吞C）若单趟处理会丢质量（实测 300→200）
4. `cudaMemset` 按字节填充对 int 数组是 0x01010101，`atomicCAS` 会失效 → 用 kernel 填充
5. 紧凑写回必须双缓冲：原地写会覆盖其它线程尚未读取的槽位
6. 冷旋转盘天然存在引力不稳定性（Jeans 碎裂），观察到的级联合并多数是真实物理
7. 长时演化 BH 掉速不能只靠固定树深：逃逸晕把 AABB 撑大 + 中心坍缩同时压缩网格分辨率，
   必须按实际最深叶子规模自适应加深（3M 案例 `leafMax` 从 10 → 4 万，旧 D=11 单步 2.3s；
   自适应 D14 回到 ~50ms）
8. CUDA 里动态下标的 `int st[64]` 会落到 local memory（每线程 256B）；3M 遍历每步
   40 push/55 visit/体 ≈1GB 本地栈访存，改共享内存栈（+极少数溢出回退）后遍历 -25%~-35%
9. 实测负收益要果断回退：11k blocks 上的 decoupled lookback 比两次 warp scan 慢（自旋/同步）；
   32B AoS 节点遍历 sector 更省但建树写合并损失更大（早/中规模变慢）

### 许可证

[MIT](LICENSE) © 2026 whc-wang

## 许可证

本仓库采用 [MIT License](LICENSE)，© 2026 whc-wang。

两个子项目的原 README 中另有各自的 MIT 许可说明，内容相同。
