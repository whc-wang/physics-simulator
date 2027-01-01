# 流体力学（粒子模拟）· 2D PBF 粒子流体

基于 **Position Based Fluids (PBF)** 的二维粒子流体模拟器。提供 CUDA GPU 与 CPU（AVX2+OpenMP）两个引擎，
共享同一物理模型：均匀网格邻域搜索（GPU 用 CUB 计数排序）、密度约束迭代、XSPH 黏性与可调壁面弹性反弹；
Qt5 QPainter 默认将粒子密度场渲染为**连续液面**（等值面平滑轮廓 + 深度渐变 + 法线高光 + 飞溅液滴），
也可在面板勾选切换为软粒子模式，**不依赖 OpenGL 上下文**。GPU 引擎通过
`fill_render()` 将 `(x,y,speed)` 回传到主机渲染（staging 拷贝，无 CUDA-GL 互操作）。

## 功能

- **物理**：不可压缩密度约束 (PBF, 每帧 2 子步 × 可调约束迭代次数)、重力、XSPH 黏性、容器四壁无穿透边界；
  支持鼠标搅动与实时添加粒子。
- **预设**：`0` 溃坝、`1` 液滴、`2` 对撞水柱、`3` 波浪池。
- **参数面板**：重力、黏性、约束迭代次数、时间流速、缩放；暂停/继续、重置、清空。
- **交互**：
  - 左键拖动 = 搅动流体（随光标移动对附近粒子施加速度增量）
  - 右键拖动 = 在光标处添加粒子
  - 中键或 Shift+左键 = 平移视野；滚轮 = 以光标为中心缩放
  - 空格 = 暂停/继续；`R` = 重置当前预设；`1`~`4` = 切换预设
- **主题与语言**：使用套件统一主题与插件系统（与主入口、其它子程序一致）。

## 构建与运行

依赖：Qt5 Widgets、zlib、支持 AVX2 与 OpenMP 的 C++17 编译器；GPU 引擎另需 CUDA Toolkit 与 NVIDIA GPU（渲染仍不依赖 OpenGL）。

```bash
cd qt
bash build.sh                 # 探测 nvcc: 生成 GPU 版 fluid-particles + CPU 版 fluid-particles-cpu
./fluid-particles             # GPU 引擎 (CUDA)
./fluid-particles-cpu         # CPU 引擎 (AVX2+OpenMP), --preset 0 --threads auto
```

Windows 下在仓库根目录运行 `build.bat`（CMake 会自动构建 GPU/CPU 两个引擎并部署 Qt 运行时），
然后启动 `programs\fluid-particles\qt\fluid-particles.exe`（GPU）或 `fluid-particles-cpu.exe`（CPU）。
默认无终端窗口；带 `--debug` 显示调试终端。

## 命令行参数

| 参数 | 说明 |
|---|---|
| `-h`, `--help`, `-?` | 显示帮助 |
| `--preset N` | 初始预设 0=溃坝 1=液滴 2=对撞水柱 3=波浪池（默认 0） |
| `--threads N\|auto` | CPU 并行线程数（`auto` = 全部核心，默认全部核心） |
| `--autotune` | 实测 1/2/4/... 线程的步耗时并输出 `CPU_AUTOTUNE_THREADS=N` 后退出（仅 CPU 引擎，主入口「自动测试」调用） |
| `--bench 秒` | 无窗口固定步长跑指定秒数并输出 `BENCH ...` 统计后退出 |
| `--no-window` | 无窗口模式（未指定 `--bench` 时默认跑 2 秒） |
| `--png 路径` | 运行 1.5 秒后截屏保存并退出 |
| `--profile` | 每 60 帧输出各阶段耗时（物理 / 背景 / splat / EDT / 着色）与核心利用率；也可用 `PS_FLUID_PROFILE=1` 开启 |
| `--debug` | Windows 下显示调试终端窗口；其它平台无效果 |

环境变量 `PS_RENDER_THREADS` 控制渲染并行线程数（默认 4，范围 1~64），EDT / 模糊 / 着色使用 OpenMP 并行。

示例：

```bash
./fluid-particles-cpu --preset 0 --bench 5     # 无窗口稳定度/性能基准
./fluid-particles-cpu --autotune              # 自动寻找最快线程数
./fluid-particles-cpu --preset 3 --png pool.png
```

## 实现要点

- 光滑核：2D poly6 密度核 `W(r)` 与 2D spiky 梯度 `∇W`，核半径 `h = 0.034`，静止三角晶格间距 `0.0145`；
  静止密度由晶格采样得到。
- 每帧 `dt` 分成 2 个子步；每个子步：施加重力并预测位置 → 均匀网格计数排序建格 →
  迭代求解正密度约束（`C = ρ/ρ₀ - 1 > 0`，单轮位移钳制防数值爆炸）→ 由位置差反推速度并消除法向速度 →
  XSPH 黏性 → 提交位置。
- 两端共享 `sim.h` 与 `main.cpp`：`sim_cpu.cpp` 用 OpenMP 并行 + 计数排序网格，
  `sim.cu` 用 CUB `ExclusiveSum` 做网格计数排序、各步骤为独立 CUDA 核函数，物理参数与结果一致。
- 渲染性能优化：背景仅在尺寸 / 视角 / 主题变化时重绘；EDT、水平模糊与着色用 OpenMP 并行；
  密度场采用 SoA 布局便于 AVX2 向量化，仅高速粒子写入速度场，每帧只清零上一帧液体包围盒的行。
- 物理与渲染解耦：`sim::fill_render()` 输出 `(x, y, speed)` 交织缓冲；液面模式按设备像素全分辨率把密度场 splat 到网格，
  取等值面并按梯度法线、水深与速度着色（浅处亮青、深处海蓝、高速泛白浪花），等值面外的飞溅孤滴叠加软圆精灵。
  水深由全分辨率精确欧氏距离变换（Felzenszwalb-Huttenlocher）给出（到最近自由液面的二维距离，轻量平滑、无插值条纹，
  按物理尺度归一化），悬垂浪、分层水团与气泡均正确且不受窗口大小/缩放影响；光学模型支持可调**折射率**（Snell 近似背景
  折射 + 色散 + 菲涅尔反射）与**透光度**（Beer-Lambert 吸收），背景带世界坐标细网格以呈现扭曲效果；
  GUI 使用固定 1/60 s 物理步长累加器，全屏/高分屏渲染变慢时也不会因步长变大而「加热」。
- 壁面弹性：粒子穿过容器壁时做镜像反射并按 `sim::set_restitution()`（默认 0.55，范围 0~1）衰减法向速度，
  再由 PBF 修正速度；`0` 等价于贴壁停住，`1` 为完全弹性反弹。
- 主入口默认优先 GPU 引擎；GPU 引擎缺失（无 CUDA）时自动回退到 CPU 引擎。
