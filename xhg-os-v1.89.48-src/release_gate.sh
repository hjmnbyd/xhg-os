#!/usr/bin/env bash
# release_gate.sh —— 发版前钥盘/镜像泄露终检（XHG OS）
# 用法: ./release_gate.sh <待检目录或压缩包>...
#   目录: 递归扫描工作树/打包暂存区
#   .tar.gz/.zip: 解到临时目录后扫描（不解原包）
# 检查项:
#   1) 磁盘镜像文件 (*.img, *.vhd, *.raw) —— disk2.img 内含 guest 钥盘
#   2) aik.txt 独立钥盘文件（任意路径层级，含 guest 内路径名）
#   3) XAIK1 钥材料密文（区分：代码里的 "XAIK1" 标识符=允许；base64 长密文=命中）
# 退出码: 0=干净可发版；1=有命中禁止发版；2=用法错误
# 本脚本只报计数与路径，绝不回显钥材料内容。
set -u

hits=0
report=""

add_hit() { hits=$((hits+1)); report="${report}${1}
"; }

scan_dir() {
    local root="$1" f
    # 1) 镜像文件
    while IFS= read -r -d '' f; do
        add_hit "[镜像] $f"
    done < <(find "$root" -type f \( -name '*.img' -o -name '*.vhd' -o -name '*.raw' \) -print0 2>/dev/null)
    # 2) aik.txt 钥盘文件
    while IFS= read -r -d '' f; do
        add_hit "[钥盘文件] $f"
    done < <(find "$root" -type f -name 'aik.txt' -print0 2>/dev/null)
    # 3) XAIK1 密文：命中"XAIK1:" 后跟长 base64 的行（代码中裸标识符不算）
    while IFS= read -r -d '' f; do
        case "$f" in
            *.o|*.a|*.so|*.bin|*.img|*.vhd|*.raw) continue ;;
        esac
        local n
        n=$(grep -cE 'XAIK1:[A-Za-z0-9+/=]{32,}' "$f" 2>/dev/null || true)
        [ "${n:-0}" -gt 0 ] && add_hit "[XAIK1密文x${n}] $f"
    done < <(find "$root" -type f -print0 2>/dev/null)
}

scan_pkg() {
    local pkg="$1" tmp
    tmp=$(mktemp -d)
    case "$pkg" in
        *.tar.gz|*.tgz) tar -xzf "$pkg" -C "$tmp" 2>/dev/null ;;
        *.zip)           unzip -q "$pkg" -d "$tmp" 2>/dev/null ;;
        *) rm -rf "$tmp"; return 0 ;;
    esac
    scan_dir "$tmp"
    rm -rf "$tmp"
}

[ $# -ge 1 ] || { echo "用法: $0 <待检目录或.tar.gz/.zip包>..."; exit 2; }

for target in "$@"; do
    [ -e "$target" ] || { echo "跳过(不存在): $target"; continue; }
    if [ -d "$target" ]; then scan_dir "$target"; else scan_pkg "$target"; fi
done

if [ "$hits" -gt 0 ]; then
    echo "禁止发版：命中 ${hits} 处疑似钥盘/镜像泄露"
    printf '%s' "$report"
    exit 1
fi
echo "发版终检通过：无镜像/钥盘/密文命中"
exit 0
