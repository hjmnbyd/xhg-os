# XHG Turbo X 更新记录

## V1.26 — 2026-12-24

### 全局配额改为按「不同文件」计数（FILES）

V1.23 的系统级全局配额按存活 fd 槽位计数，V1.25 又给同一文件多次 open 加了引用计数，但「重开同一个已打开文件」仍会占用全局 fd 名额，无法区分「开了 12 个不同文件」和「把同一个文件开了 12 次」。本版新增按 backing 文件（ref 表条目）计数的独立文件预算：只有打开一个当前未打开的新文件才消耗文件名额，重开已打开文件共享 ref 条目、不占新名额。

- **`kernel/xhg.h`**：版本升到 V1.26；新增 `XHG_SYS_FILES=22`（`XHG_SYS_NR_MAX` 同步）；新增 `VFS_GLOBAL_FILE_MAX=32`（默认文件预算=ref 表上限，保证既有模式不受影响）；声明 `vfs_global_files_used`、`vfs_set_file_budget`、`vfs_files_used` 与 `shell_fd_files_test/verify`。
- **`kernel/vfs.c`**：新增运行时 `vfs_file_budget`（默认 32）与 `vfs_set_file_budget`（钳制到 32）；`vfs_global_files_used()` 统计 used 的 `vfs_refs` 条目数；`vfs_files_used()` 供系统调用查询。`vfs_alloc_fd` 在全局 fd 槽位检查之后、`vfs_ref_inc` 之前：仅当 `vfs_ref_count(disk,idx)==0`（新文件）且 `vfs_global_files_used()>=vfs_file_budget` 时返回 `EMFILE(-11)`；重开已存在文件跳过该检查。
- **`kernel/syscall.c`**：新增 `XHG_SYS_FILES` 分支，返回当前打开的不同文件数。
- **`kernel/shell.c`**：新增 `XHG_AUTO_FD_FILES` 测试分支 `shell_fd_files_test()`（挂载磁盘 MFS、把文件预算降到 12、启动 u_bm）与 `shell_fd_files_verify()`（dmfs_verify、vfs_verify、vfs_ref_verify、vfs_all_free、vfs_ref_all_free 全过，读回 m.txt 比对 `X`，打印 `[flf] FILES_OK`）。
- **`kernel/user.c` / `kernel/main.c` / `build.sh`**：`XHG_AUTO_FD_FILES` 加入 AUTO 桩列表与分发，新增 `floppy_fdfiles.img` 构建分支，`PROGS=u_bm`。
- **`user/u_bm.S`**：依次开 a.txt..l.txt 共 12 个不同文件并各写 1 字节，FILES=12；第 13 个 m.txt 被拒 EMFILE(-11)；重开 a.txt 两次得 fd13/14 且 FILES 仍为 12，m.txt 再被拒；关 fd13/14 与 fd1..12 后 FILES=0，再开 m.txt 写 `X` 关闭，打印 `BM: files ok` 退出 0。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64 静态，BSS 红线通过（FD_FILES 镜像 kernel.bin 26116 字节、`__bss_end` 67870720；默认镜像 kernel.bin 39844 字节、`__bss_end` 67883008，均 < 0x4500000）。
- QEMU TCG（core2duo、128M、无 KVM）`XHG_AUTO_FD_FILES`：u_bm 打印 `BM: files ok`、exit=0，`[flf] FILES_OK`；`dmfs_verify`/`vfs_verify`/`vfs_ref_verify`/`vfs_all_free`/`vfs_ref_all_free` 全过，m.txt 读回 `X`。
- 既有模式回归全部通过：TEST、FAULT（exit=270）、WAIT、WAIT2、SEM、SEM2、SEM3、SEM4、FD_LOCK、FD_PERPROC、FD_QUOTA、FD_LIMIT、FD_GLOBAL、FD_SEEK、FD_REF、DISK、DISK_MULTI、DISK_UNLINK、DISK_USER、DISK_CONCURRENT、DISK_DEFRAG。

### 尚未完成

- `kfds` 回退表与用户进程表的统一配额（fd 槽位与不同文件两套预算尚未合并）；多进程并发写盘的真正并发分配、删除后碎片整理原子性、信号量跨通道公平性/销毁竞态、真实硬件多 CPU 回归。

## V1.25 — 2026-12-23

### 同一文件多次 open 的文件级引用计数（FDREF）

V1.24 只给每个 fd 独立偏移，没有区分「同一文件被打开多次」与「多个不同文件」。本版新增文件级引用表：同一 backing 文件（disk+idx）被多次 open 时共享一个 ref 条目，每次 open 递增、每次 close 递减，关掉一个 fd 不会让仍被其他 fd 打开的文件提前归零，为后续「按不同文件而非 fd 槽位做配额」打基础。

- **`kernel/xhg.h`**：版本升到 V1.25；新增 `XHG_SYS_FDREF=21`（`XHG_SYS_NR_MAX` 同步）；新增 `VFS_REF_MAX=32` 与 `struct vfs_ref`；声明 `vfs_ref_inc/dec/count`、`vfs_ref_release_table`、`vfs_fd_refcount`、`vfs_ref_verify`、`vfs_ref_all_free` 与 `shell_fd_ref_test/verify`。
- **`kernel/vfs.c`**：新增静态 `vfs_refs[VFS_REF_MAX]` 引用表；`vfs_ref_inc` 按 (disk,idx) 查找复用或分配新条目，`vfs_ref_dec` 归零释放；`vfs_ref_count` 查当前引用数；`vfs_ref_release_table` 在进程退出时批量释放该进程表持有的引用；`vfs_fd_refcount` 供系统调用查询。`vfs_alloc_fd` 成功分配槽位后 `vfs_ref_inc`（表满回滚返回 EMFILE），`vfs_close` 清槽前 `vfs_ref_dec`。
- **`kernel/uproc.c`**：`uproc_exit` 清表前调用 `vfs_ref_release_table`，保证进程退出时引用表平衡。
- **`kernel/syscall.c`**：新增 `XHG_SYS_FDREF` 分支，`a1=fd` 返回该 fd 背后文件的引用数，非法/已关闭 fd 返回 EINVAL。
- **`kernel/shell.c`**：新增 `XHG_AUTO_FD_REF` 测试分支 `shell_fd_ref_test()`（挂载磁盘 MFS、启动 u_bl）与 `shell_fd_ref_verify()`（dmfs_verify、vfs_verify、vfs_ref_verify、vfs_all_free、vfs_ref_all_free 后读回 r.txt 比对）。
- **`kernel/user.c` / `kernel/main.c` / `build.sh`**：`XHG_AUTO_FD_REF` 加入 AUTO 桩列表与分发，新增 `floppy_fdref.img` 构建分支，`PROGS=u_bl`。
- **`user/u_bl.S`**：建 r.txt 写 10 字节，两次 open（fd1/fd2）FDREF 均为 2，各读 4 字节验证独立位置；关 fd1 后 FDREF fd2=1；关 fd2 后建 s.txt 写 1 字节、重开 FDREF=1，全部关闭后打印 `BL: ref ok` 退出 0。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64 静态，BSS 红线通过（FD_REF 镜像 kernel.bin 26136 字节、`__bss_end` 67870720；默认镜像 kernel.bin 16388 字节、`__bss_end` 67301376，均 < 0x4500000）。
- QEMU TCG（core2duo、128M、无 KVM）`XHG_AUTO_FD_REF`：u_bl 打印 `BL: ref ok`、exit=0，`[frf] REF_OK`；`dmfs_verify`/`vfs_verify`/`vfs_ref_verify`/`vfs_all_free`/`vfs_ref_all_free` 全过，r.txt 读回 `REFTEST!!!`。
- 既有模式回归全部通过：TEST、FAULT、WAIT、WAIT2、SEM、SEM2、SEM3、SEM4、FD_LOCK、FD_PERPROC、FD_QUOTA、FD_LIMIT、FD_GLOBAL、FD_SEEK、DISK、DISK_MULTI、DISK_UNLINK、DISK_USER、DISK_CONCURRENT、DISK_DEFRAG。

### 尚未完成

- 全局配额仍按 fd 槽位计数，尚未改为按「不同文件」计数（引用表已就绪，下一步可让 VFS_GLOBAL_FD_MAX 区分同文件多开）；`kfds` 回退表与用户进程表的统一配额；多进程并发写盘的真正并发分配、删除后碎片整理原子性、信号量跨通道公平性/销毁竞态、真实硬件多 CPU 回归。

## V1.24 — 2026-12-23

### 每 fd 独立文件偏移（seek / 读写位置）

V1.23 遗留：`struct vfs_fd` 只有 `used/disk/idx`，没有文件偏移，`vfs_read`/`vfs_write` 每次都从文件头 offset 0 读写，同一文件多次 open 共享同一位置，无法独立定位。本版给每个打开的 fd 加独立的读写位置，并新增原生 `seek` 系统调用。

- **`kernel/xhg.h`**：版本升到 V1.24；新增 `XHG_SYS_SEEK=20`（`XHG_SYS_NR_MAX` 同步）、`XHG_SEEK_SET/CUR/END=0/1/2`；`struct vfs_fd` 增加 `u32 pos`；声明 `vfs_seek`、`dmfs_read_at/dmfs_write_at/dmfs_entry_size`、`shell_fd_seek_test/verify`。
- **`kernel/vfs.c`**：`vfs_alloc_fd` 分配时 `pos=0`；`vfs_read`/`vfs_write` 用 `f->pos` 调 `_at` 并按返回字节推进 `pos`；新增 `vfs_seek(fd, off, whence)`（SET/CUR/END，END 用 `dmfs_entry_size`/`mfs_size` 取文件大小，`np<0` 返回 `EINVAL`）；`vfs_close` 复位 `pos`。
- **`kernel/dmfs.c`**：把 `dmfs_write` 主体抽成持锁的 `dmfs_rewrite_locked`；新增 `dmfs_read_at`（按字节偏移读，处理跨扇区首/尾）、`dmfs_write_at`（读-改-写：先把旧文件读进 `rw[4096]`，patch `[off,off+len)` 再整文件重写，返回本次写入字节数 `len` 而非重写后的文件大小）、`dmfs_entry_size`。
- **`kernel/mfs.c`**：新增 `mfs_read_at`/`mfs_write_at`/`mfs_size`，`mfs_read`/`mfs_write` 改为调用 `_at` 的包装。
- **`kernel/syscall.c`**：新增 `XHG_SYS_SEEK` 分支，`a1=fd`、`a2=offset`、`a3=whence`，返回新偏移或负错误码。
- **`kernel/shell.c`**：新增 `XHG_AUTO_FD_SEEK` 测试分支 `shell_fd_seek_test()`（挂载磁盘 MFS、启动 u_bk）与 `shell_fd_seek_verify()`（`dmfs_verify`/`vfs_verify`/`vfs_all_free` 后读回 off.txt 16 字节比对 `0123XXXX89ABCDEF`，打印 `[fsk] SEEK_OK`）。
- **`kernel/user.c` / `kernel/main.c` / `build.sh`**：`XHG_AUTO_FD_SEEK` 加入 AUTO 桩列表与分发，新增 `floppy_fdseek.img` 构建分支，`PROGS=u_bk`。
- **`user/u_bk.S`**：建 off.txt 写 16 字节；fd1 读 4 字节再读 4 字节（位置推进），SEEK 回 0 重读；开 fd2 独立读 `0123`，fd1 仍停在 offset 4 读 `4567`（两次 open 位置互不影响）；关闭后 RDWR 重开、SEEK 到 4 写 `XXXX`，重开读回 16 字节比对 `0123XXXX89ABCDEF`，成功打印 `BK: seek ok` 退出 0。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64 静态，BSS 红线通过（FD_SEEK 镜像 kernel.bin 22248 字节、`__bss_end` 67866624；默认镜像 kernel.bin 39840 字节、`__bss_end` 67883008，均 < 0x4500000）。
- QEMU TCG（core2duo、128M、无 KVM）`XHG_AUTO_FD_SEEK`：u_bk 打印 `BK: seek ok`、exit=0，`[fsk] SEEK_OK`；`dmfs_verify`/`vfs_verify`/`vfs_all_free` 全过，off.txt 读回 `0123XXXX89ABCDEF`。
- 既有模式回归全部通过：TEST、FAULT（exit=270）、WAIT、WAIT2、SEM、SEM2、SEM3、SEM4（DESTROY_WIN）、FD_LOCK、FD_PERPROC、FD_QUOTA、FD_LIMIT、FD_GLOBAL（GLOBAL_OK）、DISK（DISK_READ_OK）、DISK_MULTI（DISK_MULTI_OK）、DISK_UNLINK（DISK_UNLINK_OK）、DISK_USER（persist OK）、DISK_CONCURRENT（CONCURRENT_OK）、DISK_DEFRAG（DISK_DEFRAG_OK）。

### 尚未完成

- 同一文件多次 open 的记账区分（本版只做了每 fd 独立偏移，未区分「同一文件」与「不同文件」的配额）、`kfds` 回退表与用户进程表的统一配额；多进程并发写盘、碎片整理、信号量竞态、真实硬件多 CPU 回归。

## V1.23 — 2026-12-23

### 跨进程系统级 fd 总量配额（VFS_GLOBAL_FD_MAX=20）

V1.22 只在每个进程内部限制 fd 上限，多个进程各自开 16 个 fd 时系统总占用可以无限增长。本版新增系统级全局预算：所有进程表加上内核回退表的存活 fd 总数达到 `VFS_GLOBAL_FD_MAX=20` 后，任何进程的新 open 都返回 `EMFILE(-11)`，即使该进程自己的 per-process cap 还没满；关掉一个 fd 腾出全局槽位后，重试即可成功。

- **`kernel/xhg.h`**：版本升到 V1.23；新增 `VFS_GLOBAL_FD_MAX=20`；声明 `uproc_fd_global_used()`、`vfs_global_used()` 与 `shell_fd_global_test/verify`。
- **`kernel/uproc.c`**：新增 `uproc_fd_global_used()`，扫描 `UPROC_MAX` 个进程表汇总存活 fd 数。
- **`kernel/vfs.c`**：新增 `vfs_global_used()`（`uproc_fd_global_used()` 加上内核 `kfds` 回退表，每次分配实时扫描、不维护计数器避免漂移）；`vfs_alloc_fd` 在 per-process cap 检查之后再做全局预算检查，全局满返回 `XHG_EMFILE`。
- **`kernel/dmfs.c`**：为让全局配额测试能用 20 个不同文件支撑 20 个存活 fd，目录从 16 项扩到 32 项（`DMFS_MAX_FILES 16→32`、`DMFS_DIR_SECTORS 2→4`），位图起始扇区改为 `DMFS_BITMAP_START=1+DIR_SECTORS`，数据区 `DMFS_DATA_START=7`；`flush_bitmap`/`mount` 改用 `DMFS_BITMAP_START`，不再硬编码扇区 3。
- **`kernel/shell.c`**：新增 `XHG_AUTO_FD_GLOBAL` 测试分支 `shell_fd_global_test()`（启动 u_bi/u_bj）与 `shell_fd_global_verify()`（`dmfs_verify`/`vfs_verify`/`vfs_all_free` 后读回 a1..a10、b1..b10 种子）；defrag 前缀期望起始扇区由 5 改为 7（匹配新的数据区起点）。
- **`kernel/user.c` / `kernel/main.c` / `build.sh`**：`XHG_AUTO_FD_GLOBAL` 加入 AUTO 桩列表与分发，新增 `floppy_fdglobal.img` 构建分支，`PROGS=u_bi u_bj`。
- **`user/u_bi.S`**：持有者进程，SEM_INIT(0,0)/(1,0)，开 a1..a10 各写 'A' 后 POST sem1，阻塞等 sem0，被唤醒后关 a1..a10 退出。
- **`user/u_bj.S`**：挑战者进程，等 sem1 后开 b1..b10（全局 20），第 11 个 b11 必须返回 EMFILE(-11)；关 fd1 腾出全局槽后重试 b11 拿回 fd1，关全部 fd 后 POST sem0 唤醒 u_bi，退出 0。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64 静态，BSS 红线通过（FD_GLOBAL 镜像 kernel.bin 28640 字节、`__bss_end` 67866624；默认镜像 kernel.bin 35744 字节、`__bss_end` 67874816，均 < 0x4500000）。
- QEMU TCG（core2duo、128M、无 KVM）`XHG_AUTO_FD_GLOBAL`：u_bj 打印 `BJ: global budget done`、u_bi 打印 `BI: holder done`，两进程 exit=0，`[fdg] GLOBAL_OK`；`dmfs_verify`/`vfs_verify`/`vfs_all_free` 全过，20 个文件读回种子正确。
- 既有模式回归全部通过：FD_LIMIT（FDLIMIT_OK）、FD_QUOTA（QUOTA_OK）、FD_PERPROC（PERPROC_OK）、FD_LOCK（FDLOCK_OK）、DISK_CONCURRENT（CONCURRENT_OK）、DISK_MULTI（DISK_MULTI_OK）、DISK_DEFRAG（DISK_DEFRAG_OK）、DISK_UNLINK（DISK_UNLINK_OK）、DISK（DISK_READ_OK）、SEM4（DESTROY_WIN）、SEM3（RETRY3_OK）、SEM2（RETRY_OK）、WAIT2（TIMEOUT_OK）、FAULT（exit=270）。
- 两启动持久化（写盘后重启再校验，磁盘放本地 pmem2）：DISK_USER→DISK_USER_VERIFY（DISK_USER_PERSIST_OK）、DISK→DISK_VERIFY（DISK_PERSIST_OK）、DISK_UNLINK→DISK_UNLINK_VERIFY（DISK_UNLINK_PERSIST_OK）全部通过，验证 32 项目录新布局的挂载读回。

### 尚未完成

- 全局 fd 配额目前只统计存活槽位，未区分「同一文件多次 open」与「不同文件」，也未对内核 `kfds` 与用户表做统一的配额记账；内核上下文 `kfds` 回退表与用户进程表的统一管理仍待做。
- 多进程同时写盘的真正并发分配、删除后碎片整理与空闲段合并、信号量跨通道公平性/销毁后再初始化竞态/SEM_DESTROY 与超时同时发生边界、真实硬件多 CPU 回归。

## V1.22 — 2026-12-23

### 可配置每进程 fd 上限（set_fd_limit 系统调用 19）

V1.21 遗留的「fd 配额固定 16 槽、尚未做成可配置的每进程上限」本版补齐。此前 `vfs_alloc_fd` 只按 `VFS_MAX_FD=16` 这一硬编码上限拒绝分配，进程无法自己收紧或放宽配额；本版给每个进程加一个可设置的 `fd_limit`，并新增原生系统调用 `XHG_SYS_FD_LIMIT(19)`：`a1=0` 查询当前上限，`a1>0` 设置上限并返回旧值。

- **`kernel/xhg.h`**：版本升到 V1.22；新增 `XHG_SYS_FD_LIMIT=19`（`XHG_SYS_NR_MAX` 同步）；声明 `uproc_set_fd_limit/uproc_fd_limit/uproc_fd_used` 与 `shell_fd_limit_test/verify`。
- **`kernel/uproc.c`**：`struct uproc` 增加 `u32 fd_limit`（默认 `VFS_MAX_FD=16`），`uproc_init`/`uproc_create` 初始化；新增 `uproc_fd_used()`（统计当前进程已开 fd 数）、`uproc_fd_limit()`（内核上下文回退 16）、`uproc_set_fd_limit(lim)`：`lim>16` 返回 `XHG_ERANGE`，`lim<已开数` 返回 `XHG_EINVAL`，成功返回旧上限。
- **`kernel/vfs.c`**：`vfs_alloc_fd` 先统计已用槽数，`used >= uproc_fd_limit()` 即返回 `XHG_EMFILE`，再扫描空槽；内核上下文 `uproc_fd_limit()` 回退 16，行为与 V1.21 一致。
- **`kernel/syscall.c`**：新增 `XHG_SYS_FD_LIMIT` 分支，`a1=0` 查询、否则设置，非运行态返回 `XHG_ENOSYS`。
- **`kernel/shell.c`**：新增 `XHG_AUTO_FD_LIMIT` 测试分支 `shell_fd_limit_test()`：挂载磁盘 MFS、启动 u_bh，全部退出后 `shell_fd_limit_verify()` 跑 `dmfs_verify()` 与 `vfs_all_free()`，打印 `FDLIMIT_OK`。
- **`kernel/user.c`**：`XHG_AUTO_FD_LIMIT` 加入 AUTO 桩列表，`user_exit_halt` 调用 `shell_fd_limit_verify()`。
- **`kernel/main.c` / `build.sh`**：新增 `XHG_AUTO_FD_LIMIT` 分发、`floppy_fdlimit.img` 构建分支与 `PROGS=u_bh` 嵌入列表。
- **`user/u_bh.S`**：查询默认 16 → 设 4 → 开 l1..l4 得 fd 1..4 各写 1 字节 → 第 5 开返回 EMFILE(-11) → 降 cap 到 3 被 EINVAL(-1) 拒 → 关 fd4 后设 3 成功（旧值 4）→ 再开被 EMFILE → 升 8（旧值 3）→ 开 l5 得 fd4 → 查询 8 → 设 17 被 ERANGE(-5) 拒 → 关 1..4 → 打印 done 退出 0。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64 静态，BSS 红线通过（默认镜像 `__bss_end` 67870720 < 0x4500000，kernel.bin 35744 字节；FD_LIMIT 镜像 kernel.bin 22072 字节，`__bss_end` 67858432）。
- QEMU TCG（core2duo、128M、无 KVM）`XHG_AUTO_FD_LIMIT`：u_bh 打印 `BH: fd limit set/query done`，exit=0，`FDLIMIT_OK`；连续两轮复跑通过。
- 既有模式回归全部通过：FD_QUOTA（QUOTA_OK）、FD_PERPROC（PERPROC_OK）、FD_LOCK（FDLOCK_OK）、DISK_CONCURRENT（CONCURRENT_OK）、DISK_MULTI（DISK_MULTI_OK）、DISK_DEFRAG（DISK_DEFRAG_OK）、DISK_UNLINK（DISK_UNLINK_OK）、DISK_USER（两启动 write/verify 持久化，第二启动打印 DISK_USER_PERSIST_OK）、SEM4（DESTROY_WIN）、SEM3（RETRY3_OK）、SEM2（RETRY_OK）、WAIT2（TIMEOUT_OK）、FAULT（exit=270）。

### 尚未完成

- 内核上下文 `kfds` 回退表与用户进程表的统一管理；fd 上限目前只在进程内生效，尚未做跨进程的系统级 fd 总量配额。
- defrag 整文件读入 RAM 的单线程搬移未处理搬移中途掉电/崩溃的原子性；多进程并发写盘的真实多 CPU 与硬件回归（当前仅 TCG 单 CPU）。
- 信号量跨通道公平性、销毁后再初始化与超时同时发生的更细竞态、SEM_DESTROY 与超时在同一 tick 的交错。

## V1.21 — 2026-12-23

### per-process fd 配额（EMFILE）与 fd 号回收复用

V1.20 遗留的「per-process fd 表满后应报 EMFILE 而非 ENOMEM、fd 号回收复用」本版补齐。此前 `vfs_alloc_fd` 扫完 16 个槽仍无空位时返回的是 `XHG_ENOMEM`（通用内存不足），语义上不准确——这是「打开文件数超过进程配额」，不是内存耗尽；同时关闭后槽位虽然会被扫描复用，但没有专门的压测验证「关掉 fd 3 再 open 能拿回 fd 3」。本版把表满错误改为 `XHG_EMFILE`（-11，too many open files），并新增配额压测程序验证 16 次 open 占满、第 17 次返回 EMFILE、关闭后槽位回收复用。

- **`kernel/xhg.h`**：新增错误码 `XHG_EMFILE = -11`（too many open files）；版本升到 V1.21；声明 `shell_fd_quota_test()` / `shell_fd_quota_verify()`。
- **`kernel/vfs.c`**：`vfs_alloc_fd` 表满时由 `XHG_ENOMEM` 改为 `XHG_EMFILE`，与 POSIX 语义一致（进程 fd 表耗尽，而非内存不足）。
- **`kernel/shell.c`**：新增 `XHG_AUTO_FD_QUOTA` 测试分支 `shell_fd_quota_test()`：挂载磁盘 MFS、启动 u_bg，全部退出后 `shell_fd_quota_verify()` 跑 `dmfs_verify()` 与 `vfs_all_free()`，打印 `QUOTA_OK`。
- **`kernel/user.c`**：`XHG_AUTO_FD_QUOTA` 加入 AUTO 桩列表，`user_exit_halt` 调用 `shell_fd_quota_verify()`。
- **`kernel/main.c` / `build.sh`**：新增 `XHG_AUTO_FD_QUOTA` 分发、`floppy_fdquota.img` 构建分支与 `PROGS=u_bg` 嵌入列表。
- **`user/u_bg.S`**：连续 open q.txt 16 次，断言返回 fd 1..16；第 17 次 open 必须返回 -11（EMFILE）；向 fd 1 写 1 字节让 q.txt 分配数据扇区（供 dmfs_verify 检查）；关闭 fd 3 后重新 open，断言复用为 fd 3；最后关闭 1..16 全部 fd 并 exit 0。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64 静态，BSS 红线通过（默认镜像 `__bss_end` 67870720 < 0x4500000），默认 kernel.bin 35744 字节；FD_QUOTA 镜像 kernel.bin 21488 字节。
- QEMU TCG（core2duo、128M、无 KVM）`XHG_AUTO_FD_QUOTA`：u_bg 打印 `BG: fd quota + reuse done`，exit=0，`QUOTA_OK`；第 17 次 open 正确返回 -11，关闭 fd 3 后重开拿回 fd 3。
- 既有模式回归全部通过：FD_PERPROC（PERPROC_OK）、FD_LOCK（FDLOCK_OK）、DISK_CONCURRENT（CONCURRENT_OK）、DISK_MULTI（DISK_MULTI_OK）、DISK_DEFRAG（DISK_DEFRAG_OK）、DISK_UNLINK（DISK_UNLINK_OK）、DISK_USER（单轮写读回 persist OK）、SEM4（DESTROY_WIN）、SEM3（RETRY3_OK）、SEM2（RETRY_OK）、WAIT2（TIMEOUT_OK）、FAULT（exit=270）。

### 尚未完成

- 内核上下文 `kfds` 回退表与用户进程表的统一管理；fd 配额目前固定 16 槽，尚未做成可配置的每进程上限。
- defrag 整文件读入 RAM 的单线程搬移未处理搬移中途掉电/崩溃的原子性；多进程并发写盘的真实多 CPU 与硬件回归（当前仅 TCG 单 CPU）。
- 信号量跨通道公平性、销毁后再初始化与超时同时发生的更细竞态、SEM_DESTROY 与超时在同一 tick 的交错。

## V1.20 — 2026-12-23

### per-process fd 表隔离

V1.19 遗留的「fd 表仍是全局共享，进程间 fd 号复用隔离留待后续」本版补齐。此前所有进程共用 `vfs.c` 里一张全局 `fds[]`，fd 号是全局编号，一个进程打开 fd 1 后，另一个进程再 open 只能拿到 fd 2，进程之间无法各自使用 fd 1；V1.19 的 cli/sti 自旋锁只解决了并发分配的竞争，没有解决 fd 号命名空间共享的语义问题。本版把 fd 表搬进每个进程的 `struct uproc`，fd 号变为进程内局部编号，两个进程可以同时持有 fd 1 而互不冲突；进程退出时只清空自己的表，backing 文件保留在磁盘上。

- **`kernel/xhg.h`**：`struct vfs_fd` 与 `VFS_MAX_FD=16` 从头文件移到公共声明；新增 `uproc_fd_table()`、`uproc_fd_verify_all()`、`uproc_fd_all_free()` 与 `shell_fd_perproc_test/verify()` 声明；版本升到 V1.20。
- **`kernel/uproc.c`**：`struct uproc` 增加 `fds[VFS_MAX_FD]` 每进程表；`uproc_init`/`uproc_create` 初始化清空，`uproc_exit` 退出时清空本进程表（backing 文件不删）；新增 `uproc_fd_table()`（内核上下文返回 NULL）、`uproc_fd_verify_all()`（遍历所有进程表，校验已用槽 backing 合法且同表内无重复 backing）、`uproc_fd_all_free()`（所有进程表均为空）。
- **`kernel/vfs.c`**：删除全局 `fds[]` 与 V1.19 的 cli/sti 自旋锁，改为 `current_table()` 取当前进程表（内核上下文回退到静态 `kfds`）；`open/read/write/close` 全部操作当前进程表；`vfs_verify`/`vfs_all_free` 委托 `uproc_fd_verify_all`/`uproc_fd_all_free` 遍历所有进程表再检查内核回退表。
- **`kernel/shell.c`**：新增 `XHG_AUTO_FD_PERPROC` 测试分支 `shell_fd_perproc_test()`，挂载磁盘 MFS 后启动 u_ba..u_bf 六个进程，各自 open 自己的文件并断言返回 fd==1（局部编号），yield 交错后写 64/32 字节种子、close；u_be 额外探测非法 fd 99（CLOSE/READ 必须返回负 EINVAL）；`shell_fd_perproc_verify()` 在全部退出后跑 `dmfs_verify`、`vfs_verify`、`vfs_all_free` 并逐文件读回比对，打印 `PERPROC_OK`。
- **`kernel/user.c`**：`XHG_AUTO_FD_PERPROC` 加入 AUTO 桩列表，`user_exit_halt` 调用 `shell_fd_perproc_verify()`。
- **`kernel/main.c` / `build.sh`**：新增 `XHG_AUTO_FD_PERPROC` 分发、`floppy_fdperproc.img` 构建分支与 `u_ba..u_bf` 嵌入列表。
- **`user/u_ba.S`..`u_bf.S`**：六个进程，open→断言 fd==1→yield→fwrite→close→exit 0；u_be 追加 fd 99 非法探测。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64 静态，BSS 红线通过（`__bss_end` 67887104 < 0x4500000），kernel.bin 46560 字节；默认镜像构建无警告。
- QEMU TCG（core2duo、128M、无 KVM）`XHG_AUTO_FD_PERPROC`：六进程全部 exit=0，a/b/c/d/e/f 六文件逐文件读回一致，`PERPROC_OK`；连续 3 次全新空白盘复跑均通过，无偶发。
- 既有模式回归全部通过：FD_LOCK（FDLOCK_OK）、DISK_CONCURRENT（CONCURRENT_OK）、DISK_MULTI（DISK_MULTI_OK）、DISK_DEFRAG（DISK_DEFRAG_OK）、DISK_UNLINK（DISK_UNLINK_OK）、DISK_USER（persist OK）、DISK（DISK_READ_OK）、SEM4（DESTROY_WIN）、SEM3（RETRY3_OK）、SEM2（RETRY_OK）、SEM（WOKEN）、WAIT2（TIMEOUT_OK）、WAIT（resumed after wake）、FAULT（exit=270）、TEST（preempt_switches=7）。

### 尚未完成

- defrag 整文件读入 RAM 的单线程搬移未处理搬移中途掉电/崩溃的原子性；多进程并发写盘的真实多 CPU 与硬件回归（当前仅 TCG 单 CPU）。
- 信号量跨通道公平性、销毁后再初始化与超时同时发生的更细竞态、SEM_DESTROY 与超时在同一 tick 的交错。
- per-process fd 表目前只在进程退出时清空，尚未做 fd 号回收复用的跨进程配额限制；内核上下文 `kfds` 回退表与用户进程表的统一管理留待后续。

## V1.19 — 2026-12-23

### 全局 fd 表加锁与并发 open/close 压测

V1.18 遗留的「全局 fd 表（`vfs.c` 的 `fds[]`）分配/释放尚未加锁，极端 tick 抢占下 fd 表竞争」本版补齐。此前 `vfs_alloc_fd` 扫描空闲槽并置位之间没有临界区，tick 抢占可能在扫描中途切走，导致两个进程拿到同一个 fd 槽；`vfs_close` 清槽与 `vfs_read/vfs_write` 取槽也存在同样的交错窗口。本版给 fd 表加 cli/sti 自旋锁，把「扫描→置位」「取槽快照」「清槽」包成原子临界区。

- **`kernel/vfs.c`**：新增 `vfs_lock()/vfs_unlock()`（cli 关中断 + 自旋等待，解锁 sti）；`vfs_alloc_fd` 在临界区内扫描并置位，`vfs_read/vfs_write` 在锁内快照 `disk/idx` 后释放再走底层读写，`vfs_close` 在锁内清槽。新增 `vfs_verify()`（已用槽的 backing 合法、无两个槽共享同一 backing）与 `vfs_all_free()`（所有槽已释放、无泄漏）。
- **`kernel/shell.c`**：新增 `XHG_AUTO_FD_LOCK` 测试分支 `shell_fd_lock_test()`，启动 u_at..u_ay 六个进程，各自 open p1..p6.txt（O_CREAT|O_WRONLY）后 yield 交错，写 64 字节种子载荷，close 后重新 O_RDONLY 打开读回，再 close 退出；`shell_fd_lock_verify()` 在全部退出后跑 `dmfs_verify`、`vfs_verify`、`vfs_all_free` 并逐文件读回比对。
- **`kernel/user.c`**：`XHG_AUTO_FD_LOCK` 加入 AUTO 桩列表，`user_exit_halt` 调用 `shell_fd_lock_verify()`。
- **`kernel/main.c` / `kernel/xhg.h` / `build.sh`**：新增 `XHG_AUTO_FD_LOCK` 分发、函数声明、版本升到 V1.19、`floppy_fdlock.img` 构建分支与 `u_at..u_ay` 嵌入列表。
- **`user/u_at.S`..`u_ay.S`**：六个并发 open/close 进程，open→yield→fwrite→close→reopen→read→close→exit 0。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64 静态，BSS 红线通过（`__bss_end` 67883008 < 0x4500000），kernel.bin 46968 字节。
- QEMU TCG（core2duo、128M、无 KVM）`XHG_AUTO_FD_LOCK`：六进程全部 exit=0，`p1..p6.txt` 逐文件读回一致，`FDLOCK_OK`；连续 3 次全新空白盘复跑均通过，无偶发。
- 既有模式回归全部 exit=0：DISK_CONCURRENT（CONCURRENT_OK）、DISK_MULTI（DISK_MULTI_OK）、DISK_DEFRAG（DISK_DEFRAG_OK）、DISK_UNLINK（DISK_UNLINK_OK）、DISK_USER（persist OK）、DISK（DISK_READ_OK）、SEM4（DESTROY_WIN）、SEM3（RETRY3_OK）、SEM2（RETRY_OK）、SEM（WOKEN）、WAIT2（TIMEOUT_OK）、WAIT（resumed after wake）、FAULT（exit=270）、TEST（preempt_switches=7）；默认镜像启动显示 V1.19 并进入 Shell。

### 尚未完成

- defrag 整文件读入 RAM 的单线程搬移未处理搬移中途掉电/崩溃的原子性；多进程并发写盘的真实多 CPU 与硬件回归（当前仅 TCG 单 CPU）。
- 信号量跨通道公平性、销毁后再初始化与超时同时发生的更细竞态、SEM_DESTROY 与超时在同一 tick 的交错。
- fd 表目前仍是全局共享（无 per-process fd 表），进程间 fd 号复用的隔离留待后续。

## V1.18 — 2026-12-23

### 多进程同时写盘的真正并发分配与磁盘 MFS 锁

V1.17 遗留的「多进程同时写盘的真正并发分配（当前为单线程顺序创建）」本版补齐。此前 `dmfs_create/dmfs_write/dmfs_unlink/dmfs_defrag` 的位图与目录更新没有临界区保护，tick 抢占可能在一次分配中途切走，导致两个进程交错改写位图/目录。本版给磁盘 MFS 的所有写操作加了 cli/sti 自旋锁，把「查目录→分配扇区→写数据→刷目录/位图/超级块」包成原子临界区，单 CPU TCG 下抢占不会再穿插进分配过程。

- **`kernel/dmfs.c`**：新增 `dmfs_lock()/dmfs_unlock()`（cli 关中断 + 自旋等待，解锁 sti）；`dmfs_create`、`dmfs_write`、`dmfs_unlink`、`dmfs_defrag` 全部在临界区内完成，所有提前返回路径（ENOMEM/EIO/ENOENT）都正确解锁。内部 helper（`dmfs_alloc_run/dmfs_free_run`）不重复加锁。
- **`kernel/shell.c`**：新增 `XHG_AUTO_DISK_CONCURRENT` 测试分支 `shell_disk_concurrent_test()`，启动 u_an..u_as 六个进程，各自 open 自己的 c1.txt..c6.txt（O_CREAT|O_WRONLY），open 后 yield 制造交错，再写固定长度载荷（64/128/256/512/1000/300 字节，全为同一种子字符），close 后退出；全部退出后 `shell_disk_concurrent_verify()` 跑 `dmfs_verify()` 并逐文件读回比对，打印 `CONCURRENT_OK`。
- **`kernel/user.c`**：`user_exit_halt()` 在 `XHG_AUTO_DISK_CONCURRENT` 下于所有进程退出后调用 `shell_disk_concurrent_verify()`；`user_launch` 桩条件加入该模式。
- **`kernel/main.c` / `kernel/xhg.h` / `build.sh`**：新增 `XHG_AUTO_DISK_CONCURRENT` 分发、函数声明、`floppy_concurrent.img` 构建分支与 `u_an..u_as` 嵌入列表；版本升到 V1.18。
- **`user/u_an.S`..`user/u_as.S`**：六个并发写进程，open→yield→fwrite→close→打印标记→exit 0。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64 静态，BSS 红线通过（`__bss_end` 67883008 < 0x4500000），kernel.bin 48608 字节。
- QEMU TCG（core2duo、128M、无 KVM）`XHG_AUTO_DISK_CONCURRENT`：六进程全部 exit=0，c1..c6 逐文件读回一致，`CONCURRENT_OK`；连续 3 次全新空白盘复跑均通过，无偶发。
- 既有模式回归全部 exit=0：DISK_MULTI（DISK_MULTI_OK）、DISK_DEFRAG（DISK_DEFRAG_OK）、DISK_UNLINK（DISK_UNLINK_OK）、DISK_USER（persist OK）、DISK（DISK_READ_OK）、SEM4/SEM3/SEM2/SEM/WAIT2/WAIT（全部进程 exit=0）、FAULT（u_e exit=270、u_a exit=0）、TEST（spin exit=0，preempt_switches=7）；默认镜像启动显示 V1.18 并进入 Shell。

### 尚未完成

- 全局 fd 表（`vfs.c` 的 `fds[]`）的分配/释放尚未加锁，当前靠 open 后 yield 的显式交错验证；极端 tick 抢占下的 fd 表竞争留待后续。
- defrag 整文件读入 RAM 的单线程搬移未处理搬移中途掉电/崩溃的原子性；多进程并发写盘的真实多 CPU 与硬件回归（当前仅 TCG 单 CPU）。
- 信号量跨通道公平性、销毁后再初始化与超时同时发生的更细竞态。

## V1.17 — 2026-12-23

### 信号量销毁/超时边界与销毁后再初始化竞态回归

V1.16 遗留的「SEM_DESTROY 与超时同时发生的边界、销毁后再初始化的并发竞态」本版补齐可在 TCG 下确定性验证的部分，并修掉一个真实语义缺口：`SEM_INIT` 重新初始化带令牌时，原先不会唤醒已阻塞在该通道上的等待者，导致「销毁后等待者重新阻塞、再初始化发令牌」的场景永远等不到。

- **`kernel/sem.c`**：`sem_init()` 新增 V1.17 唤醒逻辑——`initial > 0` 时按 FIFO 唤醒该通道上最多 `initial` 个等待者（每个唤醒者消费一个令牌），剩余令牌留给后续等待者；`initial = 0` 不唤醒。这样销毁后重新阻塞的等待者能被重新初始化的令牌唤醒。
- **`kernel/shell.c`**：新增 `XHG_AUTO_SEM4` 测试分支 `shell_sem4_test()`，启动 u_ah..u_am 六个进程。
- **`kernel/main.c` / `kernel/xhg.h` / `kernel/user.c` / `build.sh`**：新增 `XHG_AUTO_SEM4` 分发、声明、user_launch 桩与 `floppy_sem4.img` 构建分支；版本升到 V1.17。
- **`user/u_ah.S`**：`SEM_INIT(0,0)` 后 `SEM_WAIT(0,30)`，u_ai 在 tick 5 销毁，u_ah 先收到 `XHG_EDESTROY(-10)` 而非超时，打印 `AH: DESTROY_WIN`。
- **`user/u_ai.S`**：tick 5 调 `SEM_DESTROY(0)`，打印 `AI: DESTROY`。
- **`user/u_aj.S`**：`SEM_WAIT(1,5)` 先超时返回 `XHG_ETIMEDOUT(-9)`，再在 tick 20 对空槽 `SEM_DESTROY(1)` 返回 0，打印 `AJ: TIMEOUT_WIN`。
- **`user/u_ak.S`**：先无限等待被销毁唤醒（-10），重新阻塞后被 u_am 的 `SEM_INIT(2,3)` 经唤醒路径唤醒（rax=0），打印 `AK: REINIT_WAKE`。
- **`user/u_al.S`**：tick 10 销毁 sem2；**`user/u_am.S`**：tick 15 重新初始化 sem2 带 3 令牌。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64 静态，BSS 红线通过（`__bss_end` 67883008 < 0x4500000），kernel.bin 46200 字节。
- QEMU TCG（core2duo、128M、无 KVM）`XHG_AUTO_SEM4`：AI: DESTROY、AH: DESTROY_WIN、AL: DESTROY、AM: REINIT、AK: REINIT_WAKE、AJ: TIMEOUT_WIN，六进程全部 exit=0。
- 既有模式回归全部 exit=0：SEM3（AG: RESET_OK、AE: RETRY3_OK）、SEM2（Z: RETRY_OK）、SEM（R: WOKEN、T: TIMEOUT_OK）、WAIT2、WAIT、FAULT（u_e exit=270、u_a exit=0）、DISK_DEFRAG、DISK_MULTI、DISK_UNLINK；默认镜像启动显示 V1.17 并进入 Shell。

### 尚未完成

- 多进程同时写盘的真正并发分配（当前为单线程顺序创建）；defrag 整文件读入 RAM 的单线程搬移未处理搬移中途掉电/崩溃的原子性。
- 信号量跨通道公平性（不同通道等待者的调度饥饿）、销毁后再初始化与超时同时发生的更细竞态、SEM_DESTROY 与超时在同一 tick 的交错。
- 真实硬件/多 CPU 下的回归（当前仅 TCG 单 CPU）。

## V1.16 — 2026-12-23

### 磁盘 MFS 删除后碎片整理与跨文件空闲段合并

V1.15 遗留的「删除后碎片整理与跨文件空闲段合并」本版补齐。新增 `dmfs_defrag()`：把所有已用文件按当前 start 升序排列，逐个先整文件读入 RAM 缓冲，释放旧段，再写到从数据区起点（sector 5）开始的连续前缀游标；目标游标始终不与未处理源段重叠，移动安全。压缩完成后清空位图并按新前缀重建，`dmfs_next_free` 置为压缩尾，随后 flush 目录、位图和超级块。整理后已用扇区连成一个连续前缀，空闲空间合并为尾部一整段，新文件直接落在尾部。

- **`kernel/dmfs.c`**：新增 `dmfs_defrag()`（插入排序按 start 升序、整文件读入再搬移、位图重建、flush）。
- **`kernel/shell.c`**：新增 `XHG_AUTO_DISK_DEFRAG` 测试分支 `shell_disk_defrag_test()`：建 m1..m6（16/512/1000/300/2048/700 字节）写读校验，删 m2、m5 留洞，跑 `dmfs_defrag()`，校验幸存者 m1/m3/m4/m6 从 sector 5 起连续前缀无空洞、搬移后读回正确，再建 m8（1024 字节）确认落在压缩尾之后。
- **`kernel/main.c`**：新增 `XHG_AUTO_DISK_DEFRAG` 分发。
- **`kernel/xhg.h`**：版本升到 V1.16，声明 `dmfs_defrag`、`shell_disk_defrag_test`。
- **`build.sh`**：新增 `XHG_AUTO_DISK_DEFRAG` 分支（`floppy_defrag.img`）。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64 静态，BSS 红线通过（`__bss_end` 67887104 < 0x4500000），kernel.bin 39840 字节落在引导扇区 64KB 读窗口内。
- QEMU TCG（core2duo、128M、无 KVM）全量回归：
  - `XHG_AUTO_DISK_DEFRAG`：UNLINK_OK、DEFRAG_OK、PREFIX_OK end=11、SURVIVORS_OK、m8 start=11 tail、DISK_DEFRAG_OK。
  - `XHG_AUTO_DISK_MULTI`：VERIFY_OK、UNLINK_OK、SURVIVORS_OK、DISK_MULTI_OK。
  - `XHG_AUTO_SEM3`：AG: RESET_OK、AE: RETRY3_OK，五进程 exit=0；`XHG_AUTO_SEM2`：Z: RETRY_OK，七进程 exit=0；`XHG_AUTO_SEM`：R: WOKEN、T: TIMEOUT_OK，六进程 exit=0。
  - `XHG_AUTO_WAIT2`：I: TIMEOUT_OK，六进程 exit=0；`XHG_AUTO_WAIT`：G/H 唤醒退出 exit=0。
  - `XHG_AUTO_FAULT`：u_e vector=14 error=5 exit=270，u_a exit=0；`XHG_AUTO_TEST`：preempt_switches=7。
  - `XHG_AUTO_DISK`：DISK_READ_OK；`XHG_AUTO_DISK_USER`：persist OK；`XHG_AUTO_DISK_UNLINK`：A_UNLINK_OK/REUSE_OK/DISK_UNLINK_OK。

### 尚未完成

- 多进程同时写盘的真正并发分配（当前为单线程顺序创建）；defrag 目前是整文件读入 RAM 的单线程搬移，未处理搬移中途掉电/崩溃的原子性。
- 信号量跨通道公平性、销毁后再初始化的并发竞态、SEM_DESTROY 与超时同时发生的边界。
- 真实硬件/多 CPU 下的回归（当前仅 TCG 单 CPU）。

## V1.15 — 2026-12-22

### 磁盘 MFS 多文件共存、位图记账一致性与删除复用压测

V1.14 遗留的「磁盘 MFS 多文件并发分配与目录项删除后碎片整理」本版先补齐可在 TCG 下确定性验证的部分：多文件共存、位图与目录项记账一致、删除后空间被新文件复用。

- **`kernel/dmfs.c`**：新增 `dmfs_verify()` 一致性检查——遍历目录项，校验每个已分配段都在位图中置位、任意两个文件的扇区区间不重叠、已分配扇区总数与位图置位位数相等；不一致时打印具体扇区并返回 `XHG_EIO`。新增内部 `dmfs_bitmap_used()` 统计位图置位位数。
- **`kernel/shell.c`**：新增 `XHG_AUTO_DISK_MULTI` 测试分支 `shell_disk_multi_test()`：创建 m1..m6 六个不同长度（16/512/1000/300/2048/700 字节）、不同填充种子的文件，逐个写回读校验，检查扇区区间互不重叠并跑 `dmfs_verify`；删除 m2、m5 后再次校验，再创建 m7（1024 字节）确认它落入被释放的扇区区间（复用 m5 的 4 扇区空闲段），最后确认 m1/m3/m4/m6 仍能正确读回。
- **`kernel/main.c`**：新增 `XHG_AUTO_DISK_MULTI` 分发。
- **`kernel/xhg.h`**：版本升到 V1.15，声明 `dmfs_verify`、`shell_disk_multi_test`。
- **`build.sh`**：新增 `XHG_AUTO_DISK_MULTI` 分支（`floppy_multi.img`）。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64 静态，BSS 红线通过（`__bss_end` 67878912 < 0x4500000），kernel.bin 35744 字节落在引导扇区 64KB 读窗口内。
- QEMU TCG（core2duo、128M、无 KVM）全量回归：
  - `XHG_AUTO_DISK_MULTI`：m1..m6 写读一致、VERIFY_OK、UNLINK_OK、m7 复用 start=10、SURVIVORS_OK、DISK_MULTI_OK。
  - `XHG_AUTO_SEM3`：AG: RESET_OK、AE: RETRY3_OK，五进程 exit=0；`XHG_AUTO_SEM2`：Z: RETRY_OK，七进程 exit=0；`XHG_AUTO_SEM`：Q: GOT2、R: WOKEN、T: TIMEOUT_OK，六进程 exit=0。
  - `XHG_AUTO_WAIT2`：I: TIMEOUT_OK，六进程 exit=0；`XHG_AUTO_WAIT`：G/H 唤醒退出 exit=0。
  - `XHG_AUTO_FAULT`：u_e vector=14 error=5 exit=270，u_a exit=0；`XHG_AUTO_TEST`：preempt_switches=7。
  - `XHG_AUTO_DISK`：DISK_READ_OK；`XHG_AUTO_DISK_USER`：persist OK；`XHG_AUTO_DISK_UNLINK`：A_UNLINK_OK/REUSE_OK/DISK_UNLINK_OK。

### 尚未完成

- 多进程同时写盘的真正并发分配（当前为单线程顺序创建）、删除后碎片整理与跨文件空闲段合并。
- 信号量跨通道公平性、销毁后再初始化的并发竞态、SEM_DESTROY 与超时同时发生的边界。
- 真实硬件/多 CPU 下的回归（当前仅 TCG 单 CPU）。

## V1.14 — 2026-12-22

### 信号量销毁 SEM_DESTROY、多轮超时重等压测

V1.13 遗留的「信号量销毁」与「超时后多轮重等」本版补齐。新增 SEM_DESTROY 调用，销毁时唤醒该信号量通道上的全部等待者并以 XHG_EDESTROY(-10) 恢复，随后把槽位计数清零、标记未初始化，后续 SEM_INIT 可重新使用。

- **`kernel/sem.c`**：新增 `sem_destroy(id)`，先 `uproc_wake_code(SEM_CHAN_BASE+id, 0, XHG_EDESTROY)` 唤醒全部等待者，再 `count=0 / initialized=0`；销毁未初始化信号量为无操作重置。
- **`kernel/uproc.c`**：新增 `uproc_wake_code(channel, count, code)`，按 FIFO 唤醒并把每个被唤醒者的 `frame[0]` 设为自定义恢复码（原 `uproc_wake` 改为传 0 的包装）；`count=0` 表示唤醒全部。
- **`kernel/syscall.c`**：新增 `XHG_SYS_SEM_DESTROY=18`，内核任务路径返回 `XHG_ENOSYS`。
- **`kernel/xhg.h`**：版本升到 V1.14，新增 `XHG_EDESTROY=-10`、`XHG_SYS_SEM_DESTROY=18`，`XHG_SYS_NR_MAX` 扩到 18，声明 `uproc_wake_code`、`sem_destroy`、`shell_sem3_test`。
- **`kernel/shell.c` / `kernel/main.c`**：新增 `XHG_AUTO_SEM3` 测试分支 `shell_sem3_test()`，创建 u_ac..u_ag 共 5 个进程。
- **`user/u_ac.S`**：SEM_INIT(0,0) 后无限 SEM_WAIT(0,0)，被销毁唤醒后 rax=-10，打印 `AC: DESTROYED`，exit 0。
- **`user/u_ad.S`**：自旋到 tick 30 后 SEM_DESTROY(0)，打印 `AD: DESTROY`，exit 0。
- **`user/u_ae.S`**：三轮 SEM_WAIT(1,10) 各得 -9 超时后重试，第三轮后无限等待，被 u_af 的 POST 唤醒得 0，打印 `AE: RETRY3_OK`，exit 0。
- **`user/u_af.S`**：自旋到 tick 40 后 SEM_POST(1) 唤醒 u_ae（POST 返回唤醒数 1 也算成功，仅负数为失败），打印 `AF: POST`，exit 0。
- **`user/u_ag.S`**：SEM_INIT(2,5) 后 SEM_DESTROY(2)，再 SEM_COUNT(2) 必须为 0，打印 `AG: RESET_OK`，exit 0。
- **`build.sh`**：新增 `XHG_AUTO_SEM3` 分支（`floppy_sem3.img`），仅嵌入 u_ac..u_ag。
- **`kernel/user.c`**：AUTO 模式空桩条件加入 `XHG_AUTO_SEM3`，避免未嵌入的 u_a..u_d 符号链接失败。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64 静态，BSS 红线通过（`__bss_end` 67870720 < 0x4500000）。
- QEMU TCG（core2duo、128M、无 KVM）全量回归：
  - `XHG_AUTO_SEM3`：AG: RESET_OK、AD: DESTROY、AC: DESTROYED、AF: POST、AE: RETRY3_OK，五进程全部 exit=0。
  - `XHG_AUTO_SEM2`：AA: POST2、AB: STORED2、Z: RETRY_OK，七进程 exit=0；`XHG_AUTO_SEM`：Q: GOT2、S: POST、R: WOKEN、T: TIMEOUT_OK，六进程 exit=0。
  - `XHG_AUTO_WAIT2`：M: WAKE_ALL、J: FIRST、K: SECOND、I: TIMEOUT_OK，六进程 exit=0；`XHG_AUTO_WAIT`：G/H 唤醒退出 exit=0。
  - `XHG_AUTO_FAULT`：u_e vector=14 error=5 exit=270，u_a exit=0；`XHG_AUTO_TEST`：preempt_switches=7。
  - `XHG_AUTO_DISK`：DISK_READ_OK；`XHG_AUTO_DISK_USER`：persist OK；`XHG_AUTO_DISK_UNLINK`：A_UNLINK_OK/REUSE_OK/DISK_UNLINK_OK。
  - 默认镜像启动到 shell 无异常。

### 尚未完成

- 信号量跨通道公平性、销毁后再初始化的并发竞态、SEM_DESTROY 与超时同时发生的边界。
- 真实硬件/多 CPU 下的回归（当前仅 TCG 单 CPU）。
- 磁盘 MFS 多文件并发分配与目录项删除后的碎片整理。

## V1.13 — 2026-12-21

### 信号量多令牌并发、超时后重等、存储令牌累积与 POST 计数上限

V1.12 的计数信号量只验证了「单令牌消费 + 超时」。本版补齐多令牌并发、超时后重新等待、存储令牌累积和 POST 上限，并新增 SEM_COUNT 查询调用。

- **`kernel/sem.c`**：新增 `SEM_MAX_TOKENS=1024`，`sem_post` 在令牌数已满时返回 `XHG_ERANGE(-5)`，防止失控 POST 无限累加；新增 `sem_count(id)` 返回当前令牌数（未初始化返回 0）。
- **`kernel/syscall.c`**：新增 `XHG_SYS_SEM_COUNT=17`，内核任务路径返回 `XHG_ENOSYS`。
- **`kernel/xhg.h`**：版本升到 V1.13，`XHG_SYS_NR_MAX` 扩到 17，声明 `sem_count` 与 `shell_sem2_test`。
- **`kernel/shell.c` / `kernel/main.c`**：新增 `XHG_AUTO_SEM2` 测试分支 `shell_sem2_test()`，创建 u_v..u_ab 共 7 个进程。
- **`user/u_v.S`**：SEM_INIT(0,3) 打印 `V: INIT3`；**`u_w.S`/`u_x.S`/`u_y.S`**：各 SEM_WAIT(0,0) 立即消费一个令牌，打印 `GOT1/GOT2/GOT3`。
- **`user/u_z.S`**：SEM_WAIT(0,30) 超时得 -9 后重试 SEM_WAIT(0,0)，被 u_aa 的 POST 唤醒，打印 `Z: RETRY_OK`。
- **`user/u_aa.S`**：自旋到 tick 40 后 POST(0) 唤醒 u_z；再向 sem1 存两个令牌；随后向 sem2 连续 POST 到 1024 上限，第 1025 次返回 `XHG_ERANGE`，打印 `AA: POST2`。
- **`user/u_ab.S`**：轮询 SEM_COUNT(1) 直到等于 2（带 tick 超时），再两次 SEM_WAIT(1,0) 消费，打印 `AB: STORED2`。
- **`kernel/vm.c`**：每进程页表池 `user_table_pool2` 32→128、用户物理页 64→128，容纳 7 进程。
- **`kernel/uproc.c`**：`UPROC_MAX` 6→8。
- **`build.sh`**：按测试模式只嵌入该模式实际用到的用户程序（SEM2 仅 u_v..u_ab），使 kernel.bin 落在引导扇区 64KB 读窗口内；WAIT/FAULT/SEM/WAIT2 各自只嵌入所需程序。
- **`kernel/user.c`**：AUTO 测试模式下 `user_launch` 改为空桩，避免未嵌入的 u_a..u_d 符号链接失败。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64 静态，BSS 红线通过（`__bss_end` 67887104 < 0x4500000）。
- QEMU TCG（core2duo、128M、无 KVM）全量回归：
  - `XHG_AUTO_SEM2`：V: INIT3、W/X/Y GOT1/2/3、AA: POST2、AB: STORED2、Z: RETRY_OK，七进程全部 exit=0。
  - `XHG_AUTO_SEM`：O: INIT2、P/Q GOT1/2、R: WOKEN、T: TIMEOUT_OK，六进程 exit=0。
  - `XHG_AUTO_WAIT2`：I: TIMEOUT_OK、J/K/L/M/N 全部 exit=0；`XHG_AUTO_WAIT`：G/H 唤醒退出 exit=0。
  - `XHG_AUTO_FAULT`：u_e vector=14 error=5 exit=270，u_a exit=0；`XHG_AUTO_TEST`：preempt_switches=7。
  - `XHG_AUTO_DISK`：DISK_READ_OK；`XHG_AUTO_DISK_USER`：persist OK；`XHG_AUTO_DISK_UNLINK`：A_UNLINK_OK/REUSE_OK/DISK_UNLINK_OK。
  - 默认镜像启动到 shell 无异常。

### 尚未完成

- 信号量跨通道公平性、超时后多轮重等的压测、信号量销毁（SEM_DESTROY）。
- 真实硬件/多 CPU 下的回归（当前仅 TCG 单 CPU）。
- 磁盘 MFS 多文件并发分配与目录项删除后的碎片整理。

## V1.12 — 2026-12-21

### 计数信号量：SEM_INIT(14)/SEM_WAIT(15)/SEM_POST(16)

V1.11 的 WAIT/WAKE 只做事件通道，没有「令牌计数」。本版新增计数信号量：SEM_INIT 设定初始令牌数，SEM_WAIT 有令牌时立即消费、无令牌时阻塞在信号量通道上，SEM_POST 优先唤醒 FIFO 队首等待者、无等待者时存一个令牌。阻塞/超时复用 V1.11 的 uproc_wait/uproc_wake 机制，超时到期以 `XHG_ETIMEDOUT(-9)` 恢复，可重试。

- **`kernel/sem.c`（新增）**：8 个信号量槽位，通道 100..107 与用户 WAIT/WAKE 通道隔离；`sem_init(id, initial)` 置令牌数，`sem_post(id)` 先 `uproc_wake(channel, 1)` 唤醒最老等待者，无等待者则 `count++` 存令牌，`sem_wait(frame, id, timeout)` 有令牌直接消费返回 0，否则走 `uproc_wait` 阻塞。
- **`kernel/syscall.c`**：新增 `XHG_SYS_SEM_INIT=14`、`XHG_SYS_SEM_WAIT=15`、`XHG_SYS_SEM_POST=16`；SEM_WAIT 阻塞时把返回帧交给 `xhg_syscall_next_frame` 切换，内核任务路径返回 `XHG_ENOSYS`。
- **`kernel/xhg.h`**：版本升到 V1.12，新增三个调用号与 `sem_init/sem_post/sem_wait`、`shell_sem_test` 声明；补 `shell_disk_unlink_verify` 声明消除既有隐式声明警告。
- **`kernel/shell.c` / `kernel/main.c`**：新增 `XHG_AUTO_SEM` 测试分支 `shell_sem_test()`，创建 u_o..u_t。
- **`user/u_o.S`**：SEM_INIT(0,2) 打印 `O: INIT2`；**`u_p.S`/`u_q.S`**：各消费一个令牌，打印 `P: GOT1`/`Q: GOT2`；**`u_r.S`**：阻塞后被 POST 唤醒，打印 `R: WOKEN`；**`u_s.S`**：tick 30 后 SEM_POST(0) 并伴跑到 tick 60 保持调度存活；**`u_t.S`**：SEM_WAIT(1,40) 超时返回 -9，打印 `T: TIMEOUT_OK`。
- **`build.sh`**：新增 `XHG_AUTO_SEM` 分支（`floppy_sem.img`），用户程序编译循环加入 u_o..u_t。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64 静态，BSS 红线通过（`__bss_end` 67506176 < 0x4500000）。
- QEMU TCG（core2duo、128M、无 KVM）：
  - `XHG_AUTO_SEM`：O: INIT2、P: GOT1、Q: GOT2、S: POST、R: WOKEN、T: TIMEOUT_OK，六进程全部 exit=0。
  - `XHG_AUTO_WAIT2`：I: TIMEOUT_OK、J: FIRST、K: SECOND、L: WAKE_ONE、M: WAKE_ALL，六进程 exit=0。
  - `XHG_AUTO_WAIT`：G: resumed after wake、H: wake sent，exit=0。
  - `XHG_AUTO_USER`：XHG file write OK，u_a~u_d exit=0。
  - `XHG_AUTO_FAULT`：u_e vector=14 error=5 exit=270，u_a exit=0。
  - `XHG_AUTO_TEST`：preempt_switches=7，exit=0。
  - `XHG_AUTO_DISK`：DISK_READ_OK；`XHG_AUTO_DISK_USER`：persist OK，u_f exit=0；`XHG_AUTO_DISK_UNLINK`：A_UNLINK_OK/REUSE_OK/DISK_UNLINK_OK。
  - 默认镜像启动到 shell 无异常。

### 尚未完成

- 真实硬件/多 CPU 下的回归（当前仅 TCG 单 CPU）。
- 信号量跨通道公平性、超时后重新等待的多轮重试压测。
- 磁盘 MFS 多文件并发分配与目录项删除后的碎片整理。

## V1.11 — 2026-12-21

### 通道等待 FIFO 唤醒与超时：WAIT(10) 支持 timeout，WAKE(11) 支持 wake-one

V1.10 的 WAKE 一次唤醒同通道全部 BLOCKED 进程，WAIT 也没有超时。本版补上多等待者队列与超时：WAIT 第二参数为超时 tick 数（0 = 无限等待），超时后内核以 `XHG_ETIMEDOUT(-9)` 恢复等待者；WAKE 第二参数为唤醒数量（0 = 全部，>0 只唤醒 FIFO 队首的若干等待者），被唤醒者保存帧 rax 置 0。

- **`kernel/uproc.c`**：进程结构新增 `wait_seq`（FIFO 到达序号）与 `wait_deadline`（超时截止 tick）；`uproc_wait(frame, channel, timeout)` 记录序号与截止时间；`uproc_wake(channel, count)` 先按 `wait_seq` 升序排序同通道等待者，再唤醒前 `count` 个（count=0 全唤醒），被唤醒者帧 rax=0；新增 `uproc_tick()`，每个 tick 把到期的 BLOCKED 等待者置 READY 并在保存帧写入 `XHG_ETIMEDOUT`。
- **`kernel/syscall.c`**：WAIT 透传 a2 超时，WAKE 透传 a2 唤醒数量；内核任务路径不变。
- **`kernel/proc.c`**：`irq_tick_handler` 在抢占前调用 `uproc_tick()`，超时等待者在 tick 上到期。
- **`kernel/vm.c`**：`USER_PML4_POOL` 从 4 提到 8，容纳 6 进程回归。
- **`kernel/xhg.h`**：版本升到 V1.11，新增 `XHG_ETIMEDOUT(-9)`，声明 `uproc_tick` 与 `shell_wait2_test`。
- **`kernel/shell.c` / `kernel/main.c`**：新增 `XHG_AUTO_WAIT2` 测试分支 `shell_wait2_test()`，创建 u_i（超时）、u_j/u_k（同通道等待）、u_l（wake-one）、u_m（wake-all）、u_n（tick 伴跑）。
- **`user/u_i.S`**：通道 8 等 40 tick，期望 rax=-9，打印 `I: TIMEOUT_OK`。
- **`user/u_j.S` / `u_k.S`**：通道 9 无限等待；u_l wake-one 只唤醒 u_j，u_k 留到 u_m wake-all。
- **`user/u_l.S`**：`WAKE(9, 1)` 只唤醒队首；**`user/u_m.S`**：`WAKE(9, 0)` 唤醒全部；**`user/u_n.S`**：读 tick 伴跑到 80。
- **`build.sh`**：新增 `XHG_AUTO_WAIT2` 分支（`floppy_wait2.img`），用户程序编译循环加入 u_i..u_n。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64，BSS 红线通过（`__bss_end` 67506176 < 0x4500000）。
- QEMU TCG（core2duo、128M、无 KVM）：
  - `XHG_AUTO_WAIT2`：u_l wake-one 后 u_j 先恢复（J: FIRST），u_k 仍阻塞直到 u_m wake-all（K: SECOND），u_i 超时返回 -9（I: TIMEOUT_OK），六个进程全部 exit=0。
  - `XHG_AUTO_WAIT`：u_g 被 u_h 唤醒后 resumed，两者 exit=0。
  - `XHG_AUTO_USER`：u_a~u_d 全部 exit=0，u_c 写 test.txt、u_d 读回 `XHG file write OK`。
  - `XHG_AUTO_FAULT`：u_e vector=14 error=5 exit=270，u_a exit=0。
  - `XHG_AUTO_TEST`：spin preempt_switches=7、exit=0。
  - `XHG_AUTO_DISK`：DISK_READ_OK；`XHG_AUTO_DISK_USER` 写盘 persist OK，二次启动 DISK_USER_PERSIST_OK；`XHG_AUTO_DISK_UNLINK` A_UNLINK_OK/REUSE_OK/DISK_UNLINK_OK，二次启动 DISK_UNLINK_PERSIST_OK。

### 尚未完成

- 真实硬件/多 CPU 下的回归（当前仅 TCG 单 CPU）。
- 等待队列的跨通道公平性、超时后重新等待与信号量计数。
- 磁盘 MFS 多文件并发分配与目录项删除后的碎片整理。

## V1.10 — 2026-12-21

### ring-3 用户态通道阻塞等待/唤醒：WAIT(10)/WAKE(11) 真正阻塞用户进程

V1.9 之前 WAIT/WAKE 系统调用只走内核任务的 `task_wait/task_wake`，ring-3 用户进程调用时不会真正阻塞。本版让用户进程也能在通道上阻塞等待：WAIT 保存当前 syscall 帧、置 BLOCKED 并切到下一个 READY 进程，WAKE 唤醒同通道所有 BLOCKED 进程，被唤醒者回到 READY 并在下次调度时从 WAIT 返回点恢复。

- **`kernel/uproc.c`**：新增 `UPROC_BLOCKED` 状态（4）与 `wait_channel` 字段；`uproc_wait(frame, channel)` 保存当前 syscall 帧到进程表、置 BLOCKED、记录通道，再 `uproc_pick_next` 切到下一个 READY 进程并返回其帧；无 READY 进程时回退为继续运行（避免死锁停机）。`uproc_wake(channel)` 遍历进程表，把同通道 BLOCKED 进程置回 READY 并清通道，返回唤醒数。`uproc_state_name` 增加 `blocked`。
- **`kernel/syscall.c`**：`XHG_SYS_WAIT` 在 `uproc_is_running()` 时走 `uproc_wait`，把返回帧交给 `xhg_syscall_next_frame` 切换；`XHG_SYS_WAKE` 走 `uproc_wake`；内核任务路径保留 `task_wait/task_wake`。
- **`kernel/xhg.h`**：版本升到 V1.10，声明 `uproc_wait/uproc_wake` 与 `shell_wait_test`，进程结构增加 `wait_channel`。
- **`kernel/shell.c` / `kernel/main.c`**：新增 `XHG_AUTO_WAIT` 测试分支 `shell_wait_test()`，创建 u_g（等待者）与 u_h（唤醒者）并进入调度。
- **`user/u_g.S`**：等待者，打印 `G: waiting on channel 7` 后 `WAIT(7)`，被唤醒后打印 `G: resumed after wake` 并 exit 0。
- **`user/u_h.S`**：唤醒者，打印 `H: waking channel 7` 后 `WAKE(7)`，再打印 `H: wake sent` 并 exit 0。
- **`build.sh`**：新增 `XHG_AUTO_WAIT` 构建分支（`floppy_wait.img`），用户程序编译循环加入 u_g/u_h。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64，BSS 红线通过（`__bss_end` 67461120 < 0x4500000）。
- QEMU TCG（core2duo、128M、无 KVM）：
  - `XHG_AUTO_WAIT`：u_g 打印 waiting，u_h 打印 waking/wake sent，u_g 被唤醒后打印 resumed，两者 exit=0。
  - `XHG_AUTO_USER`：u_a/u_b/u_c/u_d 全部 exit=0，u_c 写 test.txt、u_d 读回 `XHG file write OK`。
  - `XHG_AUTO_FAULT`：u_e 读 supervisor 页触发 vector=14 error=5，exit=270，同轮 u_a 正常 exit=0。
  - `XHG_AUTO_TEST`：spin worker preempt_switches=7、exit=0。
  - `XHG_AUTO_DISK`：ATA 探测、DISK_READ_OK。
  - `XHG_AUTO_DISK_USER`：u_f 写 persist.txt 并读回 `XHG disk persist OK`，exit=0。
  - `XHG_AUTO_DISK_UNLINK`：A_UNLINK_OK/REUSE_OK/DISK_UNLINK_OK。
  - 默认镜像启动到 shell 无异常。

### 尚未完成

- 真实硬件/多 CPU 下的回归（当前仅 TCG 单 CPU）。
- 通道等待的多等待者、超时与等待队列 FIFO 顺序（当前 WAKE 唤醒同通道全部 BLOCKED，无超时）。
- 磁盘 MFS 多文件并发分配与目录项删除后的碎片整理。

## V1.9 — 2026-12-21

### 独立内核 PML4：trap 入口切 CR3 到内核 PML4，出口恢复目标用户 PML4

V1.8 采用「trap 全程留在用户 PML4」的 U/S 位隔离，内核仍运行在用户地址空间。本版改为真正独立的内核 PML4：trap 入口把 CR3 切到内核 `pml4`，C 处理函数运行在真实内核地址空间；syscall 入口把当前进程的用户 PML4 高半条目拷进内核 PML4，使 handler 能解引用用户缓冲（WRITE/READ/FWRITE/OPEN 路径）；出口由 `XHG_EXIT_RESTORE` 按 `xhg_return_cr3` 恢复目标用户 PML4。

- **`kernel/vm.c`**：新增 `vm_attach_user_space(user_pml4_phys)`，把用户 PML4 的 index 1..511 条目拷进内核 `pml4`（index 0 保留内核自身 W^X 身份映射不覆盖）。用户 ELF/栈位于 0x700000000000（PML4 index 224），所以拷贝从 1 开始而非 256。
- **`kernel/isr.S`**：新增 `XHG_ENTRY_KERNEL_CR3` 宏（push rax → mov $pml4 → mov %cr3 → pop rax），在 isr/irq/syscall 三个 common 入口 `mov %rsp,%rdi` 之后、`call` 之前插入；出口沿用 V1.8 的 `XHG_EXIT_RESTORE` 按 `xhg_return_cr3` 恢复目标 PML4。
- **`kernel/syscall.c`**：`xhg_syscall_entry` 在 dispatch 前，若有运行中的用户进程则调用 `vm_attach_user_space(uproc_current_pml4())`；停留路径仍把 `xhg_return_cr3` 设为当前进程 PML4，无进程时回退内核 PML4。
- **`kernel/xhg.h`**：版本升到 V1.9，声明 `vm_attach_user_space`。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64，BSS 红线通过（`__bss_end` 67461120 < 0x4500000）。
- QEMU TCG（core2duo、128M、无 KVM）：
  - `XHG_AUTO_USER`：u_a/u_b/u_c/u_d 全部 exit=0，u_c 写 test.txt、u_d 读回（内核 PML4 下解引用用户缓冲）。
  - `XHG_AUTO_FAULT`：u_e 读 supervisor 页触发 vector=14 error=5，exit=270（0x100+14），同轮 u_a 正常 exit=0。
  - `XHG_AUTO_TEST`：spin worker ticks=77、preempt_switches=7、exit=0。
  - `XHG_AUTO_DISK`：ATA 0x496 探测、DISK_READ_OK。
  - `XHG_AUTO_DISK_USER`：u_f 写 persist.txt 并读回 `XHG disk persist OK`；二次启动 `DISK_USER_PERSIST_OK`。
  - `XHG_AUTO_DISK_UNLINK`：A_UNLINK_OK/REUSE_OK/DISK_UNLINK_OK。
  - 默认镜像启动到 shell 无异常。

### 尚未完成

- 真实硬件/多 CPU 下的回归（当前仅 TCG 单 CPU）。
- 内核 PML4 高半条目按进程切换的显式清理：当前 attach 为覆盖式拷贝，每次 syscall 入口重挂当前进程，单进程同步路径已验证；多进程并发 syscall 的条目回收留待后续。
- 磁盘 MFS 多文件并发分配与目录项删除后的碎片整理。

## V1.8 — 2026-12-20

### 用户态/内核态页表隔离：用户 PML4 内低内存 supervisor-only，trap 不切 CR3

V1.7 遗留「用户页表与内核页表完全分离、内核栈不映射进用户地址空间」。本版采用「trap 全程留在用户 PML4」的隔离模型：用户 PML4 把 0..128 MB 低内存（内核镜像、IDT/GDT/TSS、VGA、内核栈、up[] 进程表）以 2 MB 大页映射为 supervisor-only（U/S=0），ring-3 读/写这些地址直接触发 #PF；C 处理函数仍在该 PML4 内运行，可正常访问内核数据和用户缓冲。入口不再切 CR3，出口由 stub 按目标进程 PML4 恢复。

- **`kernel/vm.c`**：`vm_create_user_space` 不再复制全局 `pml4` 条目，改为在用户 PML4 内把 0..128 MB 映射为 supervisor-only 2 MB 大页（PTE_P|PTE_RW|PTE_PS，无 PTE_US）；新增 `vm_kernel_pml4_phys` 供内核任务路径兜底；删除 `vm_switch_cr3`；`pml4` 改为非静态供 stub 引用。
- **`kernel/isr.S`**：新增 `XHG_EXIT_RESTORE` 宏，仅当 `xhg_return_cr3` 非零时才写 CR3（内核任务路径置 0 跳过），在 isr/irq/syscall 三个 stub 的 iretq 前调用；宏内先 push/pop 保护被恢复的 rax，避免 CR3 加载覆盖中断返回值（这是 TEST 自旋 worker 提前退出的根因）。
- **`kernel/uproc.c`**：新增全局 `xhg_return_cr3`，`uproc_enter_first`/`uproc_preempt`/`uproc_exit`/`uproc_yield` 不再直接 `vm_switch_cr3`，改为记录目标 PML4 交给 stub 恢复；新增 `uproc_current_pml4` 供 syscall 停留路径使用。
- **`kernel/syscall.c`**：syscall 停留（exit/yield 返回 0）时把 `xhg_return_cr3` 设为当前进程 PML4，无进程时回退内核 PML4。
- **`kernel/proc.c`**：内核态 spin 任务 tick 路径把 `xhg_return_cr3` 置 0，stub 跳过 CR3 恢复，恢复 V1.7 内核任务不碰 CR3 的行为。
- **`kernel/switch.S`**：`xhg_iretq_frame` 首次进入用户进程前按 `xhg_return_cr3` 恢复 CR3，再 iretq。
- **`kernel/xhg.h`**：版本升到 V1.8，更新接口声明。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64，BSS 红线通过（`__bss_end` 约 67461120 = 0x4056000 < 0x4500000）。
- QEMU TCG（core2duo、128M、无 KVM）：
  - `XHG_AUTO_USER`：u_a/u_b/u_c/u_d 全部 exit=0，u_c 写 test.txt、u_d 读回。
  - `XHG_AUTO_FAULT`：u_e 读 supervisor 页触发 vector=14 error=5，exit=270（0x100+14），同轮 u_a 正常 exit=0。
  - `XHG_AUTO_TEST`：spin worker 到达 ticks=77、exit=0、preempt_switches=7（与 V1.7 基线一致）。
  - `XHG_AUTO_DISK_USER`：u_f 写 persist.txt 并读回 `XHG disk persist OK`；二次启动 `DISK_USER_PERSIST_OK`。
  - `XHG_AUTO_DISK_UNLINK`：A_UNLINK_OK/REUSE_OK/DISK_UNLINK_OK，二次启动 `DISK_UNLINK_PERSIST_OK`。
  - 默认镜像启动到 shell 无异常。

### 尚未完成

- 真正独立的内核 PML4：入口切到内核 PML4、出口切回用户 PML4，需要内核态用户缓冲 copyin/copyout（临时映射当前进程用户页或在用户 PML4 内拷贝）；本版是 U/S 位隔离，内核仍运行在用户 PML4。
- 内核态 spin 任务在真实硬件/多 CPU 下的回归（当前仅 TCG 单 CPU）。
- 磁盘 MFS 多文件并发分配与目录项删除后的碎片整理。

## V1.7 — 2026-12-17

### 用户程序经系统调用写盘：磁盘 MFS 接入 VFS，重启后仍在

V1.5/V1.6 的磁盘 MFS 只在 shell 测试命令里直接调用，ring-3 用户程序的 `OPEN/READ/FWRITE/CLOSE` 仍只走内存 MFS，重启即丢。本版把磁盘 MFS 接入 VFS 系统调用路径，用户程序可以像写内存文件一样把文件持久化到 ATA 磁盘。

- **`kernel/vfs.c`（重写）**：新增 16 项 fd 表，每个 fd 记录 backing 是磁盘 MFS 还是内存 MFS；`vfs_open` 在磁盘已挂载时优先走 `dmfs_lookup`/`dmfs_create`，`vfs_read`/`vfs_write`/`vfs_close` 按 fd 表分发到 `dmfs_read`/`dmfs_write` 或内存 MFS；`vfs_list` 在磁盘挂载时列磁盘目录。内存 MFS 路径行为不变。
- **`user/u_f.S`（新增）**：ring-3 磁盘持久化演示程序，`OPEN(persist.txt, O_CREAT|O_WRONLY)` → `FWRITE` 写入 `XHG disk persist OK` → `CLOSE` → 重新 `OPEN O_RDONLY` → `READ` 到栈缓冲 → `WRITE` 回显 → `CLOSE` → `exit(0)`。
- **`kernel/shell.c`**：新增 `shell_disk_user_test`（`-DXHG_AUTO_DISK_USER`，挂载磁盘后启动 u_f）与 `shell_disk_user_verify`（`-DXHG_AUTO_DISK_USER_VERIFY`，第二次启动挂载并读回 `persist.txt` 比对）。
- **`kernel/main.c` / `build.sh`**：新增 `XHG_AUTO_DISK_USER`、`XHG_AUTO_DISK_USER_VERIFY` 测试镜像 `floppy_disk_user.img` / `floppy_disk_user_verify.img`；用户程序构建循环加入 u_f。
- **`kernel/xhg.h`**：版本升到 V1.7，新增两个测试 harness 声明。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64，BSS 红线通过（`__bss_end` 67461120 < 0x4500000）。
- QEMU TCG（core2duo、128M、无 KVM，IDE 启动 + 第二块 IDE 磁盘）：
  - 写盘轮：u_f 经系统调用写 `persist.txt` 并读回 `XHG disk persist OK`，`exit=0`。
  - 持久化轮：第二次启动挂载同一磁盘，`DISK_USER_PERSIST_OK: XHG disk persist OK`。
  - 回归：`XHG_AUTO_USER` 四进程全部 exit=0、u_c 写 u_d 读回；`XHG_AUTO_FAULT` u_e exit=270、u_a exit=0；`XHG_AUTO_TEST` preempt_switches=7、exit=0；`XHG_AUTO_DISK` `DISK_READ_OK`、`DISK_PERSIST_OK`；`XHG_AUTO_DISK_UNLINK` `A_UNLINK_OK`/`REUSE_OK`/`DISK_UNLINK_OK`，`DISK_UNLINK_PERSIST_OK`；默认镜像启动到 shell 无异常。

### 尚未完成

- 用户态内存隔离进一步加固：用户页表与内核页表完全分离、内核栈不映射进用户地址空间（需 syscall/异常入口切 CR3）。
- 内核态 spin 任务在真实硬件/多 CPU 下的回归（当前仅 TCG 单 CPU）。
- 磁盘 MFS 多文件并发分配与目录项删除后的碎片整理（当前位图顺序分配，不做压缩）。

## V1.6 — 2026-12-17

### 磁盘 MFS 删除与空间回收：unlink 后扇区可复用

V1.5 的磁盘 MFS 只顺序追加分配，文件删除后扇区无法回收。本版补上目录项删除、空闲扇区位图和回收复用，并把原生 `UNLINK` 系统调用接入 VFS。

- **`kernel/dmfs.c`（重写）**：磁盘布局改为扇区 0 超级块、扇区 1–2 目录、扇区 3–4 空闲位图（2 扇区 = 8192 bit，每 bit 对应一个数据扇区）、扇区 5 起数据；超级块版本升到 2，旧格式盘自动格式化。新增 `dmfs_alloc_run`（位图扫描连续空闲扇区）、`dmfs_free_run`、`dmfs_unlink`（清目录项并把扇区还回位图）；`dmfs_write` 重写时先分配新 run、成功后再释放旧 run，避免分配失败丢数据；挂载时加载位图。
- **`kernel/mfs.c` / `kernel/vfs.c`**：内存 MFS 新增 `mfs_unlink`；`vfs_unlink` 在磁盘 MFS 已挂载时走 `dmfs_unlink`，否则走内存 MFS。
- **`kernel/syscall.c`**：新增原生调用 `XHG_SYS_UNLINK`（13），路径逐字节校验并拷进内核缓冲，与 OPEN 一致。
- **`kernel/shell.c`**：新增 `shell_disk_unlink_test`（`-DXHG_AUTO_DISK_UNLINK`）与 `shell_disk_unlink_verify`（`-DXHG_AUTO_DISK_UNLINK_VERIFY`）。前者写 `a.txt` 读回、unlink 后确认目录项消失、删除不存在文件返回 ENOENT，再写 `b.txt` 验证复用被释放的扇区；后者第二次启动确认 `a.txt` 未复活、`b.txt` 仍可读回。
- **`kernel/main.c` / `build.sh`**：新增 `XHG_AUTO_DISK_UNLINK`、`XHG_AUTO_DISK_UNLINK_VERIFY` 测试镜像 `floppy_unlink.img` / `floppy_unlink_verify.img`。
- **`kernel/xhg.h`**：版本升到 V1.6，新增 `XHG_SYS_UNLINK` 与 dmfs/vfs/mfs 接口声明。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64，BSS 红线通过（`__bss_end` 67461120 < 0x4500000）。
- QEMU TCG（core2duo、128M、无 KVM，IDE 启动 + 第二块 IDE 磁盘）：
  - 删除轮：`A_READ_OK start=5` → `A_UNLINK_OK` → `REUSE_OK start=5`（b.txt 复用 a.txt 释放的扇区）→ `DISK_UNLINK_OK`。
  - 持久化轮：第二次启动挂载同一磁盘，`a.txt` 未复活，`b.txt` 读回 `XHG delete test B`，`DISK_UNLINK_PERSIST_OK`。
  - 回归：`XHG_AUTO_USER` 四进程全部 exit=0、u_c 写 u_d 读回；`XHG_AUTO_FAULT` u_e exit=270、u_a exit=0；`XHG_AUTO_TEST` preempt_switches=7、exit=0；`XHG_AUTO_DISK` 写读 `DISK_READ_OK`、`DISK_PERSIST_OK`；默认镜像启动到 shell 无异常。

### 尚未完成

- 用户态内存隔离进一步加固：用户页表与内核页表完全分离、内核栈不映射进用户地址空间。
- 内核态 spin 任务在真实硬件/多 CPU 下的回归（当前仅 TCG 单 CPU）。
- 磁盘 MFS 多文件并发分配与目录项删除后的碎片整理（当前位图顺序分配，不做压缩）。

## V1.5 — 2026-12-16

### ATA PIO 驱动 + 磁盘 MFS：文件落到磁盘，重启后仍在

V1.4 遗留「镜像内 MFS 文件布局（需 ATA PIO 驱动 + 磁盘文件系统）」。此前 MFS 只存在于内存，重启即丢。本版新增 ATA PIO 驱动和磁盘版 MFS，把文件写到第二块 IDE 磁盘的扇区上，第二次启动挂载同一磁盘即可读回。

- **`kernel/ata.c`（新增）**：LBA28 PIO 驱动，`ata_probe` 用 IDENTIFY DEVICE 探测主/从盘，`ata_read_sectors`/`ata_write_sectors` 轮询 BSY/DRQ 读写扇区，写后发 FLUSH CACHE；无 DMA。
- **`kernel/dmfs.c`（新增）**：磁盘 MFS 布局——扇区 0 超级块（magic `XHGMFS1`、版本、文件数、下一个空闲数据扇区），扇区 1–2 目录（16 个 64 字节条目），扇区 3 起连续分配数据区。`dmfs_mount` 读到合法 magic 则加载目录，空白盘自动格式化；`dmfs_create/write/read` 落盘并回写目录与超级块。
- **`kernel/shell.c`**：新增 `shell_disk_test`（`-DXHG_AUTO_DISK`）与 `shell_disk_verify`（`-DXHG_AUTO_DISK_VERIFY`）。前者探测 0x170 从盘、挂载、写 `disk.txt` 并读回比对；后者在第二次启动时挂载同一磁盘、读回 `disk.txt` 验证持久化。
- **`kernel/main.c` / `build.sh`**：新增 `XHG_AUTO_DISK`、`XHG_AUTO_DISK_VERIFY` 测试镜像 `floppy_disk.img` / `floppy_disk_verify.img`。
- **`kernel/xhg.h`**：版本升到 V1.5，新增 `XHG_EIO` 与 ata/dmfs 接口声明。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64，BSS 红线通过（`__bss_end` 67452928 < 0x4500000）。
- QEMU TCG（core2duo、128M、无 KVM，IDE 启动 + 第二块 IDE 磁盘）：
  - 写盘轮：`ata_probe` 命中 0x170，`dmfs_mount` 格式化空白盘，写 `disk.txt`（`XHG disk write OK`）并读回，`DISK_READ_OK`；磁盘镜像偏移 0x600（扇区 3）可见写入字节。
  - 持久化轮：第二次启动挂载同一磁盘，`dmfs_lookup` 找到 `disk.txt` 并读回，`DISK_PERSIST_OK`。
  - 回归：`XHG_AUTO_USER` 四进程全部 exit=0、u_c 写 u_d 读回 `XHG file write OK`；`XHG_AUTO_FAULT` u_e exit=270、u_a exit=0；`XHG_AUTO_TEST` preempt_switches=7、exit=0；默认镜像启动到 shell 无异常。

### 尚未完成

- 用户态内存隔离进一步加固：用户页表与内核页表完全分离、内核栈不映射进用户地址空间。
- 内核态 spin 任务在真实硬件/多 CPU 下的回归（当前仅 TCG 单 CPU）。
- 磁盘 MFS 的目录项删除/回收与多文件并发分配（当前顺序分配、不回收）。

## V1.4 — 2026-12-16

### ring-3 故障隔离：用户进程异常被杀，内核继续调度

V1.3 遗留「用户态内存隔离加固」。此前 ring-3 触发任何异常都会直接进入内核异常处理器并停机，一个越界访问的用户程序会拖垮整个系统。本版把 ring-3 故障与内核故障分开处理：用户态异常被 containment，杀掉肇事进程并切到下一个 READY 进程，内核态故障仍受控停机。

- **`kernel/idt.c`**：`xhg_exception_handler` 改为返回帧指针。检测 `frame->cs & 3 == 3` 且当前有用户进程在跑时，打印 vector/error/rip，以 `0x100 + vector` 作为故障退出码调用 `uproc_exit`，返回下一进程帧；无进程剩余时走 `user_exit_halt`。内核态故障保持原受控停机。
- **`kernel/isr.S`**：异常公共入口在 `call xhg_exception_handler` 后检查返回值，非零则切换栈到下一进程保存帧，再 pop/iretq，与 IRQ/syscall 切换路径一致。
- **`kernel/uproc.c`**：新增 `uproc_exit_code_by_pid`（按 pid 查退出码）与 `uproc_dump_codes`（转储所有非 FREE 进程的 pid/name/state/exit），供故障自动测试核对。
- **`kernel/user.c`**：`user_exit_halt` 停机前调用 `uproc_dump_codes`，打印每个进程的退出码。
- **`user/u_e.S`（新增）**：故障探针，ring-3 直接读内核只读页 `0x4000000`，预期触发 #PF（vector=14，error=5，U/S 违例）；若读成功则打印隔离失效并 exit 0。
- **`kernel/shell.c`**：新增 `shell_fault_test`（仅 `-DXHG_AUTO_FAULT` 编译），创建 u_e 与良性伴生进程 u_a，进入调度后由故障处理器杀 u_e、u_a 继续跑完。
- **`kernel/main.c` / `build.sh`**：新增 `XHG_AUTO_FAULT` 测试镜像 `floppy_fault.img`，用户程序构建循环加入 u_e。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64，BSS 红线通过（`__bss_end` 67457024 < 0x4500000）；`build/` 不进 Git。
- QEMU TCG（core2duo、128M、无 KVM）：
  - 故障回归 3 轮：u_e 读 `0x4000000` 触发 `[XHG user fault] vector=14 error=5 rip=700000000007`，被杀死 exit=270（0x100+14）；u_a 打印 6 次后 exit=0；`uproc_dump_codes` 显示 u_e exit=270、u_a exit=0，系统干净停机，无三重故障。
  - 用户回归 2 轮：u_a/u_b/u_c/u_d 全部 exit=0，u_c 写 `test.txt`、u_d 读回 `XHG file write OK`，零 #GP/#PF/#DF。
  - spin 抢占回归：`preempt_switches=7`、exit code=0；干净镜像启动到 shell 无异常。

### 尚未完成

- 镜像内 MFS 文件布局（需 ATA PIO 驱动 + 磁盘文件系统）。
- 用户态内存隔离的进一步加固：当前内核映射在用户 PML4 中为 supervisor-only，ring-3 访问已会 #PF；后续可考虑用户页表与内核页表完全分离、内核栈不映射进用户地址空间。
- 内核态 spin 任务在真实硬件/多 CPU 下的回归（当前仅 TCG 单 CPU）。

## V1.3 — 2026-12-16

### 内核态 spin 任务 tick 抢占回归 + 用户 ELF 单段链接脚本

V1.2 遗留两项：内核态 spin 任务在真实 tick 下的抢占切换回归（V0.9 起未验证）、用户 ELF 默认链接脚本额外产生的 ELF 头只读段。本版补齐这两项，并在回归中抓到一个真实的帧布局 bug。

- **`kernel/proc.c`**：新增 `task_preempt_switches` 计数（`task_preempt` 真正发生切换时自增）与 `task_preempt_count` / `task_state_by_pid` / `task_exit_code_by_pid` 访问器，供自动测试读取。
- **`kernel/shell.c`**：新增 `shell_auto_test`（仅 `-DXHG_AUTO_TEST` 编译），创建 `test_spin_worker`，按 `xhg_ticks` 忙等跨多个 PIT 量子，退出后打印 exit code 与 `preempt_switches` 再停机；`test_spin_worker` 用 tick 等待而非纯 CPU 循环，避免 TCG 下循环在一个墙钟量子内跑完、tick 来不及抢占。
- **`kernel/main.c`**：`XHG_AUTO_TEST` 走 `shell_auto_test`，`XHG_AUTO_USER` 走 `user_launch`，默认仍进 shell。
- **`user/user.ld`（新增）**：单 PT_LOAD 链接脚本，所有段合并到 `0x700000000000`，丢弃 `.eh_frame/.comment/.note`；默认 ld 会额外生成一个 `0x6ffffffff000` 的 ELF 头只读段，本版消除。
- **`build.sh`**：用户程序链接改用 `ld -T user/user.ld`；支持 `XHG_AUTO_TEST=1` / `XHG_AUTO_USER=1` 构建测试镜像（`floppy_test.img` / `floppy_user.img`），默认仍出 `floppy.img`。

### 修复：内核任务合成帧布局错误（#GP 0x200）

`task_create` 构造的初始帧与 `xhg_switch_full` 合成帧沿用旧顺序 `rip, rflags, cs, ss`，缺少 `rsp` 槽。iretetq 按 `rip, cs, rflags, rsp, ss` 取帧，于是把 rflags 当 cs、把 ss 读成垃圾选择子，首次切到内核任务即触发 `#GP error=0x200`（GDT 选择子 0x40 为空描述符）。改为与 `struct xhg_frame`、`uproc` 环 3 帧一致的 `rip, cs, rflags, rsp, ss` 顺序，同 CPL 下 rsp/ss 被 iretq 忽略但必须占位。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64，BSS 红线通过（`__bss_end` 67452928 < 0x4500000）；`build/` 不进 Git。
- QEMU TCG（core2duo、128M、无 KVM）：
  - spin 抢占回归 3 轮：`[test] spin exited code=0 preempt_switches=7`，`-d int` 零异常。
  - 用户回归 2 轮：u_a/u_b 交替、u_c 写 `test.txt`、u_d 读回 `XHG file write OK`，4 进程全部 exit code=0，零 #GP/#PF/#DF。
  - 干净镜像启动到 shell 无异常。

### 尚未完成

- 镜像内 MFS 文件布局（需 ATA PIO 驱动 + 磁盘文件系统）。
- 用户态内存隔离加固（当前各进程独立 PML4，但内核共享映射仍可被用户态访问）。
- 内核态 spin 任务在真实硬件/多 CPU 下的回归（当前仅 TCG 单 CPU）。

## V1.1 — 2026-12-15

### ring-3 多任务与用户态抢占式调度

V1.0 只能跑单个用户程序、exit 后停机；本版让多个 ring-3 程序各自拥有独立地址空间（独立 CR3），由 PIT tick 抢占式轮询调度，syscall exit/yield 也能切换进程。

- **`kernel/uproc.c`（新增）**：用户进程管理。`struct uproc` 记录 pid、name、独立 PML4、用户栈、保存的 ring-3 帧、状态（FREE/READY/RUNNING/EXITED）、时间片与退出码；`uproc_create` 建独立地址空间、装载 ELF、映射用户栈并构造初始 ring-3 帧；`uproc_enter_first` 选首个 READY 进程切 CR3 进入；`uproc_preempt` 量子到期保存当前帧、选下一个 READY、切 CR3 返回新帧；`uproc_exit`/`uproc_yield` 走同一套切换路径；`uproc_list` 供 `uprocs` 命令查看。
- **`kernel/vm.c`**：新增 `vm_create_user_space`（复制全局 PML4 非零项以共享内核映射）、`vm_map_user_in`（在指定 PML4 上走 PML4/PDPT/PD/PT，每级置 PTE_US，遇 2MB 大页自动拆分）、`vm_switch_cr3`；新增 per-process PML4 池与页表池，旧的单进程 `user_table_pool`/`alloc_table` 移除。
- **`kernel/elf.c`**：新增 `elf_load_user_in(pml4, image, size)`，把 PT_LOAD 段映射进指定地址空间，其余与 V1.0 一致。
- **`kernel/syscall.c`**：`xhg_syscall_entry` 返回切换帧；`exit` 在用户态调 `uproc_exit`（有下一进程则置切换帧，否则 `user_exited` 停机），`yield` 调 `uproc_yield`，`getpid` 返回 `uproc_current_pid`；`xhg_syscall` 增加帧参数以便 yield 保存当前帧。
- **`kernel/proc.c`**：`irq_tick_handler` 在 `uproc_is_running()` 时路由到 `uproc_preempt`，否则走内核态 `task_preempt`。
- **`kernel/isr.S`**：`xhg_syscall_common` 在 `xhg_syscall_entry` 返回非零帧指针时切栈到下一进程的保存帧，再 pop/iretq；`user_exited` 置位时调 `user_exit_halt`。
- **`kernel/switch.S`**：新增 `xhg_iretq_frame`，直接用给定帧指针切栈并 iretq 进入首个用户进程。
- **`kernel/user.c`**：重写为多用户演示，创建 u_a、u_b 两个进程后 `uproc_enter_first` + `xhg_iretq_frame`；`user_exit_halt` 打印全部退出码。
- **`user/u_a.S`（新增）**：打印一行后 yield，重复 6 次后 exit。
- **`user/u_b.S`（新增）**：打印一行后忙等不 yield，靠 tick 抢占，重复 6 次后 exit。
- **`kernel/shell.c`**：新增 `uprocs` 命令查看用户进程；`run` 启动多用户演示。
- **`boot/boot.S`**：读盘扇区数从 32（16KB）提到 64（32KB）。V1.1 内嵌两个用户 ELF 后 kernel.bin 增长到约 21KB，原 16KB 读盘缓冲只覆盖到 u_a，u_b 落在未读区域导致 ELF 魔数校验失败。
- **`build.sh`**：编译 u_a/u_b 并各自 objcopy 内嵌为 blob，不再嵌单个 hello.elf。

### 修复的两个关键 bug

- **yield 不保存当前帧**：`uproc_yield` 原先只把当前进程置 READY 就切走，没有把 syscall 帧存回 `up[cur].frame`，导致切回时用的是初始帧（RIP 回到 `_start`、r12 复位），A 无限打印。改为 `uproc_yield(frame)` 先保存当前帧再切换。
- **引导扇区读盘长度不足**：见上，32 扇区→64 扇区。

### 校验

- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64，BSS 红线通过（`__bss_end` 67444736 < 0x4500000）；`build/` 不进 Git。
- QEMU TCG（core2duo、128M、无 KVM）实测：
  - 协作式：A 打印一次后 yield，B 打印 6 次后 exit，A 恢复再打印 5 次后 exit，串口 `[user] all user processes exited code=0`，零 #GP/#PF/#DF。
  - 抢占式：把 B 忙等拉长到 3000 万次，tick 量子到期后 A/B 交替打印（A、B、A、B…），各 6 次后全部 exit code=0，零异常。
  - 干净镜像启动到 shell 无异常。

### 尚未完成

- 用户程序的文件读写、镜像内 MFS 布局。
- spin 任务在真实 tick 下的抢占切换回归（内核态，V0.9 遗留）。
- 用户 ELF 单段链接脚本（默认 ld 脚本会额外产生一个 0x6ffffffff000 的 ELF 头只读段，无害但可精简）。
- 多用户进程的内存隔离加固（当前各进程独立 PML4，但内核共享映射仍可被用户态访问，后续可收紧）。

## V1.0 — 2026-12-15

### ELF64 段装载 + ring-3 用户态（int 0x80 系统调用）

V0.9 只在内核态跑通了启动与调度；本版第一次让程序真正进入 ring 3，用原生 int 0x80 系统调用完成一次 write + exit。

- **`user/hello.S`（新增）**：ring-3 演示程序，链接在 `0x700000000000`，用 `int $0x80` 调 `write(2, "hello from ring3\n", 17)`，再 `exit(0)`。
- **`kernel/elf.c`**：`elf_load_user` 解析 ELF64 程序头，对每个 `PT_LOAD` 用 `vm_alloc_phys` 分配物理页、`vm_map_user` 按段权限映射，拷贝文件字节并零填 bss，返回入口地址。
- **`kernel/user.c`（新增）**：`user_launch` 加载内嵌的 hello.elf、映射用户栈（`0x700000100000`，1 页），构造 ring-3 中断帧（cs=0x1B、ss=0x23、rflags=0x202）后 `iretq` 进入用户态；`user_exit_halt` 在用户调用 exit 后停机。
- **`kernel/syscall.c`**：新增 `user_exited` 标志与 `xhg_syscall_entry`，从保存帧取调用号和参数、分发后把结果写回 `rax`；`write` 对用户指针做 `USER_BASE/USER_END` 范围检查，`exit` 置位 `user_exited`。
- **`kernel/isr.S`**：新增 `isr_80` / `xhg_syscall_common`，保存全帧后调 `xhg_syscall_entry`，若 `user_exited` 置位则调 `user_exit_halt`，否则 `iretq` 返回用户态。
- **`kernel/idt.c`**：注册向量 `0x80`，DPL=3，允许 ring-3 触发。
- **`kernel/gdt.c`**：新增 64 位 TSS 描述符（idx 5，占 16 字节）并 `ltr 0x28`，`rsp0` 指向专用 `syscall_stack`，让 ring-3 进内核时切到合法内核栈；`struct tss_block` 加 `packed`，修正 rsp0 被编译器插到偏移 8（硬件要求偏移 4）导致的 #GP。
- **`kernel/vm.c`**：新增 `user_table_pool` 页表池、`vm_alloc_phys` 物理页 bump（基址 0x1000000，64 页）和 `vm_map_user`，走 PML4/PDPT/PD/PT 并在每一级置 PTE_US，遇 2MB 大页自动拆分。
- **`kernel/xhg.h`**：`struct xhg_frame` 字段顺序改为与压栈一致（rax..r15、vector、error、rip、cs、rflags、rsp、ss）。此前结构体寄存器顺序与 isr.S 压栈顺序相反，导致 syscall 取参全部错位（f->rax 读到 r15、f->rdi 读到 r11），是 write 不生效、exit 路径异常的根因。
- **`kernel/shell.c`**：新增 `run` 命令，从 shell 启动 ring-3 演示程序。
- **`build.sh`**：编译 `user/hello.S` 链接为 hello.elf，用 objcopy 把完整 ELF 内嵌为 blob 供内核加载；`.gitignore` 改为忽略整个 `build/`。

### 校验

- freestanding `-m64` 编译链接无警告（`-Wall -Wextra` 亦无告警），产物 ELF64 x86-64，BSS 红线通过；`build/` 不进 Git。
- QEMU TCG（core2duo、128M、无 KVM）实测：进入 ring 3 后串口打印 `hello from ring3`，随后 `[user] exited code=0`，零 #GP/#PF/#DF；干净镜像启动到 shell 无异常。

### 尚未完成

- ring-3 多任务与用户态调度（当前只有单个演示程序，exit 后停机）。
- 用户程序的文件读写、独立磁盘镜像的 MFS 布局。
- spin 任务在真实 tick 下的抢占切换回归（V0.9 遗留）。
- 用户 ELF 单段链接脚本（默认 ld 脚本会额外产生一个 0x6ffffffff000 的 ELF 头只读段，无害但可精简）。

## V0.9 — 2026-12-15

### BIOS 引导扇区 + 可启动镜像 + QEMU TCG 启动回归

V0.3–V0.8 一直只过编译、从未真正启动；本版补上引导链并在 QEMU TCG 下完成真实启动回归。

- **新增 `boot/boot.S`**：512 字节 BIOS 第一阶段引导扇区。
  - 先用 INT 13h AH=08h 查驱动器几何，再用 CHS AH=02h 逐扇区把 kernel.bin 从 LBA 1 读到 0x0000:0x8000（32 扇区/16KB）。AH=42h 扩展读在部分 SeaBIOS/提取环境返回 0x0E，CHS 逐扇区读兼容性更好。
  - 建恒等映射页表（PML4@0x1000 / PDPT@0x2000 / PD@0x3000，64 个 2MB 大页覆盖 0–128MB），开 PAE、EFER.LME、CR0.PG|PE 进长模式，远跳 0x08:long_mode。
  - 长模式下把内核从 0x8000 拷到链接地址 0x4000000，跳转 entry64_c。
  - 读盘失败时把 AH 错误码以十六进制打到 VGA。
- **`build.sh`**：新增 nasm 汇编 boot.bin，用 dd 把引导扇区和 kernel.bin 组装成 1.44MB `floppy.img`；保留 BSS 红线检查。
- **`console.c`**：新增 COM1（0x3F8）串口镜像，`console_putc` 同时写 VGA 和串口，便于 QEMU `-serial file:` 抓启动日志。
- **`gdt.c` 修复三处导致中断投递 #GP 的问题**：
  - GDT 描述符结构体改为 8 字节（原 16 字节带 base_upper/reserved，CPU 按 8 字节步进索引时整体错位，selector 0x08/0x10 读到错误描述符）。
  - 64 位代码段 flags 用 0x0A（G=1,L=1 → 0xAF），原 0x0C/0x08 会被当成 32/16 位代码段，中断门目标校验失败。
  - `gdt_init` 显式加载 SS=0x10（boot 阶段 SS=0，中断压栈需要有效数据段）。
- **`timer.c`**：`timer_init` 增加 PIC 重映射（master 0x20–0x27、slave 0x28–0x2F），让 IRQ0 正确到达向量 0x20；清理未使用的 `inb`。

### 校验

- freestanding `-m64` 编译链接无警告（`-Wall -Wextra` 亦无告警），产物 ELF64 x86-64，BSS 红线通过；`build/` 不进 Git。
- QEMU TCG（core2duo、128M、无 KVM）启动 12 秒：引导扇区读盘、进长模式、内核打印 V0.9 横幅、分页/W^X 激活、进入 shell；`-d int` 统计 1172 次 IRQ0（约 100Hz）投递，零 `check_exception`、零 #GP/#DF。
- 镜像按 IDE 硬盘启动（`-drive file=floppy.img,format=raw,if=ide -boot c`）；软盘 SeaBIOS 模拟下 AH=42h 会返回 0x0E，CHS AH=02h 在 IDE 与软盘上都能读。本轮在提取版 QEMU 6.2.0 复跑：横幅/分页/W^X 正常，`xhg_ticks` 持续递增（约 4300 拍/10s），零 `check_exception`。

### 尚未完成

- ELF64 段装载、ring-3 用户栈。
- 独立磁盘镜像的文件系统布局（当前镜像仅含引导扇区 + 内核，尚未挂 MFS）。
- 抢占式调度在真实 tick 下的任务切换回归（本版验证 IRQ0 投递与零异常，未单独跑 spin 任务切换）。

## V0.8 — 2026-12-15

### tick 驱动抢占式调度

- `switch.S` 重写为 `xhg_switch_full`：保存完整通用寄存器并构造中断帧（vector/error/rip/rflags/cs/ss），换栈后用 `iretq` 恢复；协作式与抢占式切换统一为同一套全帧布局。
- `proc.c`：
  - 新增 `quantum` 时间片字段（默认 10 拍，约 100 ms），`task_create` 构造全帧初始上下文（rip 指向 `task_trampoline`，cs=0x08、ss=0x10、rflags=0x202）。
  - 新增 `task_preempt(frame)`：IRQ0 每拍递减当前任务时间片，到期保存中断帧并轮询选择下一个 READY 任务，返回新帧指针；无就绪任务时留在当前任务。
  - 新增 `irq_tick_handler(frame)`：先 `timer_tick` 计数并 EOI，再调用 `task_preempt`。
  - 协作式 `task_schedule` 改用 `xhg_switch_full`，`yield/block/exit` 路径不变。
- `isr.S`：IRQ0 公共入口调用 `irq_tick_handler`，返回非零新帧指针时切换栈，再走统一的寄存器恢复与 `iretq`。
- `shell.c`：新增 `spin` 命令，创建一个不让出 CPU 的演示任务，由 tick 抢占；`tasks` 列表增加剩余时间片显示。
- `main.c` 启动模块列表更新为“抢占式调度”。

### 校验

- freestanding `-m64` 编译链接无警告（`-Wall -Wextra` 亦无告警），产物 ELF64 x86-64，BSS 红线通过；`build/` 不进 Git。

### 尚未完成

- ELF64 段装载、用户栈和 ring-3 跳转。
- 独立磁盘镜像组装与 QEMU TCG 启动回归（turbo-x 尚无引导扇区，未做启动回归）。

## V0.7 — 2026-12-15

### PIT 定时器与 IRQ0 滴答

- 新增 `timer.c`：初始化 8253 PIT 通道 0（输入 1193182 Hz，分频到约 100 Hz），解除主 PIC 的 IRQ0 屏蔽，`sti` 开中断。
- `timer_tick()` 每拍递增 `xhg_ticks` 并向主 PIC 发 EOI。
- `isr.S` 新增 `isr_32` 桩与 `xhg_irq_common`：保存完整寄存器帧后调用 `timer_tick`，恢复后 `iretq`。
- `idt.c` 注册向量 32（IRQ0）到 `isr_32`。
- `main.c` 在 IDT 初始化后调用 `timer_init()`；`shell.c` 新增 `ticks` 命令查看当前滴答数。
- `XHG_SYS_TICKS(5)` 现在返回真实递增的 tick 计数，不再恒为 0。

### 校验

- freestanding `-m64` 编译链接无警告（`-Wall -Wextra` 亦无告警），产物 ELF64 x86-64，BSS 红线通过；`build/` 不进 Git。

### 尚未完成

- 抢占式调度（当前 tick 只计数，不切换任务；仍为协作式）。
- ELF64 段装载、用户栈和 ring-3 跳转。
- 独立磁盘镜像组装与 QEMU TCG 启动回归（本轮环境已装 QEMU，但 turbo-x 尚无引导扇区，未做启动回归）。

## V0.6 — 2026-12-15

### 真实上下文切换

- 新增 `switch.S`：`xhg_switch(old_rsp, new_rsp)` 保存 callee-saved 寄存器（rbx/rbp/r12–r15），切换栈指针后恢复，`ret` 跳到新任务入口。
- 重写 `proc.c`：
  - `task_create` 为新任务分配 4 KB 内核栈，构造初始帧（返回地址指向 `task_trampoline`，callee-saved 寄存器清零），首次切换后由 trampoline 调用入口函数，返回后自动 `task_exit`。
  - `task_schedule` 轮询选择下一个 READY 任务，无就绪任务时回退 idle（task 0），切换前保存旧任务 rsp。
  - `task_yield` 改为真实让出：当前任务置 READY 后调度，不再是 `hlt`。
  - `task_exit` 标记 EXITED 并立即调度下一个任务。

### 等待与唤醒

- `task_wait(channel)`：当前任务置 BLOCKED 并记录等待通道，让出 CPU。
- `task_wake(channel)`：唤醒所有匹配通道的 BLOCKED 任务，返回唤醒数量。
- 新增原生调用 `XHG_SYS_WAIT(10)`、`XHG_SYS_WAKE(11)`；`YIELD(4)` 接到真实调度。

### 交互与校验

- `shell.c` 新增 `tasks` 命令列出 pid/名称/状态，`spawn` 命令创建一个演示 worker 并让出 CPU，验证切换路径。
- `main.c` 启动信息模块列表更新为上下文切换/等待唤醒。
- freestanding `-m64` 编译链接无警告（`-Wall -Wextra` 亦无告警），产物 ELF64 x86-64，BSS 红线通过；`build/` 不进 Git。

### 尚未完成

- 定时器中断与抢占式调度（当前为协作式，任务主动 yield/block/exit）。
- ELF64 段装载、用户栈和 ring-3 跳转。
- 独立磁盘镜像组装与 QEMU TCG 启动回归（本轮环境未装 QEMU，未做启动回归）。

## V0.5 — 2026-12-14

### 真实分页激活与 W^X

- 重写 `vm.c`：构建 PML4/PDPT/PD/PT 四级页表，身份映射 0–128 MB（2 MB 大页），内核槽 `0x4000000–0x41FFFFF` 改用 4 KB 页按段权限拆分。
- 切换 CR3 激活自有页表，切换后刷新 TLB；`vm_get_cr3` 回读当前 CR3。
- W^X 落地：`.text` 只读可执行（无写），`.rodata` 只读不可执行，`.data/.bss` 可读写不可执行。
- `vm_map_region` 实现低内存身份 2 MB 映射；通用用户态映射留给 ring-3 里程碑。
- `link.ld` 新增 `__text_start/__text_end/__ro_start/__ro_end/__data_start/__data_end/__bss_start/__bss_end` 段边界符号供页表拆分。

### IDT 异常门接通

- 重写 `isr.S`：为向量 0–20 生成独立 thunk（错误码向量 8/10/11/12/13/14/17 由 CPU 压错误码，其余压 dummy 0），公共入口按 `xhg_frame` 顺序保存 r15–rax，返回时逆序恢复并 `iretq`。
- `idt.c` 注册 0–20 异常门到对应 thunk；异常处理打印向量号与错误码后受控停机，避免跑飞。
- 修正 V0.4 骨架中寄存器压栈顺序与 `xhg_frame` 结构体不一致的问题。

### 交互与校验

- `main.c` 启动信息增加分页状态输出；`shell.c` 新增 `pginfo` 命令查看 CR3 与 W^X 状态。
- freestanding `-m64` 编译链接无警告，产物 ELF64 x86-64，BSS 红线检查通过；`build/` 不进 Git。

### 尚未完成

- 真实进程上下文切换、阻塞等待与唤醒。
- ELF64 段装载、用户栈和 ring-3 跳转。
- 独立磁盘镜像组装与 QEMU TCG 启动日志、心跳和崩溃关键词回归（本轮环境未装 QEMU，未做启动回归）。

## V0.4 — 2026-12-12

### CPU 与中断框架

- 新增 `gdt.c`：GDT 表项、TSS 内核栈字段和 GDT 加载骨架。
- 新增 `idt.c`：256 项 IDT 表、门填充函数和异常报告路径。
- 新增 `isr.S`：汇编保存完整 64 位通用寄存器，再进入 C 异常处理函数。
- 异常帧结构覆盖 `RAX–R15`、`RBP/RSI/RDI/RDX/RCX/RBX`、向量号、错误码、`RIP/RFLAGS/CS/SS`。

### 内存骨架

- 新增 `mm.c`：静态 64 KiB bump 内核堆，提供 `kmalloc`、`kfree` 和已用量接口。
- 新增 `vm.c`：PML4、PDPT、PD、PT 四级页表数组骨架；映射接口先返回 `XHG_ENOSYS`，等待真实分页激活。

### 进程与调度骨架

- 新增 `proc.c`：固定进程表、进程状态、PID、任务名、栈指针和入口字段。
- 提供 `tasks_init`、当前 PID 查询和协作式 `task_yield`；完整上下文切换与等待/唤醒留待后续。

### 文件系统骨架

- 新增 `mfs.c`：内存文件数组、文件创建、字节写入、读取和列表输出。
- 新增 `vfs.c`：文件描述符包装（MFS 索引 + 1），提供 `open/read/write/close/list` 接口。

### ELF 与 Shell

- 新增 `elf.c`：校验 ELF magic、`ELFCLASS64` 和 `EM_X86_64`，读取 ELF64 入口地址；段映射尚未实现。
- 新增 `shell.c`：支持 `help`、`version`、`ls`、`exit` 最小命令。
- 新增 `string.c`：freestanding 字符串长度、比较、拷贝和内存复制辅助。

### 原生 ABI 扩展

- 系统调用分发新增 `open`、`read`、`close`、`getpid`。
- 保留 `exit`、`write`、`version`、`yield`、`ticks`。
- 未识别调用继续返回 `XHG_ENOSYS`。

### 构建与校验

- `build.sh` 汇编入口和异常帧、编译全部 C 源码、链接 ELF64 x86-64 内核并检查 BSS 红线。
- 本轮静态编译链接无警告；`build/` 产物不纳入 Git。

### 尚未完成

- 页表激活、内核/用户地址隔离和 W^X 权限落地。
- 真实进程上下文切换、阻塞等待与唤醒。
- ELF64 段装载、用户栈和 ring-3 跳转。
- 独立磁盘镜像组装与 QEMU TCG 启动日志、心跳和崩溃关键词回归。

## V0.3 — 2026-12-12

### 新增内核骨架

- 新增 64 位入口 `kernel/entry.S`：进入长模式后设置内核栈，跳转 `kmain`，空闲路径执行 `cli; hlt`。
- 新增 `kernel/main.c`：初始化早期控制台，打印 XHG Turbo X V0.3 启动信息，进入内核空闲循环。
- 新增 `kernel/console.c`：实现 80×25 VGA 文本控制台的清屏、字符输出、换行、退格和滚动。
- 新增 `kernel/syscall.c`：实现原生 XHG64 系统调用分发器。
- 新增 `kernel/xhg.h`：定义 64 位基础类型、版本字符串、XHG 错误码和原生调用号。
- 新增 `kernel/link.ld`：沿用基线 64 位链接布局，VMA `0x4000000`、LMA `0x9000`，保留 5 MiB BSS 红线检查。
- 新增 `build.sh`：使用 freestanding 64 位编译选项汇编入口、编译 C 源码、链接内核并检查 BSS 边界。

### 原生 ABI

- 定义 XHG64 寄存器约定：`rax` 为调用号，`rdi/rsi/rdx/r10/r8/r9` 为参数，`rax` 为返回值。
- V0.3 提供 `exit`、`write`、`version`、`yield`、`ticks` 五个原生服务。
- 未识别调用返回 `XHG_ENOSYS`。

### 明确排除

- 不加入 Linux 系统调用号表。
- 不实现 Linux 参数、错误码或信号语义翻译层。
- 不链接 glibc，不把用户态 Linux ABI 作为兼容目标。

### 构建与校验范围

- 构建目标为 freestanding 内核 ELF 与二进制镜像。
- V0.3 尚未集成独立磁盘镜像组装、ring-3 ELF64 装载和 QEMU 启动回归；这些列入后续版本。

### 后续里程碑

- GDT/TSS、IDT 与异常帧的完整 64 位上下文保存。
- 内核堆、页表映射和用户/内核地址空间隔离。
- 进程表、上下文切换、等待与唤醒。
- VFS/MFS、原生 ELF64 应用装载和 Shell。
- 完整 QEMU TCG 启动日志、心跳与崩溃关键词回归。
