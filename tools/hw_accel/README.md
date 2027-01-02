# RT Core / Tensor Core / 替代算法加速可行性实验（test 分支）

> **硬件/驱动前提**：NVIDIA GeForce RTX 3050 (sm_86, 18 SM, 6 GB, 驱动 621.24)；
> **本机 FP32/FP16/BF16 Tensor Core 已被解锁**，因此下文绝对算力高于常规 RTX 3050，结论应主要看**相对加速比**。
> DXR RaytracingTier = 1.1（RT Core 可用），Vulkan `rayQuery = true`、`accelerationStructure = true`。

## 1. 实验程序

| 文件 | 内容 |
|---|---|
| `tensor_probe.cu` | cuBLAS FP32 / TF32 / FP16 GEMM 吞吐 + 自定义 `mma.sync.m16n8k8.f32.tf32.tf32.f32` 精度验证 |
| `dxr_probe.cpp` + `dxr_query.hlsl` | DXR 1.1 TLAS（每粒子一个立方体实例）+ RayQuery 计算着色器邻域查询实测 |
| `algo_probe.cu` | 替代算法：N 体 Barnes-Hut 八叉树 vs O(N²) 直接求和；流体网格辅助 Verlet 邻居缓存 vs 每轮重建 |
| `build_probe.bat` / `build_dxr.bat` | 在受限环境下补齐 MSVC/Windows SDK 路径的编译脚本；HLSL 用 Windows SDK `dxc.exe -T cs_6_5` 编译 |

## 2. Tensor Core 实测

GEMM（N×N×N，5 次取平均）：

| 尺寸 | FP32 (CUDA 核) | TF32 (Tensor Core) | FP16 (Tensor Core) |
|---|---|---|---|
| 1024 | 0.56 ms / 3.8 TFLOPS | 0.32 ms / 6.7 TFLOPS (**1.75×**) | 0.14 ms / 15.3 TFLOPS (**3.98×**) |
| 2048 | 4.55 ms / 3.8 TFLOPS | 1.80 ms / 9.6 TFLOPS (**2.53×**) | 0.82 ms / 20.9 TFLOPS (**5.54×**) |
| 4096 | 38.4 ms / 3.6 TFLOPS | 13.8 ms / 10.0 TFLOPS (**2.79×**) | 6.3 ms / 21.8 TFLOPS (**6.09×**) |

自定义 `mma.sync` TF32 瓦片可用，但 K=1024 归约时相对误差约 `2.9e-2`（TF32 10-bit 尾数 + 误差累积），需要数值精度评估后才能进入物理内核。

## 3. RT Core 实测（DXR RayQuery）

每个粒子作为 TLAS 的一个单位立方体实例（缩放 `Radius=0.045` + 平移到粒子位置），每粒子发射 16 条 2D 射线，RayQuery 命中非不透明三角形即记录邻居 InstanceID：

| N | TLAS 构建 | 16 射线 RayQuery | 平均命中数 | 精确邻居数 |
|---|---|---|---|---|
| 4096 | 0.698 ms | 0.819 ms | 16.3 | 87.3 |
| 16384 | 0.864 ms | 3.008 ms | 47.3 | 92.5 |

即：**RT Core 能跑通且 BVH 构建很快，但16 条射线只近似发现约一半邻居；总耗时 1.5~3.9 ms 显著慢于现有 CUDA 均匀网格邻域搜索（约 0.3~0.9 ms/帧）**。
精确半径查询需要更多射线或 BVH 直接遍历，代价更高。

## 4. 替代算法实测

### N 体：O(N²) 直接求和 vs Barnes-Hut 八叉树（CPU 建树 + GPU 遍历）

| N | 直接 O(N²) | BH θ=0.8（建树+GPU） | 加速比 | 最大相对误差 |
|---|---|---|---|---|
| 4096 | 0.63 ms | 0.87 ms | 0.72× | 13.7% |
| 16384 | 3.67~7.05 ms | 3.10~3.24 ms | **1.1~2.3×** | 14.5% |
| 65536 | 66.9~76.2 ms | 25.2~36.8 ms | **2.1~2.7×** | 26.3% |

θ=0.5 误差降到 4~25%，但 GPU 遍历分支发散严重，整体反而慢于直接法；本实验的 CPU 建树未做 Morton 排序优化。结论：**N≥1 万粒子时 Barnes-Hut 开始有收益，但精度损失大；要高精度的 O(N log N) 应选 GPU 并行 FMM / 分层桶方法，而非朴素 BH**。

### 流体：每轮重建网格 vs 网格辅助 Verlet 邻居缓存

4000 粒子、6 次迭代/帧：每轮重建 `0.277 ms` → 每子步建一次 Verlet 列表并复用 `0.186 ms`（**1.49×**）。代价是额外 `n×64` 邻居索引缓冲和 skin 半径（0.4h）管理；粒子高速运动时需频繁重建。

## 5. 三个程序的可行性结论

| 程序 | RT Core | Tensor Core | 更有效的优化方向 |
|---|---|---|---|
| **nbody-gravity** | 不适合：全对引力没有空间剔除，BVH/射线不减少计算量 | 有限收益：点对距离/点积可拼成 TF32/FP16 GEMM，但每对仍需 `rsqrt`、质量乘加与 FP32 累加，且 TF32 尾数精度不足；GEMM 只占总耗时一小部分，布局转换可能吃掉收益 | **Barnes-Hut / FMM**（N 大时 O(N log N)）、粒子-网格 PM、当前分块 O(N²) 的共享内存与向量化 |
| **micro-particles** | 不适合：已有均匀网格 O(N) 邻域，BVH 更慢 | 有限收益：SU(2) 格点 2×2 复矩阵可批量 GEMM，但矩阵太小、kernel 启动与打包开销占主导 | 格子/邻居表缓存、SoA 布局、长程库仑用 P3M/FFT |
| **fluid-particles** | **实测不适合**：RayQuery 近似命中且慢于均匀网格 | 不适合：PBF 密度/约束是非规则稀疏邻域归约，不是稠密 GEMM | **网格辅助 Verlet 缓存（实测 1.49×）**、减少每帧网格重建次数、SoA + 分块共享内存 |

## 6. 总结

- 本机 RT Core 与解锁后的 Tensor Core 均**可正常编程与运行**（DXR 1.1 RayQuery、Vulkan rayQuery、cuBLAS TF32/FP16、自定义 `mma.sync` 均已实测）。
- 但三个程序的瓶颈是**不规则短程邻域归约 / 非线性全对力**，而非稠密矩阵乘法或射线-三角形求交；直接套用 RT Core / Tensor Core **无法带来净加速**，甚至更慢。
- 真正有收益的是**算法层面**：流体 Verlet 缓存（~1.5×）、N 体 Barnes-Hut/FMM（大 N 时 >2×）；若未来加入需要矩阵运算的子程序（如谱方法、机器学习势函数、FFT 预处理），解锁后的 Tensor Core 可带来 2.8~6× 加速。

## 7. 复现命令

```bat
cd tools\hw_accel
build_probe.bat tensor_probe.cu tensor_probe.exe -lcublas && tensor_probe.exe
build_probe.bat algo_probe.cu algo_probe.exe && algo_probe.exe
dxc -T cs_6_5 -Fo dxr_query.cso dxr_query.hlsl
build_dxr.bat && dxr_probe.exe
```
