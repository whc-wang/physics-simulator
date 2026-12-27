#!/usr/bin/env bash
# 构建主入口 (Qt5 Widgets; 不需要 CUDA)。
set -euo pipefail
cd "$(dirname "$0")"
CXX=${CXX:-g++}
OUT=${OUT:-physics-simulator}
# 加固: 栈保护 + FORTIFY + PIE/RELRO (现代 gcc 默认 PIE, 这里显式声明)
HARDEN=(-O2 -fstack-protector-strong -D_FORTIFY_SOURCE=2 -pie -Wformat=2 -Wformat-security)
read -r -a QT_CFLAGS <<< "$(pkg-config --cflags Qt5Widgets)"
read -r -a QT_LIBS <<< "$(pkg-config --libs Qt5Widgets)"
echo "building: launcher ($CXX) -> $OUT"
"$CXX" "${HARDEN[@]}" -std=c++17 -fPIC -I../common main.cpp ../common/ps_common.cpp -o "$OUT" "${QT_CFLAGS[@]}" "${QT_LIBS[@]}" -lz
echo "OK: $(stat -c%s "$OUT") bytes"
