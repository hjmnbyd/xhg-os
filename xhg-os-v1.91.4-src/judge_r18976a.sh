#!/bin/bash
# r18976a 六轮判读：心跳尾/风暴/Triple/探针四线
cd /root/workspace/projects/2977790/os/ff_case_logs
for i in 1 2 3 4 5 6; do
  S=hunt1G_r18976a_${i}_serial.log
  [ -f "$S" ] || { echo "r$i: 未见产物"; continue; }
  hb=$(tr -d '\r' < "$S" | grep '\[hb\]' | tail -1 | grep -oE 't=[0-9]+s')
  storm=$(tr -d '\r' < "$S" | grep -c 'pf\] rip=')
  triple=$(grep -ac Triple "$S")
  ctx=$(stat -c %s hunt1G_r18976a_${i}_reset_ctx.log 2>/dev/null)
  lit=$(tr -d '\r' < "$S" | grep -m1 '\[lit\]' | cut -c1-80)
  dmp=$(tr -d '\r' < "$S" | grep -m1 '\[dmp\]' | cut -c1-80)
  aps=$(tr -d '\r' < "$S" | grep -m1 '\[aps\]' | cut -c1-80)
  map=$(tr -d '\r' < "$S" | grep -m1 '\[map\]' | cut -c1-80)
  echo "r$i: 末心跳=$hb 风暴=$storm Triple=$triple ctx=${ctx}B"
  [ -n "$lit" ] && echo "  $lit"
  [ -n "$dmp" ] && echo "  $dmp"
  [ -n "$aps" ] && echo "  $aps"
  [ -n "$map" ] && echo "  $map"
done
