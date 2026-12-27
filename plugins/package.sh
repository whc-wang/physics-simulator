#!/usr/bin/env bash
# 把示例插件目录打包为 .zip (顶层为 meta.json 等).
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p dist
rm -f dist/english.zip dist/zh-hans.zip dist/zh-hant.zip dist/aurora.zip
pack_dir() {
  local src="$1" out="$2"
  # 拒绝符号链接/设备/管道等特殊文件, 防止打包跟随链接收录目录外内容
  if find "$src" -type l -o \( ! -type f ! -type d \) | grep -q .; then
    echo "error: plugin dir contains symlink or special file: $src" >&2
    exit 1
  fi
  ( cd "$src" && zip -r -q -X "$out" . )
}
pack_dir examples/language-en ../../dist/english.zip
pack_dir examples/language-zh-hans ../../dist/zh-hans.zip
pack_dir examples/language-zh-hant ../../dist/zh-hant.zip
pack_dir examples/ui-aurora ../../dist/aurora.zip
echo "packaged:"
ls -la dist
