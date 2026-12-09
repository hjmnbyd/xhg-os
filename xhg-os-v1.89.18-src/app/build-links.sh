#!/bin/sh
# v1.36：构建静态 links 文本浏览器（现成网页渲染器）→ app/links.static
# 依赖：musl 工具链（源码构建：https://musl.libc.org，configure --prefix 后 make install）
# 用法：./build-links.sh [links 源码目录]（默认 /tmp/links-2.29，已 configure 过）
set -e
SRC="${1:-/tmp/links-2.29}"
MUSL=/root/workspace/.local/musl/bin/musl-gcc
[ -x "$MUSL" ] || { echo "缺 musl-gcc（$MUSL）"; exit 1; }
if [ ! -f "$SRC/Makefile" ]; then
    echo "links 源码未配置，先配置（关闭 ssl/nls/graphics，纯文本渲染够用）"
    exit 1
fi
make -C "$SRC" CC="$MUSL -static" -j4
strip "$SRC/links"
cp "$SRC/links" "$(dirname "$0")/links.static"
echo "完成：$(wc -c < "$(dirname "$0")/links.static") 字节 → app/links.static"
