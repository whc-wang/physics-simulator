#!/usr/bin/env bash
# 兼容入口: 微观粒子程序源码已包含粒子物理模式, 直接构建 micro-particles。
set -euo pipefail
cd "$(dirname "$0")"
OUT=${OUT:-micro-particles} ./build.sh
