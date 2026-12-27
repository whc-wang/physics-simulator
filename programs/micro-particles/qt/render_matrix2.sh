#!/usr/bin/env bash
# 纯渲染对照 (物理冻结, 天体数/位置完全一致)。用法: render_matrix2.sh [N] [secs]
# 不再硬编码开发机路径: 默认切到脚本所在目录 (可用 QT_DIR 覆盖)
set -euo pipefail
QT_DIR=${QT_DIR:-$(cd "$(dirname "$0")" && pwd)}
cd "$QT_DIR" || { echo "error: QT_DIR not found: $QT_DIR" >&2; exit 1; }
[[ -x ./micro-particles ]] || { echo "error: $QT_DIR/micro-particles missing or not executable (run qt/build.sh)" >&2; exit 1; }
N=${1:-100000}; SECS=${2:-4}
LOG=$(mktemp "${TMPDIR:-/tmp}/qt_render_${N}.XXXXXX.log")
LOCK_DIR="${XDG_RUNTIME_DIR:-$HOME/.cache}/physics-simulator"
if [[ -L "$LOCK_DIR" ]] || [[ -e "$LOCK_DIR" && ! -d "$LOCK_DIR" ]]; then
  echo "error: lock dir is not a real directory: $LOCK_DIR" >&2; exit 1
fi
mkdir -p "$LOCK_DIR"
chmod 700 "$LOCK_DIR" 2>/dev/null || true
if [[ -L "$LOCK_DIR" || "$(stat -c %u "$LOCK_DIR" 2>/dev/null || echo -1)" != "$(id -u)" ]]; then
  echo "error: lock dir not owned by current user: $LOCK_DIR" >&2; exit 1
fi
LOCK="$LOCK_DIR/qt_matrix.lock"
[[ -L "$LOCK" ]] && { echo "error: lock file is a symlink: $LOCK" >&2; exit 1; }
exec 9>"$LOCK"; flock -n 9 || { echo "error: another render_matrix2 is running" >&2; exit 1; }
: > "$LOG"
run() {
  local tag="$1"; shift
  local out
  # pipefail + grep 无匹配会失败, 不再把缺失二进制/启动报错静默吞成空结果
  if ! out=$(timeout 120 stdbuf -o0 ./micro-particles --bench "$N" "$SECS" --nophys "$@" 2>&1 |
             grep -E "^BENCH|^CUDA|^interop" | tail -2) || [[ "$out" != *BENCH* ]]; then
    echo "error: render matrix run '$tag' produced no BENCH output" >&2
    exit 1
  fi
  { printf '%-12s %s\n%s\n' "$tag" "$*" "$out"; } >> "$LOG"
}
trap 'exec 9>&-' EXIT
run "q8"         --quad 8
run "q5"         --quad 5
run "q3"         --quad 3
run "q2"         --quad 2
run "q20"        --quad 20
run "q8_nocull"  --quad 8 --nocull
run "q8_oldglow" --quad 8 --oldglow
run "q8_sprite"  --quad 8 --sprite
run "q8_staging" --quad 8 --staging
run "q8_r07"     --quad 8 --rscale 0.7
run "q8_r05"     --quad 8 --rscale 0.5
run "q5_r07"     --quad 5 --rscale 0.7
run "z6_cull"    --quad 8 --zoom 6
run "z6_nocull"  --quad 8 --zoom 6 --nocull
echo "DONE n=$N" >> "$LOG"
