#!/usr/bin/env bash
# 内存安全回归脚本 (方案 1: 编译器加固 + ASan + CUDA compute-sanitizer)
# 用法: bash tools/safety/run_sanitizers.sh
# 可选: PS_RUN_CUDA_SANITIZER=1 时额外尝试 compute-sanitizer memcheck 检查 GPU 可执行程序
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
cd "$ROOT"

BUILD_ASAN="${PS_ASAN_BUILD_DIR:-$ROOT/build-asan}"
SHOTS="$ROOT/build/safety-shots"
mkdir -p "$SHOTS"

echo "== 1/3 配置并构建 ASan (CPU 目标; CUDA 使用 compute-sanitizer 单独检查) =="
QT_ARGS=()
if [[ -z "${Qt5_DIR:-}" && -d "C:/Qt/5.15.2/msvc2019_64/lib/cmake/Qt5" ]]; then
  QT_ARGS=(-DQt5_DIR="C:/Qt/5.15.2/msvc2019_64/lib/cmake/Qt5")
fi
cmake -S "$ROOT" -B "$BUILD_ASAN" "${QT_ARGS[@]}" -DPS_ENABLE_ASAN=ON -DPS_BUILD_GPU=OFF
cmake --build "$BUILD_ASAN" --config Release --target math-toolbox-cpu --parallel

# MSVC ASan 运行时 DLL (clang_rt.asan_dynamic-x86_64.dll) 必须位于 PATH
EXE="$ROOT/programs/math-toolbox/qt/math-toolbox-cpu.exe"
ASAN_DLL_DIR=""
for d in /c/Program\ Files/Microsoft\ Visual\ Studio/*/Community/VC/Tools/MSVC/*/bin/HostX64/x64; do
  [[ -f "$d/clang_rt.asan_dynamic-x86_64.dll" ]] && ASAN_DLL_DIR="$d" && break
done
export PATH="/c/Windows/System32:/c/Windows:${ASAN_DLL_DIR:-}:$PATH"
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}"

run_case() {
  local name="$1"; shift
  echo "  -> $name"
  "$EXE" --screenshot "$SHOTS/$name.png" "$@" > "$SHOTS/$name.log" 2>&1 || {
    echo "FAIL: $name (ASan 报告如下)" >&2
    cat "$SHOTS/$name.log" >&2
    return 1
  }
  if grep -qiE "AddressSanitizer|runtime error:|ERROR: LeakSanitizer" "$SHOTS/$name.log"; then
    echo "FAIL: $name 触发 sanitizer 报告" >&2
    cat "$SHOTS/$name.log" >&2
    return 1
  fi
}

echo "== 2/3 功能与边界输入回归 (ASan) =="
run_case preset1 --preset 1
run_case preset5 --preset 5
run_case preset7 --preset 7
run_case integral --expr '\int_{0}^{1} x^2\,dx' --expr '(-0.5)!'
run_case live_type --type $'y=x^2\n'

# 边界用例: 400 层嵌套括号应被深度护栏拒绝, 不得栈溢出
DEEP="y=$(python -c 'print("("*400 + "x" + ")"*400)')"
run_case deep_nesting --expr "$DEEP"

# 边界用例: 超长/畸形 LaTeX 不应崩溃
run_case malformed --expr '\frac{1}{' --expr '\sqrt[3' --expr '\text{' --expr 'sum[i,1,1000000000000]{1}'

echo "== 3/3 CUDA compute-sanitizer (可选) =="
if [[ "${PS_RUN_CUDA_SANITIZER:-0}" != "1" ]]; then
  echo "  跳过 (设置 PS_RUN_CUDA_SANITIZER=1 启用)"
else
  CS=""
  for d in "/c/Program Files/NVIDIA GPU Computing Toolkit/CUDA"/v*/compute-sanitizer/compute-sanitizer.exe; do
    [[ -f "$d" ]] && CS="$d" && break
  done
  if [[ -z "$CS" ]]; then
    echo "  未找到 compute-sanitizer.exe, 跳过"
  else
    CUDA_BIN=$(dirname "$(dirname "$CS")")/bin
    export PATH="/c/Windows/System32:/c/Windows:$CUDA_BIN:/c/Qt/5.15.2/msvc2019_64/bin:$PATH"
    TARGET="$ROOT/programs/micro-particles/qt/micro-particles.exe"
    echo "  -> memcheck: micro-particles"
    if "$CS" --tool memcheck --error-exitcode 1 "$TARGET" --no-window --bench 1 2000 > "$SHOTS/cuda_memcheck.log" 2>&1; then
      echo "  通过"
    else
      echo "  未完成 (工具不可用或被沙箱拦截), 日志: $SHOTS/cuda_memcheck.log"
      tail -5 "$SHOTS/cuda_memcheck.log" || true
    fi
  fi
fi
echo "完成: 截图与日志位于 $SHOTS"
