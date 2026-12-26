#!/usr/bin/env bash
# 把示例插件目录打包为 .zip (顶层为 meta.json 等).
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p dist
rm -f dist/english.zip dist/zh-hans.zip dist/zh-hant.zip dist/aurora.zip
( cd examples/language-en && zip -r -q -X ../../dist/english.zip . )
( cd examples/language-zh-hans && zip -r -q -X ../../dist/zh-hans.zip . )
( cd examples/language-zh-hant && zip -r -q -X ../../dist/zh-hant.zip . )
( cd examples/ui-aurora && zip -r -q -X ../../dist/aurora.zip . )
echo "packaged:"
ls -la dist
