#!/usr/bin/env bash
# 数学工具箱构建: GPU (CUDA) 与 CPU (AVX2 + OpenMP) 两个引擎
# 默认使用内置 C++ LaTeX 预处理 (未启用 Rust cxx FFI); SLEEF 可选, 未安装时自动使用标量数学库。
set -euo pipefail
cd "$(dirname "$0")"

# nvcc 探测
if [[ -z "${NVCC:-}" ]]; then
  if command -v nvcc >/dev/null 2>&1; then NVCC=$(command -v nvcc)
  else
    for d in /usr/local/cuda*/bin/nvcc; do [[ -x $d ]] && NVCC=$d && break; done
  fi
fi
if [[ -z "${ARCH:-}" ]]; then
  if command -v nvidia-smi >/dev/null 2>&1; then
    CA=$(nvidia-smi --query-gpu=compute_cap --format=csv,noheader 2>/dev/null | head -1 | tr -d '.')
    [[ -n "$CA" ]] && ARCH=sm_${CA}
  fi
fi
ARCH=${ARCH:-sm_86}
COMMON=../../../common
SRCS=(main.cpp latex.cpp compile.cpp ast_util.cpp matrix.cpp value.cpp engine_cpu.cpp plot.cpp mathrender.cpp)

read -r -a QT_CFLAGS <<< "$(pkg-config --cflags Qt5Widgets)"
read -r -a QT_LIBS <<< "$(pkg-config --libs Qt5Widgets)"

if [[ -n "${NVCC:-}" && -x "$NVCC" ]]; then
  OUT=${OUT:-math-toolbox}
  echo "building gpu: nvcc=$NVCC arch=$ARCH -> $OUT"
  "$NVCC" -O3 -std=c++17 -arch="$ARCH" \
    -Xcompiler "-fPIC -fstack-protector-strong -D_FORTIFY_SOURCE=2 -Wformat=2 -Wformat-security" \
    -I"$COMMON" -I. "${QT_CFLAGS[@]}" \
    "${SRCS[@]}" engine_gpu.cu -o "$OUT" "${QT_LIBS[@]}" -lGL
  echo "OK: $(stat -c%s "$OUT") bytes (gpu)"
else
  echo "nvcc not found; skipping GPU engine (set NVCC=/path/to/nvcc to enable)"
fi

CPU_CXX=${CPU_CXX:-g++}
CPU_OUT=${CPU_OUT:-math-toolbox-cpu}
CPU_FLAGS=${CPU_FLAGS:-"-O3 -mavx2 -mfma -fopenmp -funroll-loops"}
command -v "$CPU_CXX" >/dev/null 2>&1 || { echo "error: $CPU_CXX not found" >&2; exit 1; }
read -r -a CPU_FLAGS_ARR <<< "$CPU_FLAGS"
echo "building cpu: $CPU_CXX $CPU_FLAGS -> $CPU_OUT"
"$CPU_CXX" "${CPU_FLAGS_ARR[@]}" -std=c++17 -fPIC -fstack-protector-strong \
  -D_FORTIFY_SOURCE=2 -pie -Wformat=2 -Wformat-security \
  -I"$COMMON" -I. "${QT_CFLAGS[@]}" \
  "${SRCS[@]}" engine_stub.cpp -o "$CPU_OUT" "${QT_LIBS[@]}" -lGL
echo "OK: $(stat -c%s "$CPU_OUT") bytes (cpu)"
