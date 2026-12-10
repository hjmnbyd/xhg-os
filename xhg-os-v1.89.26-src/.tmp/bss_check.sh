#!/bin/bash
# BSS 检查：读链接日志或 nm
nm -B kernel/kernel.elf 2>/dev/null | sort | awk '{print $1, $3}' | tail -3
