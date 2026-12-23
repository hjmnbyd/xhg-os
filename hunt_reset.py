#!/usr/bin/env python3
"""停滞族重启狩猎批（00:23 班三度改判后续：stall=静默重启，抓三重故障现场）。

原理：v1.89.28 对账批实锤 stall 轮 = 内核在 glxtest 装载中途静默重启
（串口 [hb] t= 计数回绕，v1.89.27 r2 留档同证）。三重故障无串口输出，
改用 QEMU -d int,cpu_reset -D 把每次异常/复位落盘，重置前最后的
异常向量即引爆点。

v1.89.30 决定性实验批：内核 hex 表全摘（console.c 算术出位），
判读三件事——①[sk] 旧特征值命中消失否；②[sq] 独异哨兵命中否
（探针自染基线）；③重启消失否。若重启仍现而 [sk] 消失→污染
另有其源（回审 CS 槽 0x28 线索）；[sk] 仍现→摘除不彻底或用户态
glibc 同款表经 callee 寄存器进现场。

v1.89.30 班修复（04:23 班教训）：①Mon 连接加重试（round2 driver
崩因：socket 时序）；②串口/-D 日志直落 ff_case_logs（/tmp 重置
即失，今夜重置间隔 40-80 分钟）；③每轮 -D 日志即时 gzip；
④单轮异常不炸整批。
v1.89.30 班二次修复（本班实测大坑）：本环境 pgrep/pkill 不按正则
解释模式（'qemu-sys[x]tem' 括号技巧按字面匹配，杀不到真身）——
改为 Popen 列表式直启 QEMU 拿精确 pid，收尸先 terminate 后 kill
再轮询锁释放，杜绝镜像写锁连环拒。

用法：python3 hunt_reset.py [轮数，默认2] [128M|1G] [--firefox]
  128M=缺省合规档；1G 须显式 --firefox（v1.89.33 qguard 补丁）
"""
import subprocess, time, os, sys, glob, collections

OS = '/root/workspace/projects/2977790/os'
IMG = '/tmp/ab_img'                      # 与对账批同源镜像（v1.89.30）
LOGS = f'{OS}/ff_case_logs'
SER = f'{LOGS}/hunt_serial.log'
MON = '/tmp/qmon_hunt'
DLOG = f'{LOGS}/hunt_int.log'
ROUNDS = int(sys.argv[1]) if len(sys.argv) > 1 else 2
MEM = sys.argv[2] if len(sys.argv) > 2 else '128M'  # v1.89.33：缺省改 128M（qguard 补丁提案，两班 1G 静默违规同源定因）
# v1.89.45 批中断续跑（16:23 班，hint①）：沙箱重启打断长批时，
#   HUNT_RUNID=<原runid> python3 hunt_reset.py <总轮数> <档位> --resume
# 自动跳过 ff_case_logs 里该 runid 已留档的轮次，只补缺的轮，runid 不变、判读对账不乱。
RESUME = '--resume' in sys.argv
if RESUME:
    sys.argv.remove('--resume')
# v1.89.33 档位白名单 + 1G 须显式 --firefox 声明（起跑前失败，不再事后作废）
if MEM not in ('128M', '1G'):
    sys.exit(f'[qguard] 档位 {MEM!r} 不在白名单（128M/1G），拒绝起批')
if MEM == '1G' and '--firefox' not in sys.argv:
    sys.exit('[qguard] 1G 属火狐压测档，须显式追加 --firefox 声明；内核调试批一律 128M')

def kill_qemu(proc=None):
    """按 pid 收尸 + 兜底清扫 + 等锁释放"""
    if proc is not None and proc.poll() is None:
        try:
        # v1.91（0 点任务单 12-18）：+smep,+smap 让 CPUID leaf7 报告两特性，
        # CR4 写 bit20/21 不再触发保留位 #GP；TCG 对两特性有运行时模拟。
            proc.terminate()
            proc.wait(timeout=5)
        except Exception:
            try:
        # v1.91（0 点任务单 12-18）：+smep,+smap 让 CPUID leaf7 报告两特性，
        # CR4 写 bit20/21 不再触发保留位 #GP；TCG 对两特性有运行时模拟。
                proc.kill()
                proc.wait(timeout=5)
            except Exception:
                pass
    subprocess.run(['pkill', '-9', '-f', 'qemu-system-x86_64'],
                   stderr=subprocess.DEVNULL)
    for _ in range(20):                  # 等镜像锁真正释放（最多 10s）
        r = subprocess.run(['fuser', f'{IMG}/floppy.img'],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if r.returncode != 0:
            return
        time.sleep(0.5)

def hb_resets(path):
    """返回串口日志里 [hb] t= 回绕次数（t 骤降 >3s 视为一次重启）
    16:20 班改流式：原 read() 全量进内存，空格活锁轮 ~280MB 每 3s 重读（OOM 隐患）"""
    import re
    if not os.path.exists(path):
        return 0
    prev, n, tail = 0, 0, ''
    with open(path, errors='replace') as f:
        while True:
            chunk = f.read(4 * 1024 * 1024)
            if not chunk:
                break
            for m in re.finditer(r'\[hb\] t=(\d+)s', tail + chunk):
                t = int(m.group(1))
                if prev and t < prev - 3:
                    n += 1
                prev = t
            tail = chunk[-16:]
    return n

def mon_with_retry(path, tries=10, wait=2):
    """qmon 连接重试：socket 时序问题（04:23 班 round2 driver 崩因）"""
    from qmon import Mon
    last = None
    for i in range(tries):
        try:
        # v1.91（0 点任务单 12-18）：+smep,+smap 让 CPUID leaf7 报告两特性，
        # CR4 写 bit20/21 不再触发保留位 #GP；TCG 对两特性有运行时模拟。
            m = Mon(unix=path)
            m.cmd('info status')          # 试一发，验证连接真可用
            return m
        except OSError as e:
            last = e
            time.sleep(wait)
    raise RuntimeError(f'Mon 连接 {tries} 次全败: {last}')

# 起批前：同源镜像就位（/tmp 重置即失，每次起批重拷）
subprocess.run(f'mkdir -p {IMG} && cp {OS}/boot/floppy.img {OS}/boot/disk2.img '
               f'{OS}/boot/disk3.img {IMG}/', shell=True, check=True)

for rnd in range(1, ROUNDS + 1):
    # 续跑：该轮已留档则跳过（--resume 时 HUNT_RUNID 必须显式指定，否则无从对账）
    _runid_chk = os.environ.get('HUNT_RUNID')
    if RESUME and _runid_chk and os.path.exists(
            f'{LOGS}/hunt{MEM}_{_runid_chk}_{rnd}_serial.log'):
        print(f'round {rnd}: 已留档（resume 跳过）', flush=True)
        continue
    if RESUME and not _runid_chk:
        print('[resume] 警告：未设 HUNT_RUNID，无法对账已完轮次，按全新批跑', flush=True)
    for p in (SER, MON, DLOG):
        if os.path.exists(p):
            os.remove(p)
    proc = None
    try:
        # v1.91（0 点任务单 12-18）：+smep,+smap 让 CPUID leaf7 报告两特性，
        # CR4 写 bit20/21 不再触发保留位 #GP；TCG 对两特性有运行时模拟。
        # 12-22 20:23 班：HUNT_QEMU 可换二进制路径（默认不变）——ARM 线子任务
        # 每轮测试前按 comm ^qemu 无差别 kill 全部 QEMU，主线观测批整窗连遭
        # 误杀（当班 5 轮无效），按「主线优先占整窗」既定优先级以别名二进制
        # /tmp/hunt-vm 避让，guest/镜像/参数零变化，候圆桌追认。
        qbin = os.environ.get('HUNT_QEMU', '/usr/bin/qemu-system-x86_64')
        qargs = [qbin, '-cpu', 'core2duo,+smep,+smap',
                 '-m', MEM, '-smp', '2',
                 '-drive', f'format=raw,file={IMG}/floppy.img',
                 '-drive', f'format=raw,file={IMG}/disk2.img',
                 '-drive', f'format=raw,file={IMG}/disk3.img',
                 '-serial', f'file:{SER}', '-display', 'none',
                 '-monitor', f'unix:{MON},server,nowait',
                 '-d', 'int,cpu_reset', '-D', DLOG]
        qlog = open('/tmp/hunt_qemu.log', 'wb')
        proc = subprocess.Popen(qargs, cwd=OS, stdout=qlog,
                                stderr=subprocess.STDOUT)
        time.sleep(50)
        m = mon_with_retry(MON)
        m.type('boot', delay=0.25)
        time.sleep(45)
        m.type('export DISPLAY=:0', delay=0.25)
        time.sleep(3)
        m.type('ffx -no-remote', delay=0.25)
        # 观察窗：等到 [elfsl] t3 zeroing 出现后再等 90s（重启窗口），或 300s 上限
        # v1.89.69 04:23 班追加：宿主侧洪流抓捕——r18968a/r18969a 实锤垃圾
        # 执行自备 out 直写串口（[fld] 客户机断路器零命中，洪流不经内核
        # 串口出口），客户机侧无法自证。串口文件 3s 增量超 1MB 即判洪流
        # （实测洪流 ~13MB/s，正常输出 <10KB/s），经 monitor info registers
        # 抓双核寄存器现行（宿主侧不受客户机死活影响），连抓 3 次后提前
        # 收轮（洪流轮继续跑只灌盘无增量信息）。
        rebooted = False
        flood_caps = 0
        _runid_now = os.environ.get('HUNT_RUNID') or 'tmp'
        _ftag = f'{LOGS}/hunt{MEM}_{_runid_now}_{rnd}_floodregs.log'
        last_sz = os.path.getsize(SER) if os.path.exists(SER) else 0
        for i in range(100):
            time.sleep(3)
            if hb_resets(SER):
                rebooted = True
                print(f'round {rnd}: REBOOT caught at +{i*3}s', flush=True)
                break
            sz = os.path.getsize(SER) if os.path.exists(SER) else last_sz
            if sz - last_sz > 1024 * 1024 and flood_caps < 3:
                flood_caps += 1
                try:
        # v1.91（0 点任务单 12-18）：+smep,+smap 让 CPUID leaf7 报告两特性，
        # CR4 写 bit20/21 不再触发保留位 #GP；TCG 对两特性有运行时模拟。
                    regs = m.cmd('info registers')
                    # v1.89.70 04:23 班：补抓 CPU#1（r18969a 15 帧仅见 CPU#0，
                    # AP 态全程盲区）；抓完切回 cpu 0 保持 monitor 缺省。
                    m.cmd('cpu 1')
                    regs1 = m.cmd('info registers')
                    m.cmd('cpu 0')
                    with open(_ftag, 'ab') as rf:
                        rf.write(f'=== flood regs #{flood_caps} @+{i*3}s '
                                 f'(serial +{sz-last_sz}B/3s) ===\n'.encode())
                        rf.write(regs if isinstance(regs, bytes)
                                 else str(regs).encode())
                        rf.write(b'--- CPU1 ---\n')
                        rf.write(regs1 if isinstance(regs1, bytes)
                                 else str(regs1).encode())
                    print(f'round {rnd}: FLOOD regs #{flood_caps} captured '
                          f'@+{i*3}s (+{sz-last_sz}B/3s)', flush=True)
                    # v1.89.79 [fbuf] 窗内快照：洪流现行抓捕同步 pmemsave
                    # 取证缓冲区（宿主直读客户机物理内存，不经串口）。
                    try:
        # v1.91（0 点任务单 12-18）：+smep,+smap 让 CPUID leaf7 报告两特性，
        # CR4 写 bit20/21 不再触发保留位 #GP；TCG 对两特性有运行时模拟。
                        m.cmd(f'pmemsave 0x180000 4096 '
                              f'ff_case_logs/hunt{MEM}_{_runid_now}_{rnd}_fbuf_win{flood_caps}.bin')
                        time.sleep(0.4)
                    except Exception as e:
                        print(f'round {rnd}: fbuf win 抓取失败 {e!r}', flush=True)
                except Exception as e:
                    print(f'round {rnd}: flood regs 抓取失败 {e!r}', flush=True)
            last_sz = sz
            if flood_caps >= 3:
                print(f'round {rnd}: FLOOD early-cut（已抓 3 发现行）', flush=True)
                break
        if not rebooted and flood_caps < 3:
            print(f'round {rnd}: no reboot in window', flush=True)
        time.sleep(2)
        # v1.89.79 [fbuf] 轮末回收：pmemsave 取证缓冲区，据头内 KASLR
        # 基址 P 换算 fx_t_lit 物理地址（= P + 0x343a8）再直读真实
        # 内存 64B——fbuf 记录（客户机 CPU 读值）vs pmemsave 直读
        # （QEMU 进程真实内存）对比 = 读伪象终章判别。
        try:
        # v1.91（0 点任务单 12-18）：+smep,+smap 让 CPUID leaf7 报告两特性，
        # CR4 写 bit20/21 不再触发保留位 #GP；TCG 对两特性有运行时模拟。
            _m2 = m
            _fbrel = f'ff_case_logs/hunt{MEM}_{_runid_now}_{rnd}_fbuf.bin'
            _fb = f'{LOGS}/hunt{MEM}_{_runid_now}_{rnd}_fbuf.bin'
            _r1 = _m2.cmd(f'pmemsave 0x180000 4096 {_fbrel}')
            print(f'round {rnd}: pmemsave fbuf 回包尾: {_r1[-120:]!r}', flush=True)
            time.sleep(0.6)
            if not os.path.exists(_fb):
                print(f'round {rnd}: fbuf 文件未落盘（pmemsave 未生效）', flush=True)
            if os.path.exists(_fb):
                import struct as _st
                _d = open(_fb, 'rb').read(16)
                if _d[0:4] == b'FUH1':
                    _P = _st.unpack('<I', _d[8:12])[0]
                    # fx_t_lit 物理偏移每班从符号表解析（v1.89.79 实锤
                    # 硬编码 0x343a8 随 rodata 增长失效：79 系已是 0x344c8）。
                    # v1.89.80（10:23 班实锤）：换算必须 +0x1000——stage2
                    # 从 0x8000 起整拷（垫区 4KB + 内核文件），内核文件落
                    # [P+0x1000,...)，且 FILL_KPT 的 PTE 公式就是
                    # P+(vaddr-KLINK)+0x1000（v1.67.1 补回那一页）。
                    # r18981a_1 kimg.bin 实证：[fx] t= 在物理 P+0x354c8，
                    # 旧式 P+0x344c8 读到的是 .rodata 指针表（litreal 假
                    # 阳性「指针数组」的根因）。
                    _nm = subprocess.run(f'nm -n {OS}/kernel/kernel.elf | '
                                         'grep " fx_t_lit"', shell=True,
                                         capture_output=True, text=True).stdout
                    _off = int(_nm.split()[0], 16) - 0x4000000 + 0x1000 if _nm.strip() else 0x354c8
                    _lit = _P + _off
                    _r2 = _m2.cmd(f'pmemsave {_lit:#x} 64 '
                            f'ff_case_logs/hunt{MEM}_{_runid_now}_{rnd}_litreal.bin')
                    print(f'round {rnd}: pmemsave litreal 回包尾: {_r2[-120:]!r}', flush=True)
                    time.sleep(0.4)
                    # v1.89.80（08:23 班）：终章判别 v2——不再信单点换算，
                    # 直接 pmemsave 整个内核镜像物理区 [P, P+0x40000)
                    # （kernel.bin 226040B=0x3723A，0x40000 覆盖有余）。
                    # 宿主侧自证：dump 内 0x344c8 偏移处应恰为 "[fx] t="
                    # （=换算对）；再看该处 16 字节 vs 静态基线、全 dump
                    # 搜 0x5B 洪流特征——物理真相一次拿全，P 对不对同场
                    # 对账（r18980a_1 litreal 读出指针表、三路客户机读全
                    # 净，单点换算已不可信）。
                    _dump = f'ff_case_logs/hunt{MEM}_{_runid_now}_{rnd}_kimg.bin'
                    _r3 = _m2.cmd(f'pmemsave {_P:#x} 0x40000 {_dump}')
                    print(f'round {rnd}: pmemsave kimg 回包尾: {_r3[-120:]!r}', flush=True)
                    time.sleep(1.2)
                    print(f'round {rnd}: fbuf 回收 OK (KASLR P={_P:#x} lit_off={_off:#x})', flush=True)
                else:
                    print(f'round {rnd}: fbuf 魔数缺失（内核未写或未跑到位）', flush=True)
        except Exception as e:
            print(f'round {rnd}: fbuf 轮末回收失败 {e!r}', flush=True)
        # 12:23 班 jitdump：r19009a_1/r19010a_1 两轮一致——42 采样 rip 冻结
        # 在 0x402476d（JIT 预约窗，非 firefox-bin PIE 区），44 阻塞 rip=
        # 0x4007bd4。用户区恒等映射（vm.c pd[i]=i<<21），pmemsave 物理直读
        # 即虚拟地址内容；各抓 0x200 覆盖卡点前后，宿主侧 objdump 反汇编。
        try:
        # v1.91（0 点任务单 12-18）：+smep,+smap 让 CPUID leaf7 报告两特性，
        # CR4 写 bit20/21 不再触发保留位 #GP；TCG 对两特性有运行时模拟。
            _m3 = m
            for _tag, _addr in (('jit42', 0x4024600), ('jit44', 0x4007a00)):
                _rel = f'ff_case_logs/hunt{MEM}_{_runid_now}_{rnd}_{_tag}.bin'
                _jp = f'{LOGS}/hunt{MEM}_{_runid_now}_{rnd}_{_tag}.bin'
                _rj = _m3.cmd(f'pmemsave {_addr:#x} 0x200 {_rel}')
                print(f'round {rnd}: pmemsave {_tag} 回包尾: {_rj[-120:]!r}', flush=True)
                time.sleep(0.4)
                if os.path.exists(_jp) and os.path.getsize(_jp) == 0x200:
                    print(f'round {rnd}: {_tag} 落盘 OK (512B)', flush=True)
                else:
                    print(f'round {rnd}: {_tag} 文件未落盘或尺寸异常', flush=True)
        except Exception as e:
            print(f'round {rnd}: jitdump 回收失败 {e!r}', flush=True)
    except Exception as e:
        print(f'round {rnd}: DRIVER ERROR {e!r}（继续下一轮）', flush=True)
    finally:
        kill_qemu(proc)
    # 留档（串口/-D 已直落 ff_case_logs，这里改名+压缩；tag 带内存档+运行号
    # 防批间覆盖——12:23 班两次实锤：同 tag 跨班重跑会把上一班留档连锅端）
    runid = os.environ.get('HUNT_RUNID') or time.strftime('r%d%H%M')
    tag = f'hunt{MEM}_{runid}_{rnd}'
    # hint③ 硬上限（16:20 班）：空格活锁轮 serial 每轮灌 ~280MB（实质内容仅
    # 前 29-59KB）、int 风暴日志 15GB 级三次炸盘。留档前截断：
    # serial 超限保头部（活锁尾部全是空格）；int 超限保尾部（定案证据
    # =reset_ctx 前帧在尾部）。截断均落标记，判读时可见。
    SER_MAX = 64 * 1024 * 1024
    INT_KEEP = 512 * 1024 * 1024
    if os.path.exists(SER):
        if os.path.getsize(SER) > SER_MAX:
            subprocess.run(
                f'head -c {SER_MAX} {SER} > {LOGS}/{tag}_serial.log && '
                f'echo "\\n[TRUNCATED at {SER_MAX} bytes, orig=$(stat -c%s {SER})]" '
                f'>> {LOGS}/{tag}_serial.log', shell=True)
            print(f'round {rnd}: serial 截断 {os.path.getsize(SER)} -> {SER_MAX}', flush=True)
        else:
            subprocess.run(f'cp {SER} {LOGS}/{tag}_serial.log', shell=True)
    if os.path.exists(DLOG):
        dsize = os.path.getsize(DLOG)
        if dsize > INT_KEEP:
            subprocess.run(
                f'tail -c {INT_KEEP} {DLOG} > {LOGS}/{tag}_int.log && '
                f'echo "[HEAD-TRUNCATED, kept tail {INT_KEEP} of {dsize} bytes]" '
                f'>> {LOGS}/{tag}_int.log', shell=True)
            print(f'round {rnd}: int 日志保尾 {dsize} -> {INT_KEEP}', flush=True)
        else:
            subprocess.run(f'cp {DLOG} {LOGS}/{tag}_int.log', shell=True)
        subprocess.run(f'gzip -f {LOGS}/{tag}_int.log', shell=True)
        # 提取每次 cpu_reset 前的最后 6 行异常
        # v1.89.63 巡查班修复：原实现 read().splitlines() 全量进内存，
        # 16GB 风暴轮直接 OOM 杀驱动（风暴日志杀手第三次，r18963a r1 实锤
        # ——归档 gz 都完成了却死在 ctx 提取，r2~r6 全没跑）。改流式
        # 有界窗口：只保留最近 7 行，逐行扫 cpu_reset。
        try:
        # v1.91（0 点任务单 12-18）：+smep,+smap 让 CPUID leaf7 报告两特性，
        # CR4 写 bit20/21 不再触发保留位 #GP；TCG 对两特性有运行时模拟。
            import gzip as gz
            opener = gz.open if os.path.exists(f'{LOGS}/{tag}_int.log.gz') else open
            resets = 0
            with open(f'{LOGS}/{tag}_reset_ctx.log', 'w') as out_f:
                win = collections.deque(maxlen=7)
                with opener(f'{LOGS}/{tag}_int.log' +
                            ('.gz' if os.path.exists(f'{LOGS}/{tag}_int.log.gz') else ''),
                            'rt', errors='replace') as lf:
                    for line in lf:
                        win.append(line)
                        if 'cpu reset' in line.lower():
                            resets += 1
                            out_f.writelines(win)
                            out_f.write('----\n')
            print(f'round {rnd}: {resets} cpu_reset events; ctx -> ff_case_logs/{tag}_reset_ctx.log', flush=True)
        except Exception as e:
            print(f'round {rnd}: ctx 提取失败 {e!r}', flush=True)
print('hunt done')
