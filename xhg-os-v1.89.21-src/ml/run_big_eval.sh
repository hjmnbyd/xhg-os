#!/bin/bash
# 等训练进程结束后跑对拍
while pgrep -f "train_big[.]*$" >/dev/null 2>&1 || pgrep -x train_big >/dev/null 2>&1; do sleep 30; done
sleep 5
{
echo "=== train done, running eval $(date) ==="
for q in "看看有什么文件" "新建一个文件" "帮我写封信"; do
  echo "--- $q"
  ./infer_big model_big.bin "$q"
done
} > big_eval_result.txt 2>&1
echo "eval done $(date)" >> big_eval_result.txt
