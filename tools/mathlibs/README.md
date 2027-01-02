# 数学库依赖 (mathlibs)

Desmos离线复刻版可选依赖 SLEEF。此处存放获取与构建说明，源码与构建产物不入库（见 `.gitignore`）。

## SLEEF 3.8 (CPU AVX2 向量数学库)

```bash
cd tools/mathlibs
curl -fsSL -o sleef.tar.gz https://github.com/shibatch/sleef/archive/refs/tags/3.8.tar.gz
echo "a12ccd50f57083c530e1c76f10d52865defbd19fc9e2c85b483493065709874a  sleef.tar.gz" | sha256sum -c -
tar xzf sleef.tar.gz
cmake -S sleef-3.8 -B sleef-build -G "Visual Studio 18 2026" -A x64 \
  -DCMAKE_BUILD_TYPE=Release -DSLEEF_BUILD_TESTS=OFF -DSLEEF_BUILD_DFT=OFF \
  -DSLEEF_BUILD_SHARED_LIBS=ON
cmake --build sleef-build --config Release --target sleef --parallel
```

产物：
- `sleef-build/include/sleef.h`
- `sleef-build/lib/sleef.lib`
- `sleef-build/bin/sleef.dll`

CMake 默认在 `${CMAKE_SOURCE_DIR}/tools/mathlibs/sleef-build` 查找；可通过 `-DPS_SLEEF_ROOT=...` 覆盖。
未找到时Desmos离线复刻版自动编译为无 SLEEF 的标量 CPU 引擎。

## 其他可用库 (本机已确认)

- **Intel oneAPI MKL**：`C:\Program Files (x86)\Intel\oneAPI\mkl\latest`（头文件 + `mkl_intel_lp64.lib` 等）。
- **CUDA Toolkit 13.5**：GPU 引擎使用 `cudart`；`nvcc` 编译 `engine_gpu.cu`。
- Eigen（头文件库）/ OpenBLAS（预编译 zip）尚未下载；矩阵模块当前为自实现，可替换为 MKL/Eigen 做大规模性能对比。
