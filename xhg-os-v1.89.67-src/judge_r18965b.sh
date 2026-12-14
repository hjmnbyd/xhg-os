#!/bin/bash
# r18965b 六轮判读：心跳尾/洪流/Triple/rxg/dma 一遍过
cd /root/workspace/projects/2977790/os/ff_case_logs
for i in 1 2 3 4 5 6; do
  S=hunt1G_r18965b_${i}_serial.log
  [ -f "$S" ] || { echo "r$i: 未见产物"; continue; }
  hb=$(tr -d '\r' < "$S" | grep '\[hb\]' | tail -1 | grep -oE 't=[0-9]+s')
  flood=$(stat -c %s "$S")
  triple=$(grep -ac Triple "$S" 2>/dev/null || echo 0)
  rxg=$(tr -d '\r' < "$S" | grep -c '\[rxg\]')
  dma=$(tr -d '\r' < "$S" | grep -m1 '\[dma\]' | cut -c1-100)
  v2p=$(tr -d '\r' < "$S" | grep -c 'V2P-FAIL')
  ctx=$(stat -c %s hunt1G_r18965b_${i}_reset_ctx.log 2>/dev/null)
  echo "r$i: 末心跳=$hb serial=${flood}B Triple=$triple rxg=$rxg V2P-FAIL=$v2p ctx=${ctx}B"
  echo "     $dma"
done
