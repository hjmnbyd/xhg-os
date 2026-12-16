"""qguard.py — QEMU 启动命令统一出口（内存工况守卫 v2）。

12-09 13:33 班实测裁定（详见 debug-notes v1.89.15 节）：
- 128M 铁律只适用于**内核调试**（KASLR 窗口 64~128MB，超配失真）；
- **火狐 M6b 压测必须 -m 1G**：B 区（库/堆空间，0x8000000 起，恒等映射）
  自 v1.79 起只在 -m 1G 及以上启用，128M 下空转——ld.so 装第一个必需库
  即拿到垃圾内容 exit 127（128M 复跑 2/2 确定性复现），走不到任何 GUI 场景。
  据此：巡查分身两次 1G「超配」记过平反，属铁律适用范围误判。

用法：
    from qguard import qemu_cmd
    subprocess.run(qemu_cmd(smp=1, serial=SER), shell=True, cwd=OS)            # 内核调试 128M
    subprocess.run(qemu_cmd(smp=1, serial=SER, firefox=True), shell=True, cwd=OS)  # 火狐压测 1G
"""
import os

OS = '/root/workspace/projects/2977790/os'
MEM_KERNEL = '128M'   # 内核调试铁律：KASLR 窗口 64~128MB
MEM_FIREFOX = '1G'    # 火狐压测唯一合法工况：B 区 -m 1G 起用（vm.c B 区顶）

assert MEM_KERNEL.endswith('M') and int(MEM_KERNEL[:-1]) <= 128


def qemu_cmd(smp=1, serial='/tmp/xhg_serial.log', mon='/tmp/qmon_guard',
             floppy=None, disk2=None, disk3=None, log=None, firefox=False):
    """返回后台启动 QEMU 的 shell 命令串。firefox=True 时用 1G（B 区必需），
    否则 128M（内核调试铁律）。内存参数不开放任意传参，杜绝顺手超配/超低配。"""
    mem = MEM_FIREFOX if firefox else MEM_KERNEL
    floppy = floppy or f'{OS}/boot/floppy.img'
    disk2 = disk2 or f'{OS}/boot/disk2.img'
    disk3 = disk3 or f'{OS}/boot/disk3.img'
    log = log or '/tmp/qemu_guard.log'
    return (f'/usr/bin/qemu-system-x86_64 -cpu core2duo -m {mem} -smp {smp} '
            f'-drive format=raw,file={floppy} '
            f'-drive format=raw,file={disk2} '
            f'-drive format=raw,file={disk3} '
            f'-serial file:{serial} -display none '
            f'-monitor unix:{mon},server,nowait > {log} 2>&1 &')
