#!/usr/bin/env bash
# 构建全部桌面程序: 主入口 launcher + 两个子程序 (Qt5 + CUDA)。
# 每个子程序同时构建 GPU (CUDA) 与 CPU (AVX2 + OpenMP) 两个可执行文件。
# 用法: ./build.sh        (需要 Qt5、CUDA Toolkit、NVIDIA GPU、zlib; CPU 版另需支持 AVX2 的 g++)
set -euo pipefail
cd "$(dirname "$0")"
ROOT=$(pwd)
echo "== 1/3 N体万有引力系统模拟 =="
( cd programs/nbody-gravity/qt && bash build.sh )
echo "== 2/3 微观粒子模拟 =="
( cd programs/micro-particles/qt && bash build.sh )
echo "== 3/3 主入口 launcher =="
( cd launcher && OUT="$ROOT/physics-simulator" bash build.sh )
echo
echo "完成: ./physics-simulator      (主入口)"
echo "      ./programs/nbody-gravity/qt/nbody-gravity"
echo "      ./programs/micro-particles/qt/micro-particles"
echo "      ./programs/nbody-gravity/qt/nbody-gravity-cpu       (CPU 引擎)"
echo "      ./programs/micro-particles/qt/micro-particles-cpu   (CPU 引擎)"
