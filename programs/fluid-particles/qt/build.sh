#!/usr/bin/env bash
# 流体力学（粒子模拟）构建: GPU (CUDA) 与 CPU (AVX2 + OpenMP) 两个引擎
set -euo pipefail
cd "$(dirname "$0")"

# nvcc: 优先环境变量, 其次 PATH, 再探测常见安装目录
if [[ -z "${NVCC:-}" ]]; then
  if command -v nvcc >/dev/null 2>&1; then NVCC=$(command -v nvcc)
  else
    for d in /usr/local/cuda*/bin/nvcc; do [[ -x $d ]] && NVCC=$d && break; done
  fi
fi
# GPU 架构: 用户指定 > nvidia-smi 探测 > 默认 sm_86
if [[ -z "${ARCH:-}" ]]; then
  if command -v nvidia-smi >/dev/null 2>&1; then
    CA=$(nvidia-smi --query-gpu=compute_cap --format=csv,noheader 2>/dev/null | head -1 | tr -d '.')
    [[ -n "$CA" ]] && ARCH=sm_${CA}
  fi
fi
ARCH=${ARCH:-sm_86}
COMMON=../../../common

if [[ -n "${NVCC:-}" && -x "$NVCC" ]]; then
  OUT=${OUT:-fluid-particles}
  read -r -a QT_FLAGS <<< "$(pkg-config --cflags --libs Qt5Widgets)"
  echo "building gpu: nvcc=$NVCC arch=$ARCH -> $OUT"
  "$NVCC" -O3 -std=c++17 -arch="$ARCH" -Xcompiler "-fPIC -fstack-protector-strong -D_FORTIFY_SOURCE=2 -Wformat=2 -Wformat-security" \
    -I"$COMMON" "${QT_FLAGS[@]}" sim.cu main.cpp "$COMMON/ps_common.cpp" -o "$OUT" -lGL -lz
  echo "OK: $(stat -c%s "$OUT") bytes (gpu)"
else
  echo "nvcc not found; skipping GPU engine (set NVCC=/path/to/nvcc to enable)"
fi

# ---- CPU 引擎 (独立二进制, 不依赖 CUDA) ----
CPU_CXX=${CPU_CXX:-g++}
CPU_OUT=${CPU_OUT:-fluid-particles-cpu}
CPU_FLAGS=${CPU_FLAGS:-"-O3 -mavx2 -mfma -fopenmp -funroll-loops"}
command -v "$CPU_CXX" >/dev/null 2>&1 || { echo "error: $CPU_CXX not found" >&2; exit 1; }
read -r -a CPU_FLAGS_ARR <<< "$CPU_FLAGS"
read -r -a CPU_CFLAGS <<< "$(pkg-config --cflags Qt5Widgets)"
read -r -a CPU_LIBS <<< "$(pkg-config --libs Qt5Widgets)"
echo "building cpu: $CPU_CXX $CPU_FLAGS -> $CPU_OUT"
"$CPU_CXX" "${CPU_FLAGS_ARR[@]}" -std=c++17 -fPIC -fstack-protector-strong \
  -D_FORTIFY_SOURCE=2 -pie -Wformat=2 -Wformat-security \
  -I"$COMMON" "${CPU_CFLAGS[@]}" \
  sim_cpu.cpp main.cpp "$COMMON/ps_common.cpp" \
  -o "$CPU_OUT" "${CPU_LIBS[@]}" -lGL -lz
echo "OK: $(stat -c%s "$CPU_OUT") bytes (cpu)"
