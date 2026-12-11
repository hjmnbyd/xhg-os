#!/bin/bash
# repack_noimg.sh — 发行源码包重打工具（排除 guest 盘镜像）
# 背景：2026-12-11 审计实锤 v1.71/1.73/1.74.1/1.78/1.89.26 五个公开 Release
# 均经 boot/disk2.img 携带 /aik.txt（XAIK1 加密 API 钥）+ 解密代码同包公开。
# 用法：./repack_noimg.sh <版本标签，如 v1.89.26> [源树目录]
#   源树目录缺省=../.tmp/xhg-os-rel/xhg-os-<标签>-src
# 产出：/tmp/xhg-os-<标签>-src-noimg.zip（不含 *.img，其余原样）
# 注意：重传 GitHub 属对外操作，须经用户明确授权后执行。
set -euo pipefail
TAG="${1:?用法: $0 <版本标签> [源树目录]}"
SRC="${2:-/root/workspace/.tmp/xhg-os-rel/xhg-os-${TAG}-src}"
[ -d "$SRC" ] || { echo "源树不存在: $SRC" >&2; exit 1; }
OUT="/tmp/xhg-os-${TAG}-src-noimg.zip"
cd "$(dirname "$SRC")"
zip -r -q "$OUT" "$(basename "$SRC")" -x '*.img'
echo "已生成 $OUT"
echo "镜像排除核对（应为空）："
unzip -l "$OUT" | grep '\.img' || echo "  ✓ 无 .img"
echo "密文残留终检（应为 0）："
unzip -p "$OUT" '*' 2>/dev/null | grep -c 'XAIK1' || true
