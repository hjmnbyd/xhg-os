#!/bin/sh
# v1.40：tls_test 构建——musl 静态 + mbedTLS 3.5.2
# 用法：在 os/ 下跑  sh app/build-tls.sh
# 产物：app/tls_test.static（XHG OS 版）+ app/tls_test.host（沙箱调试版）
set -e
MUSL=/root/workspace/.local/musl
MBED=/root/workspace/projects/2977790/tls-build/mbedtls
HERE=$(cd "$(dirname "$0")" && pwd)

# 根证书包 → 头文件（沙箱出口 MITM 的 Nautilus CA + ISRG Root X1，
# 前者管沙箱里 example.com 的验证，后者管真实 Let's Encrypt 链）
PEM=/root/workspace/projects/2977790/tls-build/ca_bundle.pem
{
  echo '/* 自动生成：sh app/build-tls.sh，勿手改 */'
  echo '#define CA_BUNDLE_PEM \'
  awk 'NR > 1 { printf " \\\n" } { printf "  \"%s\\n\"", $0 }' "$PEM"
  echo ''
} > "$HERE/ca_bundle.h"

CFLAGS="-Os -I$MBED/include -I$HERE -ffunction-sections -fdata-sections"
LIBS="$MBED/library/libmbedtls.a $MBED/library/libmbedx509.a $MBED/library/libmbedcrypto.a"

# 沙箱调试版（走 getaddrinfo，不给 XHGOS 宏）
$MUSL/bin/musl-gcc -DXHG_HOST $CFLAGS "$HERE/tls_test.c" $LIBS -o "$HERE/tls_test.host"
# XHG OS 版（域名解析走 500 号系统调用）
$MUSL/bin/musl-gcc -DXHGOS -static $CFLAGS "$HERE/tls_test.c" $LIBS \
  -Wl,--gc-sections -o "$HERE/tls_test.static"
strip "$HERE/tls_test.static" 2>/dev/null || true

# v1.43 第二半：ai 聊天改走内核 TLS（501 号系统调用），
# 不再链接 mbedTLS——网络全权交给内核自研密码栈
$MUSL/bin/musl-gcc -DXHGOS -static -Os -ffunction-sections -fdata-sections \
  "$HERE/ai_test.c" -Wl,--gc-sections -o "$HERE/ai.static"
strip "$HERE/ai.static" 2>/dev/null || true
ls -la "$HERE/tls_test.host" "$HERE/tls_test.static" "$HERE/ai.static"
