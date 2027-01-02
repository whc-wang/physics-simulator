#!/usr/bin/env bash
# 构建全部桌面程序: 主入口 launcher + 四个子程序 (Qt5 + CUDA)。
# 每个子程序同时构建 GPU (CUDA) 与 CPU (AVX2 + OpenMP) 两个可执行文件。
# 用法: ./build.sh        (需要 Qt5、CUDA Toolkit、NVIDIA GPU、zlib; CPU 版另需支持 AVX2 的 g++)
set -euo pipefail
cd "$(dirname "$0")"
ROOT=$(pwd)
echo "== 1/5 N体万有引力系统模拟 =="
( cd programs/nbody-gravity/qt && bash build.sh )
echo "== 2/5 微观粒子模拟 =="
( cd programs/micro-particles/qt && bash build.sh )
echo "== 3/5 流体力学（粒子模拟） =="
( cd programs/fluid-particles/qt && bash build.sh )
echo "== 4/5 Desmos离线复刻版 (math-toolbox) =="
( cd programs/math-toolbox/qt && bash build.sh )
echo "== 5/5 主入口 launcher =="
( cd launcher && OUT="$ROOT/physics-simulator" bash build.sh )
echo
echo "完成: ./physics-simulator      (主入口)"
echo "      ./programs/nbody-gravity/qt/nbody-gravity"
echo "      ./programs/micro-particles/qt/micro-particles"
echo "      ./programs/nbody-gravity/qt/nbody-gravity-cpu       (CPU 引擎)"
echo "      ./programs/micro-particles/qt/micro-particles-cpu   (CPU 引擎)"
echo "      ./programs/fluid-particles/qt/fluid-particles        (GPU 引擎, 流体)"
echo "      ./programs/fluid-particles/qt/fluid-particles-cpu   (CPU 引擎, 流体)"
echo "      ./programs/math-toolbox/qt/math-toolbox             (GPU 引擎, 数学工具箱)"
echo "      ./programs/math-toolbox/qt/math-toolbox-cpu         (CPU 引擎, 数学工具箱)"
