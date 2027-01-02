# Desmos离线复刻版 (math-toolbox)

Desmos 风格的数学工具：表达式以 **LaTeX 字符串** 存储（可存档 `.mtb`），支持显式函数、隐函数、不等式与限制条件、参数曲线/极坐标、定积分与嵌套积分、分布、列表/散点、矩阵运算、函数定义、`with` 代换、滑杆与动作（ticker）。
求值/绘图提供 **CPU (AVX2 + SLEEF + OpenMP)** 与 **NVIDIA GPU (CUDA)** 两套引擎，同一份字节码解释器保证数值语义一致（实测 CPU/GPU 网格误差 ≤ 5e-14）。

## 功能一览

| 类别 | 支持内容 |
|---|---|
| 表达式存储 | 所有表达式以 LaTeX 保存（`.mtb` JSON：latex / color / visible / slider 元数据），解析为 AST 后编译为字节码 |
| 绘图类型 | 显式 `y=f(x)`、隐式 `F(x,y)=0`（marching squares 等值线）、不等式/条件着色、限制 `{...}`（含链式比较 `0<x<3`、隐式方程掩码 `x^2+y^2=25{y>0}`、`and/or` 组合）、参数方程 `(x(t),y(t))`、极坐标 `r=f(\theta)`、散点/列表点、分布曲线 |
| 积分/求和 | `\int_{a}^{b} f\,dx`（32 点 Gauss-Legendre，高精度）、`\sum_{k=a}^{b}`、嵌套积分（`y=\int_0^x t^2 dt` 等，逐采样点并行） |
| 函数库 | 三角/反三角/双曲、`ln/log/exp/abs/sqrt/floor/ceil/round/sign/min/max/fact/pow/root/mod`、`normalpdf/normalcdf/binomialpmf` |
| 矩阵 | `A[[1,2],[3,4]]` 或 `[[1,2],[3,4]]`；`+ - * /`、整数幂、`A^{-1}`、`det/trace/transpose/rref/rank/rows/columns/inverse` |
| 交互 | 表达式列表（QPainter LaTeX 数学排版渲染：分式/根号/上下标/积分求和/矩阵/希腊字母）、自定义颜色（调色板 + 任意颜色对话框）、显隐、删除、滑杆自动生成/拖动、动作 `a\to a+0.1` + ticker 播放、滚轮缩放/左键平移/双击重置、深色模式、导出 PNG |
| 引擎 | GPU 默认 `math-toolbox.exe`，CPU 默认 `math-toolbox-cpu.exe`（启动器按引擎设置选择）；界面内可实时切换 |

## LaTeX 语法示例

```latex
y=x^2-2                                % 显式函数
x^2+y^2=25                             % 隐式方程
y<x^2-2{y>-4}                          % 不等式 + 限制条件 (也支持 \left\{...\right\})
y=x^2{0<x<3}                           % 链式比较限制
x^2+y^2=25{y>0}                        % 隐式方程 + 限制 (只画上半圆)
y<x^2 and y>-2                         % 不等式逻辑组合
y=\int_{0}^{x} \sin(t)\,dt             % 含变上限积分的函数
\int_{0}^{1} \sin(x)\,dx               % 定积分常量 (显示数值)
\sum_{k=1}^{5} k^2                     % 求和
normalpdf(x,0,1)                       % 分布
(3\cos(t),2\sin(t))                    % 参数曲线
r=2\sin(3\theta)                       % 极坐标
f(x)=x^3-3x                            % 函数定义 (可在其它表达式调用)
y=x^2\text{ with }x=2                  % with 代换
a=1 / y=a\cdot x^2 / a\to a+0.1        % 滑杆 + 动作 ticker
A[[1,2],[3,4]] / A^{-1} / det(A)       % 矩阵与矩阵运算
[(1,2),(2,4),(3,6)]                    % 散点
L=[1,2,3,4,5]                          % 列表
```

## 架构

- `latex.h/.cpp`：LaTeX 预处理 → 词法/递归下降解析 → AST；`classify()` 判定绘图类型；`toLatex()` 规范化回写。
- `ast_util.h/.cpp`：函数定义展开、`with` 代换、方程改写 `lhs-rhs`。
- `compile.cpp`：AST → 线性字节码（逆波兰栈式）；主程序流与积分/求和子程序池分离，支持嵌套与积分后继续运算。
- `eval_device.h`：CPU/CUDA 共享解释器，**显式帧栈迭代实现**（避免设备端递归），含 32 点 Gauss-Legendre 积分表。
- `engine.h / engine_cpu.cpp / engine_gpu.cu`：CPU 引擎对纯算术表达式走 **AVX2 4 路向量字节码解释器 + SLEEF**（`Sleef_*d4_u35/u10avx2`），其余走 OpenMP 标量路径；GPU 引擎每网格点/采样点一个 CUDA 线程，输出缓冲复用。
- `matrix.h/.cpp`：稠密矩阵运算与矩阵表达式求值。
- `plot.h/.cpp`：网格/坐标轴绘制、显式曲线（NaN/渐近线断开）、隐函数 marching squares、不等式逐像素着色、参数/极坐标、散点。
- `mathrender.h/.cpp`：LaTeX 数学排版渲染器（QPainter 盒模型布局；字体优先 `DejaVu Math TeX Gyre`，回退 `Cambria Math`/Times）；界面字体用 Segoe UI（Desmos 网页用 Helvetica Neue，Windows 上取最接近的 Segoe UI；数学字体对应 Desmos 的 Abraham/Computer Modern 风格）。
- `main.cpp`：Qt5 Widgets 界面（无 moc 依赖，纯 lambda 连接）。

## 数学库与实测

本机：RTX 3050 (sm_86)，Tensor Core 已解锁；16 逻辑线程；SLEEF 3.8 (MSVC Release, 静态/动态库)。

**SLEEF vs libm 微基准**（1,048,576 点，16 线程，单函数紧循环）：

| 函数 | libm (MSVC) | SLEEF AVX2 (4 路) | 加速比 |
|---|---|---|---|
| `exp` | 1.83 ms | 0.40 ms | **4.6×** |
| `sin` | 0.77 ms | 0.28 ms | **2.8×** |

**整表达式 1024×1024 网格**（`bench_expr.cpp`，标量 libm+OpenMP 基线 vs CPU 引擎(SLEEF) vs GPU 引擎）：

| 表达式 | 标量 libm | CPU (SLEEF) | GPU (CUDA) |
|---|---|---|---|
| `sin(x)cos(y)+exp(-(x²+y²)/4)` | 2.1 ms | 4.7 ms (0.45×) | 8.4 ms |
| `sqrt(x²+y²)+(abs(x)+0.5)^0.7` | 1.7 ms | 0.7 ms (**2.5×**) | 2.6 ms |
| `normalpdf(x,0,1)` | 0.8 ms | 3.4 ms (0.23×) | 3.4 ms |

说明：MSVC 对简单标量循环已能自动向量化，SLEEF 解释器逐指令分派在轻量表达式上开销明显；含 `pow` 等较贵函数时 SLEEF 优势显著。GPU 路径每帧含主机↔设备拷贝，1024² 简单表达式受带宽/启动开销限制；对复杂隐式/嵌套积分网格 GPU 吞吐优势才体现。CPU/GPU 数值一致性误差 ≤ 5e-14（`sin`/`cos`/`exp`/`pow`/积分/求和/分布）。

- **CUDA Toolkit**：GPU 引擎与 `cudart`。
- **SLEEF**：CPU 向量数学库（`tools/mathlibs/README.md` 提供获取与构建命令）。
- MKL / Eigen / OpenBLAS：矩阵功能目前为自实现（小矩阵足够）；MKL 已在本机，可后续替换 `matrix.cpp` 的 GEMM/LAPACK 路径做大规模对比。

## 构建

推荐在仓库根目录运行 `build.bat`（CMake 会自动检测 `tools/mathlibs/sleef-build`；找不到 SLEEF 时自动退化为普通标量 CPU 引擎）：

```bat
build.bat
```

产物：
- `programs/math-toolbox/qt/math-toolbox.exe`（默认 GPU 引擎）
- `programs/math-toolbox/qt/math-toolbox-cpu.exe`（默认 CPU 引擎）
- `sleef.dll` 会被复制到 exe 同目录

命令行选项：`--preset N`（加载示例）、`--screenshot out.png`（渲染后截图退出，用于自动化验证）、`--threads N`（OpenMP 线程数）。

## 已知限制

- `binomialpmf` 仅整数 x 有意义，非整数返回 0（按连续曲线绘制）。
- 极坐标仅支持 `r=f(\theta)` 形式；隐式曲线分辨率上限 560×560 网格。
- 列表尚未实现下标 `L[i]` 与列表运算（`sum(L)` 等），仅支持数值列表显示与散点列表绘图。
- 界面为单线程渲染，隐式方程/复杂积分拖动缩放时可能掉帧。

## 界面与 Desmos 交互复刻 (2027-01-02 更新)

- **字体**：随程序分发 `qt/fonts/`（KaTeX_Main / KaTeX_Math / KaTeX_Size1-4 / KaTeX_AMS 为 Computer Modern 数学字体，对应 Desmos 的 Abraham 风格；Lato 为界面字体，接近 Desmos 网页的 Helvetica Neue；中文回退 Microsoft YaHei UI）。
- **LaTeX 排版渲染**：`mathrender.h/.cpp` 为 QPainter 盒模型排版器，含 TeX 原子间距（关系符 5/18em、二元运算符 4/18em、逗号 3/18em、函数名与变量 3/18em）、斜体校正、分式、根号（含 √ 符号输入）、上下标、积分/求和/连乘（KaTeX_Size 字形）、矩阵、希腊字母。
- **智能键盘输入**（直接物理键盘输入，`InlineEdit`）：`x^2` 实时显示 x²、`sqrt(`→√(、`>=`/`<=`/`!=`→≥/≤/≠、`->`→→、`*`→·、独立单词 `pi/theta/alpha/beta/tau/inf`→π/θ/α/β/τ/∞；`√ π θ ≤ ≥ ≠ → · − ² ³ × ÷` 在预处理中归一化回 ASCII 记号。
- **表达式列表**：点击任意表达式原地编辑（蓝色聚焦边框）；Enter 提交并在下方新建聚焦行；Esc 取消；清空内容或点 × 删除（已修复删除后行不刷新的问题）；清空按钮同步重建列表；纯常量表达式（如 `pi/2`）显示 `= 数值` 而不绘制水平线；乘号省略（`2x`、`2sin(x)`）。
- **屏幕数学键盘**：左侧面板底部三分组（变量/上下标/关系/根号/积分；数字与四则运算；函数/分式/退格/回车），按钮不抢焦点，插入到当前编辑器光标处并自动配对括号/花括号（`√(`→`√()` 光标在括号内，`\frac{}{}` 光标在分子）。
- **命令行自动化测试参数**：`--type "文本"`（逐字符发送真实 QKeyEvent，`\n` 回车、`\b` 退格）、`--edit-row N`（行内编辑第 N 条）、`--key 名称`（点击屏幕键盘按钮，支持 ASCII 别名 x2/pow/le/ge/sqrt/pi/theta/int/back/enter/frac/div/mul/minus）、`--expr`、`--preset`、`--screenshot`。
- **实测验证**：物理键盘输入 `y=x^2 / sin(x) / sqrt(x)` 自动排版并绘图；屏幕键盘 `y = x x² ↵` 生成抛物线；行内编辑 `sin(x)` → `y=2x` 并新建下一行；清空首行回车删除表达式。

## Desmos 扩展数学功能 (2027-01-02 第二批)

通过 `value.h/.cpp` (AST 级值求值器 + 常量折叠) 实现，与字节码引擎协同工作：
- **函数库**：三角/反三角 (含正割余割余切及反函数)、双曲/反双曲 (sinh/cosh/tanh/csch/sech/coth 与 asinh/acosh/atanh/arcsinh 等)、指数/对数 (含 `log_b(x)`→`logbase(b,x)`)、`pow/root/mod/gcd/lcm/fact/gamma`、列表逐元素映射。
- **列表**：`[a,b,c]`、`L[i]`、`L[i...j]` 切片、`join` 拼接、`sort`、`unique`、`shuffle`、`repeat`、逐元素运算 (`L+1`、`L^2`、`L*L`)、统计 `mean/median/stdev/stdevp/var/varp/mad/quartile/quantile/cov/corr/total/sum/prod/count/length/stats/min/max`、列表点 `(L, L^2)`。
- **矩阵**：`[[...]]`、`A[[...]]`、`#行列` (如 `#33`、`#23` → `matrix(r,c)` 零矩阵) 或 `matrix` 关键字；`+ - * /`、整数幂、`A^{-1}`、`A^T`、`det/trace/rref/rank/transpose/rows/columns/inverse`、索引 `A[i,j]`、行 `A[i]`、切片 `A[i...j,k...l]`。
- **概率分布**：`normaldist/tdist/chisqdist/uniformdist/binomialdist/poissondist/geodist/discretedist` 的 `.pdf(x)`、`.cdf(x)`、`.inversecdf(p)`、`.random()`（含不完全 Beta/Gamma 与 Acklam 正态逆近似）。
- **推论**：`ztest/ttest/zproptest/chisqtest/chisqgof` 返回结果对象，字段 `p/pleft/pright/score/dof/stderr/null` 可用 `.p` 等访问。
- **求导**：`f'(x)`（AST 中心差分展开，常量折叠后数值化；`y=f'(x)` 可直接绘制）。
- 含自由变量的表达式在常量折叠后进入字节码引擎；纯常量/对象结果直接显示在表达式下方（Desmos 风格）。

## 待实现 (按 Desmos 功能清单)
- 列表：`for` 列表推导、histogram/dotplot/boxplot 可视化。
- 矩阵：`;` 行分隔语法与几何/自定义颜色函数。
- 概率分布：`.random()` 目前为确定性占位值。
- 推论：函数签名按 Desmos 文档近似实现，待与在线版逐一核对。

## 定积分 / 阶乘 / 动作 / 输入即渲染 修复 (2027-01-02 二次实测后)
- **定积分精度**：`compile.cpp` 的 `evalConst` 原本是一套独立的退化解释器（含错误的 Gauss-Legendre 表、子程序仅支持少数算子），已统一为共享的 `dev::runCode` 迭代解释器（精确 32 点 GL，精确至 63 次多项式）。实测 ∫₀¹x²dx=0.3333333333、∫₀¹sin(x)dx=0.4596976941、变上限 y=∫₀ˣt²dt 正确绘制 x³/3。
- **积分输入流**：`MathEdit` 键入 `int` 生成 `\int_{0}^{1} ` 模板（默认上下限 0/1，光标在末尾空被积函数位），用户自然键入 `x^2dx` 即得完整定积分；`dx` 作为普通字符由预处理自动绑定为微分（与 Desmos 一致）。修复了旧模板预填 `x\,dx` 导致用户再输 dx 时重复的问题。
- **阶乘 = Gamma 解析延拓**：`x! = tgamma(x+1)`，0.5!=0.8862269255、(-0.5)!=1.772453851、5!=120；负整数为极点→NaN。`toLatex` 的 Neg 改为整体加括号，显示 `(−0.5)!` 而非 `−(0.5)!`（匹配 Desmos）。
- **动作 ticker**：修复 `rebuild()` 每次把滑杆 `sVal` 重置为定义右值、覆盖动作增量的 bug——新增 `sDefVal` 记录定义右值，仅首次或用户改定义时重置，动作/拖动更新的当前值得以保留（a=1 经 5 次 a→a+1 后为 6）。滑杆表达式标签显示当前值（Desmos 行为）。
- **输入即渲染**：`MathEdit` 每次按键即时排版（x^2→x²、sqrt→根号、/→分式），无需提交。
