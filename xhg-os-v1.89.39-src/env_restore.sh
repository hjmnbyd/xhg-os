#!/bin/sh
# env_restore.sh —— 沙箱重置后一键恢复测试环境（战队通用）
# 用法: sh /root/workspace/projects/2977790/os/env_restore.sh
# 做三件事：①重建 /tmp/ab_img 测试镜像副本；②自检持久化 QEMU 可执行；
# ③提示长批重跑入口（配合长批抗重置改造，重跑即续）。
set -e
OS=/root/workspace/projects/2977790/os
QEMU_SH=/root/workspace/qemu-root/qemu.sh

# ① 镜像副本（已存在且尺寸一致则跳过）
mkdir -p /tmp/ab_img
for f in floppy disk2 disk3; do
  if [ ! -f "/tmp/ab_img/$f.img" ] || [ "$(stat -c%s "$OS/boot/$f.img")" != "$(stat -c%s "/tmp/ab_img/$f.img")" ]; then
    cp "$OS/boot/$f.img" "/tmp/ab_img/$f.img"
    echo "已刷新 /tmp/ab_img/$f.img"
  fi
done

# ② 持久化 QEMU 自检（不起机，只验运行时在位）
if [ -x "$QEMU_SH" ] && "$QEMU_SH" --version >/dev/null 2>&1; then
  echo "QEMU 自检通过（$QEMU_SH）"
else
  echo "QEMU 自检失败：先执行 sh /root/workspace/qemu-offline-restore.sh 再重试"
  exit 1
fi

# ③ 长批重跑提示
echo "环境就绪。长批重跑即续（setsid nohup 后台）："
echo "  例: cd $OS && setsid nohup python3 /root/workspace/.tmp/<批脚本>.py > /tmp/<批>_driver.out 2>&1 &"
echo "注意: 重跑前确认无残留 QEMU（pkill -f qemu-sys[x]tem），勿向存活 guest 补打命令。"
