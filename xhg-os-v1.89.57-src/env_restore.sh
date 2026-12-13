#!/bin/sh
# env_restore.sh —— 沙箱重置后一键恢复测试环境（战队通用，13:23 班升级为总入口）
# 用法: sh /root/workspace/projects/2977790/os/env_restore.sh
# 做四件事：①按需恢复工具链（QEMU+nasm、gcc 全家桶，均幂等）；
# ②重建 /tmp/ab_img 测试镜像副本；③自检持久化 QEMU 可执行；
# ④提示长批重跑入口（配合长批抗重置改造，重跑即续）。
# 背景：12-12 两次沙箱重启，/tmp 测试现场全失且 nasm 缺装，各班靠人工提醒分步恢复——
#       现起本脚本即唯一入口，工具链与现场一次到位，不再依赖记忆。
set -e
OS=/root/workspace/projects/2977790/os
QEMU_SH=/root/workspace/qemu-root/qemu.sh

# ① 工具链按需恢复（幂等：已在位则跳过）
if ! command -v nasm >/dev/null 2>&1 || ! [ -x "$QEMU_SH" ] || ! "$QEMU_SH" --version >/dev/null 2>&1; then
  echo "工具链缺失，执行离线恢复（QEMU+nasm）..."
  sh /root/workspace/qemu-offline-restore.sh
fi
if ! command -v gcc >/dev/null 2>&1 || ! command -v make >/dev/null 2>&1; then
  echo "gcc/make 缺失，执行离线恢复（编译全家桶）..."
  bash /root/workspace/install_compilers_offline.sh
fi
command -v nasm >/dev/null 2>&1 && echo "nasm: $(nasm -v 2>/dev/null)"

# ①b GitHub SSH 认证恢复（/root/.ssh 重启即失，值守 doubao_watch.sh 依赖）
if ! ssh -T git@github.com 2>&1 | grep -q "successfully authenticated"; then
  echo "GitHub SSH 认证失效，恢复中..."
  sh "$OS/ssh_restore.sh"
fi

# ② 镜像副本（已存在且尺寸一致则跳过）
mkdir -p /tmp/ab_img
for f in floppy disk2 disk3; do
  if [ ! -f "/tmp/ab_img/$f.img" ] || [ "$(stat -c%s "$OS/boot/$f.img")" != "$(stat -c%s "/tmp/ab_img/$f.img")" ]; then
    cp "$OS/boot/$f.img" "/tmp/ab_img/$f.img"
    echo "已刷新 /tmp/ab_img/$f.img"
  fi
done

# ③ 持久化 QEMU 自检（不起机，只验运行时在位）
if [ -x "$QEMU_SH" ] && "$QEMU_SH" --version >/dev/null 2>&1; then
  echo "QEMU 自检通过（$QEMU_SH）"
else
  echo "QEMU 自检失败：离线恢复未生效，人工核查 /root/workspace/qemu-offline-restore.sh 输出"
  exit 1
fi

# ④ 长批重跑提示
echo "环境就绪。长批重跑即续（setsid nohup 后台）："
echo "  例: cd $OS && setsid nohup python3 /root/workspace/.tmp/<批脚本>.py > /tmp/<批>_driver.out 2>&1 &"
echo "注意: 重跑前确认无残留 QEMU（pkill -f qemu-sys[x]tem），勿向存活 guest 补打命令。"
echo "备忘: /tmp/qmon2 等 socket 属运行时产物，起机自动重建，无需备份；"
echo "      批日志/现场产物一律落 os/ff_case_logs/（持久盘），/tmp 只放可重建物。"
