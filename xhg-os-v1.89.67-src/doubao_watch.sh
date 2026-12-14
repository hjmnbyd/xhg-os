#!/usr/bin/env bash
# doubao_watch.sh —— doubao 分支值守标准动作（XHG OS 值守班用）
# 背景：豆包 2026-12-11 23:18-23:22 四笔提交把 linuxabi.c 清成占位文本，
#       提交信息与实际内容严重不符——只看 commit message 会漏检，必须看 diff。
# 用法: ./doubao_watch.sh [基准提交，默认自动取 origin/wip]
# 输出: 0=无新推送或改动干净；1=有改动（打印 diffstat，需人工判读+编译验证）；
#       2=远端不可达
# 纪律: ①本地 fetch refspec 只覆盖 main，必须显式拉 doubao（本脚本已处理）；
#       ②发现改动后必须真编译/语法检查，不许凭提交信息放行；
#       ③恢复分支属对外推送，须用户拍板授权后才执行。
set -u
cd /root/workspace/.tmp/xhg-os-repo || { echo "仓库目录不存在"; exit 2; }

if ! git ls-remote origin refs/heads/doubao >/dev/null 2>&1; then
    echo "远端不可达"; exit 2
fi

OLD_HEAD=$(git rev-parse origin/doubao 2>/dev/null || echo "none")
git fetch origin doubao:refs/remotes/origin/doubao 2>&1 | tail -1
NEW_HEAD=$(git rev-parse origin/doubao 2>/dev/null || echo "none")

BASE=${1:-$(git rev-parse origin/wip 2>/dev/null)}
if [ "$OLD_HEAD" = "$NEW_HEAD" ] && [ "$#" -eq 0 ]; then
    echo "无新推送（doubao=$NEW_HEAD）"
fi

echo "=== doubao 相对 $BASE 的改动 ==="
if git diff --quiet "$BASE" origin/doubao 2>/dev/null; then
    echo "与基准一致（干净）"
    exit 0
fi
git diff --stat "$BASE" origin/doubao | tail -20
echo "=== 判读提醒：改动文件数与删除行数异常大 = 疑似整文件替换，禁止凭提交信息放行 ==="
exit 1
