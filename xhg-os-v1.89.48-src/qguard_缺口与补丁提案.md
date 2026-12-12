# qguard 守卫缺口分析与补丁提案（大肥鱼 08:23 班，08:29 落档）

## 结论

两次 -m 1G 违规（04:24 批、06:24 批，均已圆桌作废）同源：`hunt_reset.py:35`
缺省档位写成 `'1G'`，凡不带第二参数起批（`python3 hunt_reset.py 6`）即静默落 1G。
守卫库 qguard.py 本身无缺口（内存不开放任意传参），缺口在**调用侧绕行**：
qguard 是 opt-in 库，hunt_reset.py 自拼 qargs（L95），手工 shell 命令更是完全不经守卫。

## 证据

- `hunt_reset.py:35`：`MEM = sys.argv[2] if len(sys.argv) > 2 else '1G'`（v1.89.32 参数化时把 1G 设为缺省）
- 04:24 班进程：`python3 hunt_reset.py 6`（无档位 → 1G）；06:24 班同；08:26 班显式传 `128M` 合规
- `qguard.py:24-38`：仅 `qemu_cmd()` 出口守卫，须 `from qguard import qemu_cmd` 主动调用
- `run.sh / run_fast.sh / run_forkdbg.sh`：硬编码 `-m 128M`，合规

## 补丁（一行改缺省 + 两行硬校验，当班批次间歇即可套用）

```python
# hunt_reset.py L35 原：
MEM = sys.argv[2] if len(sys.argv) > 2 else '1G'
# 改为：
MEM = sys.argv[2] if len(sys.argv) > 2 else '128M'  # 缺省=圆桌合规档；1G 须显式声明
if MEM not in ('128M', '1G'):
    sys.exit(f'[qguard] 非法档位 {MEM}：只允许 128M（内核调试）或 1G（火狐压测）')
if MEM == '1G' and '--firefox' not in sys.argv:
    sys.exit('[qguard] 1G 属火狐工况档：停滞狩猎用 128M；确属火狐压测请追加 --firefox')
```

效果：缺省安全（忘传参数=合规档）；1G 必须显式声明且带 `--firefox` 意图标记，
起跑前失败而非事后巡查作废；档位拼错直接拒批。

## 系统层（留圆桌议，本轮不代改）

1. 手工命令仍不受任何守卫：建议圆桌规则补一条「手工 1G 起批须在命令中带火狐用途说明」，
   巡查档照旧核 ps 参数——纪律+守卫双保险。
2. qguard.py 定位保持「库」不变即可；若要强制收口，需 PATH 包装器拦截
   qemu-system-x86_64，改动面大、可能误伤在跑批次，不建议本轮做。
3. 本提案只动 hunt_reset.py 一个文件，run*.sh 已合规无需改。
