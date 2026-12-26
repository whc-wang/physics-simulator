#!/usr/bin/env bash
# 构建主入口 (Qt5 Widgets; 不需要 CUDA)。
set -euo pipefail
cd "$(dirname "$0")"
CXX=${CXX:-g++}
OUT=${OUT:-physics-simulator}
QT_CFLAGS=$(pkg-config --cflags Qt5Widgets)
QT_LIBS=$(pkg-config --libs Qt5Widgets)
echo "building: launcher ($CXX) -> $OUT"
"$CXX" -O2 -std=c++17 -fPIC $QT_CFLAGS -I../common main.cpp ../common/ps_common.cpp -o "$OUT" $QT_LIBS -lz
echo "OK: $(stat -c%s "$OUT") bytes"
