#!/bin/sh
# ssh_restore.sh —— 沙箱重启后恢复 GitHub SSH 认证（19:23 班落地）
# 背景：ssh 按 passwd home=/root 读 ~/.ssh/config，而 /root 在重启后清空——
#       config 与 known_hosts 丢失 → git 认证无钥可 offer → doubao_watch.sh 全体失效。
#       钥本体在持久盘（/root/workspace/.local/ssh-keys/ 与 /root/workspace/.ssh/）不受影响。
# 用法: sh /root/workspace/projects/2977790/os/ssh_restore.sh（env_restore.sh 会自动调用）
set -e
mkdir -p /root/.ssh && chmod 700 /root/.ssh
printf 'Host github.com\n  IdentityFile /root/workspace/.local/ssh-keys/id_ed25519\n  IdentityFile /root/workspace/.ssh/id_ed25519\n  IdentitiesOnly yes\n  UserKnownHostsFile /root/.ssh/known_hosts\n' > /root/.ssh/config
chmod 600 /root/.ssh/config
# host key：持久副本优先，缺失则现采
if [ -f /root/workspace/.ssh/known_hosts ] && [ -s /root/workspace/.ssh/known_hosts ]; then
  cp /root/workspace/.ssh/known_hosts /root/.ssh/known_hosts
else
  ssh-keyscan -t ed25519,rsa github.com > /root/.ssh/known_hosts 2>/dev/null
  cp /root/.ssh/known_hosts /root/workspace/.ssh/known_hosts
fi
# 自检
if ssh -T git@github.com 2>&1 | grep -q "successfully authenticated"; then
  echo "GitHub SSH 认证恢复通过"
else
  echo "GitHub SSH 认证自检失败，人工核查钥与网络"
  exit 1
fi
