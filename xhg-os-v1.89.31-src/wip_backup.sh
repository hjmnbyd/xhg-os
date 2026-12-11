#!/bin/sh
# wip_backup.sh —— 战队通用：推 wip 后一键打包源码快照（夸克异地备份用）
# 用法: sh /root/workspace/projects/2977790/os/wip_backup.sh [版本号]
#   版本号缺省自动取 CHANGELOG.md 头条（如 v1.89.21）
# 产出: /root/workspace/.tmp/xhg-os-<版本>-src.zip（须 <50MB，夸克回拉上限）
# 上传: 脚本末尾会打印 quark-drive 上传命令，须作为单独一条 bash 命令执行
# 排除: 磁盘镜像/截图/大文件(>2MB)/ff_case_logs/缓存，只备源码与文档
set -e
SRC=/root/workspace/projects/2977790/os
STAGE=/root/workspace/.tmp/xhg-os-repo
VER="${1:-$(head -20 "$SRC/CHANGELOG.md" | grep -m1 -o 'v1\.[0-9.]*')}"
[ -n "$VER" ] || { echo "无法从 CHANGELOG 取版本号，请手动传入"; exit 1; }
NAME="xhg-os-${VER}-src"
DEST="$STAGE/$NAME"
rm -rf "$DEST" && mkdir -p "$DEST"
cd "$SRC"
find . -type f \
  ! -name '*.img' ! -name '*.ppm' ! -name '*.png' ! -name '*.zip' ! -name '*.log' \
  ! -path './ff_case_logs/*' ! -path './__pycache__/*' ! -name 'wip_backup.sh' \
  ! -size +2048k \
  -exec cp --parents {} "$DEST"/ \;
cd "$STAGE"
ZIP="/root/workspace/.tmp/${NAME}.zip"
rm -f "$ZIP"
zip -qr "$ZIP" "$NAME"
SIZE=$(du -k "$ZIP" | cut -f1)
echo "打包完成: $ZIP (${SIZE}KB, $(find "$DEST" -type f | wc -l) 个文件)"
if [ "$SIZE" -ge 50000 ]; then echo "警告: 超过50MB夸克回拉上限，请检查排除规则"; fi
echo "上传命令（须单独一条 bash 命令执行，勿拼接管道）:"
echo "quark-drive --connector-code quark_drive upload '$ZIP'"
