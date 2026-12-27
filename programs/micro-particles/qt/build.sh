#!/usr/bin/env bash
# Qt5 构建: GPU (CUDA) 与 CPU (AVX2 + OpenMP) 两个引擎
set -euo pipefail
cd "$(dirname "$0")"

# nvcc: 优先环境变量, 其次 PATH, 再探测常见安装目录
if [[ -z "${NVCC:-}" ]]; then
  if command -v nvcc >/dev/null 2>&1; then NVCC=$(command -v nvcc)
  else
    for d in /usr/local/cuda*/bin/nvcc; do [[ -x $d ]] && NVCC=$d && break; done
  fi
fi
[[ -n "${NVCC:-}" && -x "$NVCC" ]] || { echo 'error: nvcc not found (set NVCC=/path/to/nvcc)' >&2; exit 1; }

# GPU 架构: 用户指定 > nvidia-smi 探测 > 默认 sm_86 (Ampere)
if [[ -z "${ARCH:-}" ]]; then
  if command -v nvidia-smi >/dev/null 2>&1; then
    CA=$(nvidia-smi --query-gpu=compute_cap --format=csv,noheader 2>/dev/null | head -1 | tr -d '.')
    [[ -n "$CA" ]] && ARCH=sm_${CA}
  fi
fi
ARCH=${ARCH:-sm_86}

# 仓库公共模块 (统一主题 / 语言插件 / UI 插件)。
COMMON=../../../common
read -r -a QT_FLAGS <<< "$(pkg-config --cflags --libs Qt5Widgets)"
OUT=${OUT:-micro-particles}         # 输出名: 默认 micro-particles
read -r -a SRCS_ARR <<< "${SRCS:-sim.cu main.cpp $COMMON/ps_common.cpp}"   # 源文件集: 可覆盖
echo "building: nvcc=$NVCC arch=$ARCH -> $OUT"
"$NVCC" -O3 -std=c++17 -arch="$ARCH" -Xcompiler "-fPIC -fstack-protector-strong -D_FORTIFY_SOURCE=2 -Wformat=2 -Wformat-security" \
  -I"$COMMON" "${QT_FLAGS[@]}" "${SRCS_ARR[@]}" -o "$OUT" -lGL -lz
echo "OK: $(stat -c%s "$OUT") bytes"

# ---- CPU 引擎 (独立二进制, 不依赖 CUDA; 用 g++ + AVX2/FMA + OpenMP) ----
CPU_CXX=${CPU_CXX:-g++}
CPU_OUT=${CPU_OUT:-micro-particles-cpu}
# 优化挡位可覆盖: CPU_FLAGS="-O3 -mavx2 -mfma -fopenmp -funroll-loops" ./build.sh
CPU_FLAGS=${CPU_FLAGS:-"-O3 -mavx2 -mfma -fopenmp -funroll-loops"}
command -v "$CPU_CXX" >/dev/null 2>&1 || { echo "error: $CPU_CXX not found" >&2; exit 1; }
read -r -a CPU_FLAGS_ARR <<< "$CPU_FLAGS"
read -r -a CPU_CFLAGS <<< "$(pkg-config --cflags Qt5Widgets)"
read -r -a CPU_LIBS <<< "$(pkg-config --libs Qt5Widgets)"
CPU_SRCS=(sim_cpu.cpp main.cpp "$COMMON/ps_common.cpp")
echo "building cpu: $CPU_CXX $CPU_FLAGS -> $CPU_OUT"
"$CPU_CXX" "${CPU_FLAGS_ARR[@]}" -std=c++17 -fPIC -fstack-protector-strong -D_FORTIFY_SOURCE=2 -pie \
  -Wformat=2 -Wformat-security -I"$COMMON" "${CPU_CFLAGS[@]}" \
  "${CPU_SRCS[@]}" -o "$CPU_OUT" "${CPU_LIBS[@]}" -lGL -lz
echo "OK: $(stat -c%s "$CPU_OUT") bytes (cpu)"
