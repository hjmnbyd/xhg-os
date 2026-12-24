/* Minimal native shell command parser. */
#include "xhg.h"

static void print_dec(u64 v)
{
    char tmp[24];
    i32 n = 0;
    if (v == 0) {
        console_putc('0');
        return;
    }
    while (v) {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    }
    while (n > 0)
        console_putc(tmp[--n]);
}

/* Demo worker: proves the context switch path by printing its pid and
 * exiting. Created by the `spawn` command; runs on its own kernel stack. */
static void demo_worker(void)
{
    console_puts("[worker] hello from pid=");
    print_dec((u64)task_current_pid());
    console_puts("\n");
    task_exit(0);
}

/* CPU-bound worker that never yields. It relies on the tick-driven
 * preemptive scheduler to be switched out; created by the `spin` command. */
static void spin_worker(void)
{
    for (u64 i = 0; i < 2000000; i++) {
        if ((i % 200000) == 0) {
            console_puts("[spin] pid=");
            print_dec((u64)task_current_pid());
            console_puts(" i=");
            print_dec(i);
            console_puts("\n");
        }
    }
    console_puts("[spin] done\n");
    task_exit(0);
}

/* V1.3 auto-test worker: busy-wait across several PIT quanta so the tick
 * preempts the running kernel task mid-run. A pure CPU loop finishes faster
 * than one wall-clock quantum under TCG, so we wait on xhg_ticks instead.
 * The IRQ0 path switches idle<->spin on each quantum expiry; the counter in
 * task_preempt counts those switches. */
static void test_spin_worker(void)
{
    u64 start = xhg_ticks;
    while (xhg_ticks < start + 60) {
        /* busy spin; PIT ticks fire and preempt us */
    }
    console_puts("[spin] test worker reached ticks=");
    print_dec(xhg_ticks);
    console_puts("\n");
    task_exit(0);
}

/* V1.3: kernel spin preemption regression harness. Only compiled into the
 * test image via -DXHG_AUTO_TEST; the normal boot path never calls it.
 * Creates the CPU-bound spin worker, waits for it to exit, then reports the
 * tick-preemption switch count and exit code before halting. */
void shell_auto_test(void)
{
    i32 pid = task_create("spin", test_spin_worker);
    if (pid < 0) {
        console_puts("[test] spin create failed\n");
        for (;;)
            asm volatile("hlt");
    }
    console_puts("[test] spin worker pid=");
    print_dec((u64)pid);
    console_puts(" started; waiting for tick preemption...\n");

    for (;;) {
        i32 st = task_state_by_pid(pid);
        if (st == XHG_TASK_EXITED) {
            console_puts("[test] spin exited code=");
            print_dec((u64)task_exit_code_by_pid(pid));
            console_puts(" preempt_switches=");
            print_dec(task_preempt_count());
            console_puts("\n");
            for (;;)
                asm volatile("hlt");
        }
        asm volatile("hlt");
    }
}

/* V1.4: ring-3 fault isolation regression. Only compiled into the fault test
 * image via -DXHG_AUTO_FAULT. Creates u_e (deliberately reads kernel-only
 * memory -> #PF) and u_a (benign, yields and exits 0). The fault handler kills
 * u_e with code 0x100+vector and switches to u_a; when all processes exit,
 * user_exit_halt dumps every exit code. */
#ifdef XHG_AUTO_FAULT
extern const u8 _binary_u_e_elf_start[];
extern const u8 _binary_u_e_elf_end[];
extern const u8 _binary_u_a_elf_start[];
extern const u8 _binary_u_a_elf_end[];

void shell_fault_test(void)
{
    uproc_init();

    u64 e_size = (u64)_binary_u_e_elf_end - (u64)_binary_u_e_elf_start;
    i32 pe = uproc_create("u_e", _binary_u_e_elf_start, e_size);
    if (pe < 0) {
        console_puts("[fault-test] u_e create failed\n");
        for (;;)
            asm volatile("hlt");
    }

    u64 a_size = (u64)_binary_u_a_elf_end - (u64)_binary_u_a_elf_start;
    i32 pa = uproc_create("u_a", _binary_u_a_elf_start, a_size);
    if (pa < 0) {
        console_puts("[fault-test] u_a create failed\n");
        for (;;)
            asm volatile("hlt");
    }

    console_puts("[fault-test] launched u_e pid=");
    print_dec((u64)pe);
    console_puts(" u_a pid=");
    print_dec((u64)pa);
    console_puts("\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[fault-test] no ready process\n");
        for (;;)
            asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}
#endif

/* V1.5: disk-backed MFS regression. Probes the secondary master (0x170),
 * mounts the disk MFS (formats a blank disk), writes disk.txt, reads it back
 * and compares. Only compiled into the XHG_AUTO_DISK test image. */
#ifdef XHG_AUTO_DISK
static const char disk_payload[] = "XHG disk write OK";

void shell_disk_test(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[disk-test] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[disk-test] ATA device on 0x");
    print_dec((u64)base);
    console_puts("\n");

    if (dmfs_mount() != XHG_OK) {
        console_puts("[disk-test] mount failed\n");
        for (;;) asm volatile("hlt");
    }

    i32 idx = dmfs_create("disk.txt");
    if (idx < 0) {
        console_puts("[disk-test] create failed\n");
        for (;;) asm volatile("hlt");
    }
    i32 w = dmfs_write(idx, disk_payload, xhg_strlen(disk_payload));
    if (w < 0) {
        console_puts("[disk-test] write failed\n");
        for (;;) asm volatile("hlt");
    }

    char buf[64];
    for (int i = 0; i < 64; i++) buf[i] = 0;
    i32 r = dmfs_read(idx, buf, sizeof(buf) - 1);
    if (r < 0) {
        console_puts("[disk-test] read failed\n");
        for (;;) asm volatile("hlt");
    }
    if (xhg_strcmp(buf, disk_payload) == 0) {
        console_puts("[disk-test] DISK_READ_OK: ");
        console_puts(buf);
        console_puts("\n");
    } else {
        console_puts("[disk-test] DISK_READ_FAIL: ");
        console_puts(buf);
        console_puts("\n");
    }
    for (;;) asm volatile("hlt");
}
#endif

/* V1.5: persistence verify. Mounts the already-written disk and reads disk.txt
 * back; used after a second QEMU boot against the same disk image. Only
 * compiled into the XHG_AUTO_DISK_VERIFY test image. */
#ifdef XHG_AUTO_DISK_VERIFY
void shell_disk_verify(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[disk-verify] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    if (dmfs_mount() != XHG_OK) {
        console_puts("[disk-verify] mount failed\n");
        for (;;) asm volatile("hlt");
    }
    i32 idx = dmfs_lookup("disk.txt");
    if (idx < 0) {
        console_puts("[disk-verify] disk.txt not found\n");
        for (;;) asm volatile("hlt");
    }
    char buf[64];
    for (int i = 0; i < 64; i++) buf[i] = 0;
    i32 r = dmfs_read(idx, buf, sizeof(buf) - 1);
    if (r < 0) {
        console_puts("[disk-verify] read failed\n");
        for (;;) asm volatile("hlt");
    }
    if (xhg_strcmp(buf, "XHG disk write OK") == 0) {
        console_puts("[disk-verify] DISK_PERSIST_OK: ");
        console_puts(buf);
        console_puts("\n");
    } else {
        console_puts("[disk-verify] DISK_PERSIST_FAIL: ");
        console_puts(buf);
        console_puts("\n");
    }
    for (;;) asm volatile("hlt");
}
#endif

/* V1.6: disk MFS unlink + free-sector reclamation regression. Mounts the
 * disk, writes a.txt, unlinks it, verifies the entry is gone, then creates
 * b.txt and checks it reuses the freed sector run. Only compiled into the
 * XHG_AUTO_DISK_UNLINK test image. */
#ifdef XHG_AUTO_DISK_UNLINK
static const char ul_a[] = "XHG delete test A";
static const char ul_b[] = "XHG delete test B";

void shell_disk_unlink_test(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[unlink-test] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[unlink-test] ATA device on 0x");
    print_dec((u64)base);
    console_puts("\n");

    if (dmfs_mount() != XHG_OK) {
        console_puts("[unlink-test] mount failed\n");
        for (;;) asm volatile("hlt");
    }

    /* Create a.txt, write, read back. */
    i32 ia = dmfs_create("a.txt");
    if (ia < 0) {
        console_puts("[unlink-test] create a.txt failed\n");
        for (;;) asm volatile("hlt");
    }
    if (dmfs_write(ia, ul_a, xhg_strlen(ul_a)) < 0) {
        console_puts("[unlink-test] write a.txt failed\n");
        for (;;) asm volatile("hlt");
    }
    char buf[64];
    for (int i = 0; i < 64; i++) buf[i] = 0;
    if (dmfs_read(ia, buf, sizeof(buf) - 1) < 0) {
        console_puts("[unlink-test] read a.txt failed\n");
        for (;;) asm volatile("hlt");
    }
    if (xhg_strcmp(buf, ul_a) != 0) {
        console_puts("[unlink-test] A_READ_FAIL: ");
        console_puts(buf);
        console_puts("\n");
        for (;;) asm volatile("hlt");
    }
    u32 a_start = dmfs_entry_start(ia);
    console_puts("[unlink-test] A_READ_OK start=");
    print_dec((u64)a_start);
    console_puts("\n");

    /* Unlink a.txt; the directory entry must be gone. */
    if (dmfs_unlink(ia) != XHG_OK) {
        console_puts("[unlink-test] unlink a.txt failed\n");
        for (;;) asm volatile("hlt");
    }
    if (dmfs_lookup("a.txt") >= 0) {
        console_puts("[unlink-test] A_STILL_PRESENT\n");
        for (;;) asm volatile("hlt");
    }
    console_puts("[unlink-test] A_UNLINK_OK\n");

    /* Unlinking a missing file returns ENOENT. */
    if (dmfs_unlink(dmfs_lookup("nope.txt")) != XHG_ENOENT) {
        console_puts("[unlink-test] MISSING_UNLINK_FAIL\n");
        for (;;) asm volatile("hlt");
    }

    /* Create b.txt; it must reuse the freed run at a_start. */
    i32 ib = dmfs_create("b.txt");
    if (ib < 0) {
        console_puts("[unlink-test] create b.txt failed\n");
        for (;;) asm volatile("hlt");
    }
    if (dmfs_write(ib, ul_b, xhg_strlen(ul_b)) < 0) {
        console_puts("[unlink-test] write b.txt failed\n");
        for (;;) asm volatile("hlt");
    }
    for (int i = 0; i < 64; i++) buf[i] = 0;
    if (dmfs_read(ib, buf, sizeof(buf) - 1) < 0) {
        console_puts("[unlink-test] read b.txt failed\n");
        for (;;) asm volatile("hlt");
    }
    if (xhg_strcmp(buf, ul_b) != 0) {
        console_puts("[unlink-test] B_READ_FAIL: ");
        console_puts(buf);
        console_puts("\n");
        for (;;) asm volatile("hlt");
    }
    u32 b_start = dmfs_entry_start(ib);
    if (b_start != a_start) {
        console_puts("[unlink-test] REUSE_FAIL b_start=");
        print_dec((u64)b_start);
        console_puts(" expected=");
        print_dec((u64)a_start);
        console_puts("\n");
        for (;;) asm volatile("hlt");
    }
    console_puts("[unlink-test] REUSE_OK start=");
    print_dec((u64)b_start);
    console_puts("\n");

    console_puts("[unlink-test] DISK_UNLINK_OK\n");
    for (;;) asm volatile("hlt");
}
#endif

/* V1.6: persistence verify after a second boot against the same disk. a.txt
 * must stay deleted and b.txt must still read back. Only compiled into the
 * XHG_AUTO_DISK_UNLINK_VERIFY test image. */
#ifdef XHG_AUTO_DISK_UNLINK_VERIFY
void shell_disk_unlink_verify(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[unlink-verify] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    if (dmfs_mount() != XHG_OK) {
        console_puts("[unlink-verify] mount failed\n");
        for (;;) asm volatile("hlt");
    }
    if (dmfs_lookup("a.txt") >= 0) {
        console_puts("[unlink-verify] A_RESURRECTED\n");
        for (;;) asm volatile("hlt");
    }
    i32 ib = dmfs_lookup("b.txt");
    if (ib < 0) {
        console_puts("[unlink-verify] b.txt not found\n");
        for (;;) asm volatile("hlt");
    }
    char buf[64];
    for (int i = 0; i < 64; i++) buf[i] = 0;
    if (dmfs_read(ib, buf, sizeof(buf) - 1) < 0) {
        console_puts("[unlink-verify] read failed\n");
        for (;;) asm volatile("hlt");
    }
    if (xhg_strcmp(buf, "XHG delete test B") == 0) {
        console_puts("[unlink-verify] DISK_UNLINK_PERSIST_OK: ");
        console_puts(buf);
        console_puts("\n");
    } else {
        console_puts("[unlink-verify] DISK_UNLINK_PERSIST_FAIL: ");
        console_puts(buf);
        console_puts("\n");
    }
    for (;;) asm volatile("hlt");
}
#endif

/* V1.7: user-program disk persistence regression. Mounts the disk MFS, then
 * launches u_f which writes persist.txt through the OPEN/FWRITE/READ syscalls
 * and reads it back. Only compiled into the XHG_AUTO_DISK_USER test image. */
#ifdef XHG_AUTO_DISK_USER
extern const u8 _binary_u_f_elf_start[];
extern const u8 _binary_u_f_elf_end[];

void shell_disk_user_test(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[disk-user] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[disk-user] ATA device on 0x");
    print_dec((u64)base);
    console_puts("\n");

    if (dmfs_mount() != XHG_OK) {
        console_puts("[disk-user] mount failed\n");
        for (;;) asm volatile("hlt");
    }

    uproc_init();
    u64 f_size = (u64)_binary_u_f_elf_end - (u64)_binary_u_f_elf_start;
    i32 pf = uproc_create("u_f", _binary_u_f_elf_start, f_size);
    if (pf < 0) {
        console_puts("[disk-user] u_f create failed\n");
        for (;;) asm volatile("hlt");
    }
    console_puts("[disk-user] launched u_f pid=");
    print_dec((u64)pf);
    console_puts("\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[disk-user] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}
#endif

/* V1.7: persistence verify after a second boot. Mounts the disk, reads
 * persist.txt back and compares to the payload u_f wrote. Only compiled into
 * the XHG_AUTO_DISK_USER_VERIFY test image. */
#ifdef XHG_AUTO_DISK_USER_VERIFY
static const char du_payload[] = "XHG disk persist OK\n";

void shell_disk_user_verify(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[disk-user-verify] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    if (dmfs_mount() != XHG_OK) {
        console_puts("[disk-user-verify] mount failed\n");
        for (;;) asm volatile("hlt");
    }
    i32 idx = dmfs_lookup("persist.txt");
    if (idx < 0) {
        console_puts("[disk-user-verify] persist.txt not found\n");
        for (;;) asm volatile("hlt");
    }
    char buf[64];
    for (int i = 0; i < 64; i++) buf[i] = 0;
    i32 r = dmfs_read(idx, buf, sizeof(buf) - 1);
    if (r < 0) {
        console_puts("[disk-user-verify] read failed\n");
        for (;;) asm volatile("hlt");
    }
    if (xhg_strcmp(buf, du_payload) == 0) {
        console_puts("[disk-user-verify] DISK_USER_PERSIST_OK: ");
        console_puts(buf);
        console_puts("\n");
    } else {
        console_puts("[disk-user-verify] DISK_USER_PERSIST_FAIL: ");
        console_puts(buf);
        console_puts("\n");
    }
    for (;;) asm volatile("hlt");
}
#endif

/* V1.15: multi-file coexistence, bitmap accounting and delete/reuse
 * regression. Mounts the disk MFS, creates six files of varying sizes with
 * distinct payloads, reads each back, checks disjoint sector runs and runs
 * dmfs_verify; deletes m2/m5, verifies the bitmap, then creates m7 which
 * reuses freed sectors and confirms the surviving files still read back.
 * Only compiled into the XHG_AUTO_DISK_MULTI test image. */
#ifdef XHG_AUTO_DISK_MULTI
static char multi_buf[4096];
static char multi_rbuf[4096];

static void multi_fill(char *buf, u32 len, u8 seed)
{
    for (u32 i = 0; i < len; i++)
        buf[i] = (char)(seed + (i % 26));
}

void shell_disk_multi_test(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[multi] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[multi] ATA device on 0x");
    print_dec((u64)base);
    console_puts("\n");

    if (dmfs_mount() != XHG_OK) {
        console_puts("[multi] mount failed\n");
        for (;;) asm volatile("hlt");
    }

    struct { const char *name; u32 len; u8 seed; } files[6] = {
        { "m1.txt", 16,   'A' },
        { "m2.txt", 512,  'B' },
        { "m3.txt", 1000, 'C' },
        { "m4.txt", 300,  'D' },
        { "m5.txt", 2048, 'E' },
        { "m6.txt", 700,  'F' },
    };
    i32 idx[6];
    u32 start[6];
    for (int k = 0; k < 6; k++) {
        idx[k] = dmfs_create(files[k].name);
        if (idx[k] < 0) {
            console_puts("[multi] create fail: ");
            console_puts(files[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
        multi_fill(multi_buf, files[k].len, files[k].seed);
        if (dmfs_write(idx[k], multi_buf, files[k].len) < 0) {
            console_puts("[multi] write fail: ");
            console_puts(files[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
        for (u32 i = 0; i < sizeof(multi_rbuf); i++) multi_rbuf[i] = 0;
        i32 r = dmfs_read(idx[k], multi_rbuf, files[k].len);
        if (r != (i32)files[k].len) {
            console_puts("[multi] read len fail: ");
            console_puts(files[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
        for (u32 i = 0; i < files[k].len; i++) {
            if (multi_rbuf[i] != multi_buf[i]) {
                console_puts("[multi] read mismatch: ");
                console_puts(files[k].name);
                console_puts("\n");
                for (;;) asm volatile("hlt");
            }
        }
        start[k] = dmfs_entry_start(idx[k]);
        console_puts("[multi] ");
        console_puts(files[k].name);
        console_puts(" ok start=");
        print_dec((u64)start[k]);
        console_puts("\n");
    }

    /* Sector runs must be disjoint. */
    for (int a = 0; a < 6; a++) {
        for (int b = a + 1; b < 6; b++) {
            u32 sa = start[a], ea = sa + (files[a].len + 511) / 512;
            u32 sb = start[b], eb = sb + (files[b].len + 511) / 512;
            if (sa < eb && sb < ea) {
                console_puts("[multi] overlap between files\n");
                for (;;) asm volatile("hlt");
            }
        }
    }
    if (dmfs_verify() != XHG_OK) {
        console_puts("[multi] verify fail after create\n");
        for (;;) asm volatile("hlt");
    }
    console_puts("[multi] VERIFY_OK\n");

    /* Delete m2 and m5; entries gone, bitmap still consistent. */
    if (dmfs_unlink(idx[1]) != XHG_OK) {
        console_puts("[multi] unlink m2 fail\n");
        for (;;) asm volatile("hlt");
    }
    if (dmfs_unlink(idx[4]) != XHG_OK) {
        console_puts("[multi] unlink m5 fail\n");
        for (;;) asm volatile("hlt");
    }
    if (dmfs_lookup("m2.txt") >= 0 || dmfs_lookup("m5.txt") >= 0) {
        console_puts("[multi] deleted file still present\n");
        for (;;) asm volatile("hlt");
    }
    if (dmfs_verify() != XHG_OK) {
        console_puts("[multi] verify fail after unlink\n");
        for (;;) asm volatile("hlt");
    }
    console_puts("[multi] UNLINK_OK\n");

    /* Create m7; it must land in a freed run and read back. */
    i32 i7 = dmfs_create("m7.txt");
    if (i7 < 0) {
        console_puts("[multi] create m7 fail\n");
        for (;;) asm volatile("hlt");
    }
    multi_fill(multi_buf, 1024, 'G');
    if (dmfs_write(i7, multi_buf, 1024) < 0) {
        console_puts("[multi] write m7 fail\n");
        for (;;) asm volatile("hlt");
    }
    for (u32 i = 0; i < sizeof(multi_rbuf); i++) multi_rbuf[i] = 0;
    if (dmfs_read(i7, multi_rbuf, 1024) != 1024) {
        console_puts("[multi] read m7 len fail\n");
        for (;;) asm volatile("hlt");
    }
    for (u32 i = 0; i < 1024; i++) {
        if (multi_rbuf[i] != multi_buf[i]) {
            console_puts("[multi] m7 mismatch\n");
            for (;;) asm volatile("hlt");
        }
    }
    u32 s7 = dmfs_entry_start(i7);
    /* m7 must reuse a freed run: m2's 1-sector run or m5's 4-sector run. */
    u32 m2_end = start[1] + 1;
    u32 m5_end = start[4] + (files[4].len + 511) / 512;
    int reused = (s7 >= start[1] && s7 < m2_end) || (s7 >= start[4] && s7 < m5_end);
    if (!reused) {
        console_puts("[multi] m7 did not reuse freed run s7=");
        print_dec((u64)s7);
        console_puts("\n");
        for (;;) asm volatile("hlt");
    }
    console_puts("[multi] m7 ok start=");
    print_dec((u64)s7);
    console_puts(" reused\n");
    if (dmfs_verify() != XHG_OK) {
        console_puts("[multi] verify fail after m7\n");
        for (;;) asm volatile("hlt");
    }

    /* Surviving files m1/m3/m4/m6 still read correctly. */
    int surv[] = { 0, 2, 3, 5 };
    for (int k = 0; k < 4; k++) {
        int fi = surv[k];
        multi_fill(multi_buf, files[fi].len, files[fi].seed);
        for (u32 i = 0; i < sizeof(multi_rbuf); i++) multi_rbuf[i] = 0;
        if (dmfs_read(idx[fi], multi_rbuf, files[fi].len) != (i32)files[fi].len) {
            console_puts("[multi] survivor read fail\n");
            for (;;) asm volatile("hlt");
        }
        for (u32 i = 0; i < files[fi].len; i++) {
            if (multi_rbuf[i] != multi_buf[i]) {
                console_puts("[multi] survivor mismatch\n");
                for (;;) asm volatile("hlt");
            }
        }
    }
    console_puts("[multi] SURVIVORS_OK\n");
    console_puts("[multi] DISK_MULTI_OK\n");
    for (;;) asm volatile("hlt");
}
#endif

/* V1.16: defrag compaction regression. Creates m1..m6 with varying lengths,
 * deletes m2/m5 to leave holes, runs dmfs_defrag(), then checks that the
 * surviving files form a contiguous prefix from sector 5, read back correctly,
 * and that a new file m8 allocates in the coalesced tail. Only compiled into
 * the XHG_AUTO_DISK_DEFRAG test image. */
#ifdef XHG_AUTO_DISK_DEFRAG
static char defrag_buf[4096];
static char defrag_rbuf[4096];

static void defrag_fill(char *buf, u32 len, u8 seed)
{
    for (u32 i = 0; i < len; i++)
        buf[i] = (char)(seed + (i % 26));
}

void shell_disk_defrag_test(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[defrag] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[defrag] ATA device on 0x");
    print_dec((u64)base);
    console_puts("\n");

    if (dmfs_mount() != XHG_OK) {
        console_puts("[defrag] mount failed\n");
        for (;;) asm volatile("hlt");
    }

    struct { const char *name; u32 len; u8 seed; } files[6] = {
        { "m1.txt", 16,   'A' },
        { "m2.txt", 512,  'B' },
        { "m3.txt", 1000, 'C' },
        { "m4.txt", 300,  'D' },
        { "m5.txt", 2048, 'E' },
        { "m6.txt", 700,  'F' },
    };
    i32 idx[6];
    for (int k = 0; k < 6; k++) {
        idx[k] = dmfs_create(files[k].name);
        if (idx[k] < 0) {
            console_puts("[defrag] create fail: ");
            console_puts(files[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
        defrag_fill(defrag_buf, files[k].len, files[k].seed);
        if (dmfs_write(idx[k], defrag_buf, files[k].len) < 0) {
            console_puts("[defrag] write fail: ");
            console_puts(files[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
        for (u32 i = 0; i < sizeof(defrag_rbuf); i++) defrag_rbuf[i] = 0;
        if (dmfs_read(idx[k], defrag_rbuf, files[k].len) != (i32)files[k].len) {
            console_puts("[defrag] read len fail: ");
            console_puts(files[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
        for (u32 i = 0; i < files[k].len; i++) {
            if (defrag_rbuf[i] != defrag_buf[i]) {
                console_puts("[defrag] read mismatch: ");
                console_puts(files[k].name);
                console_puts("\n");
                for (;;) asm volatile("hlt");
            }
        }
    }
    if (dmfs_verify() != XHG_OK) {
        console_puts("[defrag] verify fail after create\n");
        for (;;) asm volatile("hlt");
    }

    /* Delete m2 and m5 to leave holes. */
    if (dmfs_unlink(idx[1]) != XHG_OK) {
        console_puts("[defrag] unlink m2 fail\n");
        for (;;) asm volatile("hlt");
    }
    if (dmfs_unlink(idx[4]) != XHG_OK) {
        console_puts("[defrag] unlink m5 fail\n");
        for (;;) asm volatile("hlt");
    }
    if (dmfs_verify() != XHG_OK) {
        console_puts("[defrag] verify fail after unlink\n");
        for (;;) asm volatile("hlt");
    }
    console_puts("[defrag] UNLINK_OK\n");

    /* Compact the surviving files into a contiguous prefix. */
    if (dmfs_defrag() != XHG_OK) {
        console_puts("[defrag] defrag fail\n");
        for (;;) asm volatile("hlt");
    }
    if (dmfs_verify() != XHG_OK) {
        console_puts("[defrag] verify fail after defrag\n");
        for (;;) asm volatile("hlt");
    }
    console_puts("[defrag] DEFRAG_OK\n");

    /* Survivors m1/m3/m4/m6 must form a contiguous prefix from DMFS_DATA_START
     * (sector 7 after V1.23 widened the directory to 32 entries). */
    int surv[] = { 0, 2, 3, 5 };
    u32 expect = 7;
    u32 compacted_end = 7;
    for (int k = 0; k < 4; k++) {
        int fi = surv[k];
        u32 s = dmfs_entry_start(idx[fi]);
        u32 secs = (files[fi].len + 511) / 512;
        if (s != expect) {
            console_puts("[defrag] prefix gap: ");
            console_puts(files[fi].name);
            console_puts(" start=");
            print_dec((u64)s);
            console_puts(" expect=");
            print_dec((u64)expect);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
        expect = s + secs;
        compacted_end = expect;
    }
    console_puts("[defrag] PREFIX_OK end=");
    print_dec((u64)compacted_end);
    console_puts("\n");

    /* Survivors still read back correctly after moving. */
    for (int k = 0; k < 4; k++) {
        int fi = surv[k];
        defrag_fill(defrag_buf, files[fi].len, files[fi].seed);
        for (u32 i = 0; i < sizeof(defrag_rbuf); i++) defrag_rbuf[i] = 0;
        if (dmfs_read(idx[fi], defrag_rbuf, files[fi].len) != (i32)files[fi].len) {
            console_puts("[defrag] survivor read fail\n");
            for (;;) asm volatile("hlt");
        }
        for (u32 i = 0; i < files[fi].len; i++) {
            if (defrag_rbuf[i] != defrag_buf[i]) {
                console_puts("[defrag] survivor mismatch\n");
                for (;;) asm volatile("hlt");
            }
        }
    }
    console_puts("[defrag] SURVIVORS_OK\n");

    /* New file m8 must allocate in the coalesced tail after the prefix. */
    i32 i8 = dmfs_create("m8.txt");
    if (i8 < 0) {
        console_puts("[defrag] create m8 fail\n");
        for (;;) asm volatile("hlt");
    }
    defrag_fill(defrag_buf, 1024, 'G');
    if (dmfs_write(i8, defrag_buf, 1024) < 0) {
        console_puts("[defrag] write m8 fail\n");
        for (;;) asm volatile("hlt");
    }
    for (u32 i = 0; i < sizeof(defrag_rbuf); i++) defrag_rbuf[i] = 0;
    if (dmfs_read(i8, defrag_rbuf, 1024) != 1024) {
        console_puts("[defrag] m8 read len fail\n");
        for (;;) asm volatile("hlt");
    }
    for (u32 i = 0; i < 1024; i++) {
        if (defrag_rbuf[i] != defrag_buf[i]) {
            console_puts("[defrag] m8 mismatch\n");
            for (;;) asm volatile("hlt");
        }
    }
    u32 s8 = dmfs_entry_start(i8);
    if (s8 < compacted_end) {
        console_puts("[defrag] m8 allocated inside prefix s8=");
        print_dec((u64)s8);
        console_puts("\n");
        for (;;) asm volatile("hlt");
    }
    if (dmfs_verify() != XHG_OK) {
        console_puts("[defrag] verify fail after m8\n");
        for (;;) asm volatile("hlt");
    }
    console_puts("[defrag] m8 ok start=");
    print_dec((u64)s8);
    console_puts(" tail\n");
    console_puts("[defrag] DISK_DEFRAG_OK\n");
    for (;;) asm volatile("hlt");
}
#endif

/* V1.10: ring-3 channel wait/wake regression. Launches u_g (waits on channel
 * 7) and u_h (wakes channel 7). u_g blocks, u_h wakes it, u_g resumes and
 * exits 0; user_exit_halt dumps both exit codes. Only compiled into the
 * XHG_AUTO_WAIT test image. */
#ifdef XHG_AUTO_WAIT
extern const u8 _binary_u_g_elf_start[];
extern const u8 _binary_u_g_elf_end[];
extern const u8 _binary_u_h_elf_start[];
extern const u8 _binary_u_h_elf_end[];

void shell_wait_test(void)
{
    uproc_init();

    u64 g_size = (u64)_binary_u_g_elf_end - (u64)_binary_u_g_elf_start;
    i32 pg = uproc_create("u_g", _binary_u_g_elf_start, g_size);
    if (pg < 0) {
        console_puts("[wait-test] u_g create failed\n");
        for (;;) asm volatile("hlt");
    }

    u64 h_size = (u64)_binary_u_h_elf_end - (u64)_binary_u_h_elf_start;
    i32 ph = uproc_create("u_h", _binary_u_h_elf_start, h_size);
    if (ph < 0) {
        console_puts("[wait-test] u_h create failed\n");
        for (;;) asm volatile("hlt");
    }

    console_puts("[wait-test] launched u_g pid=");
    print_dec((u64)pg);
    console_puts(" u_h pid=");
    print_dec((u64)ph);
    console_puts("\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[wait-test] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}
#endif

/* V1.11: FIFO wake-one + timeout regression.
 * u_i waits channel 8 with 40-tick timeout (expect ETIMEDOUT -9); u_j/u_k
 * block on channel 9; u_l wakes count=1 (oldest u_j resumes first); u_m
 * wakes all (u_k resumes); u_n spins on ticks to keep scheduling alive.
 * Only compiled into the XHG_AUTO_WAIT2 test image. */
#ifdef XHG_AUTO_WAIT2
extern const u8 _binary_u_i_elf_start[];
extern const u8 _binary_u_i_elf_end[];
extern const u8 _binary_u_j_elf_start[];
extern const u8 _binary_u_j_elf_end[];
extern const u8 _binary_u_k_elf_start[];
extern const u8 _binary_u_k_elf_end[];
extern const u8 _binary_u_l_elf_start[];
extern const u8 _binary_u_l_elf_end[];
extern const u8 _binary_u_m_elf_start[];
extern const u8 _binary_u_m_elf_end[];
extern const u8 _binary_u_n_elf_start[];
extern const u8 _binary_u_n_elf_end[];

void shell_wait2_test(void)
{
    uproc_init();

    struct { const char *name; const u8 *s; const u8 *e; } procs[6] = {
        { "u_i", _binary_u_i_elf_start, _binary_u_i_elf_end },
        { "u_j", _binary_u_j_elf_start, _binary_u_j_elf_end },
        { "u_k", _binary_u_k_elf_start, _binary_u_k_elf_end },
        { "u_l", _binary_u_l_elf_start, _binary_u_l_elf_end },
        { "u_m", _binary_u_m_elf_start, _binary_u_m_elf_end },
        { "u_n", _binary_u_n_elf_start, _binary_u_n_elf_end },
    };
    for (int k = 0; k < 6; k++) {
        u64 sz = (u64)procs[k].e - (u64)procs[k].s;
        i32 pid = uproc_create(procs[k].name, procs[k].s, sz);
        if (pid < 0) {
            console_puts("[wait2-test] create failed: ");
            console_puts(procs[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
    }

    console_puts("[wait2-test] launched u_i..u_n\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[wait2-test] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}
#endif

/* V1.12: counting semaphore regression.
 * u_o SEM_INIT(0,2); u_p/u_q consume the two tokens; u_r blocks on sem0;
 * u_s spins to tick 30 then SEM_POST(0) wakes u_r; u_t waits sem1 with a
 * 40-tick timeout and expects XHG_ETIMEDOUT. Only compiled into the
 * XHG_AUTO_SEM test image. */
#ifdef XHG_AUTO_SEM
extern const u8 _binary_u_o_elf_start[];
extern const u8 _binary_u_o_elf_end[];
extern const u8 _binary_u_p_elf_start[];
extern const u8 _binary_u_p_elf_end[];
extern const u8 _binary_u_q_elf_start[];
extern const u8 _binary_u_q_elf_end[];
extern const u8 _binary_u_r_elf_start[];
extern const u8 _binary_u_r_elf_end[];
extern const u8 _binary_u_s_elf_start[];
extern const u8 _binary_u_s_elf_end[];
extern const u8 _binary_u_t_elf_start[];
extern const u8 _binary_u_t_elf_end[];

void shell_sem_test(void)
{
    uproc_init();

    struct { const char *name; const u8 *s; const u8 *e; } procs[6] = {
        { "u_o", _binary_u_o_elf_start, _binary_u_o_elf_end },
        { "u_p", _binary_u_p_elf_start, _binary_u_p_elf_end },
        { "u_q", _binary_u_q_elf_start, _binary_u_q_elf_end },
        { "u_r", _binary_u_r_elf_start, _binary_u_r_elf_end },
        { "u_s", _binary_u_s_elf_start, _binary_u_s_elf_end },
        { "u_t", _binary_u_t_elf_start, _binary_u_t_elf_end },
    };
    for (int k = 0; k < 6; k++) {
        u64 sz = (u64)procs[k].e - (u64)procs[k].s;
        i32 pid = uproc_create(procs[k].name, procs[k].s, sz);
        if (pid < 0) {
            console_puts("[sem-test] create failed: ");
            console_puts(procs[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
    }

    console_puts("[sem-test] launched u_o..u_t\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[sem-test] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}
#endif

/* V1.13: multi-token concurrency, timeout retry and token cap regression.
 * u_v SEM_INIT(0,3); u_w/u_x/u_y each consume one token immediately; u_z
 * waits sem0 with a 30-tick timeout, gets -9, retries and is woken by u_aa's
 * POST; u_aa spins to tick 40, POSTs sem0, stores two tokens on sem1, then
 * fills sem2 to the 1024 cap and expects ERANGE; u_ab reads sem1 count=2 and
 * consumes both stored tokens. Only compiled into XHG_AUTO_SEM2 image. */
#ifdef XHG_AUTO_SEM2
extern const u8 _binary_u_v_elf_start[];
extern const u8 _binary_u_v_elf_end[];
extern const u8 _binary_u_w_elf_start[];
extern const u8 _binary_u_w_elf_end[];
extern const u8 _binary_u_x_elf_start[];
extern const u8 _binary_u_x_elf_end[];
extern const u8 _binary_u_y_elf_start[];
extern const u8 _binary_u_y_elf_end[];
extern const u8 _binary_u_z_elf_start[];
extern const u8 _binary_u_z_elf_end[];
extern const u8 _binary_u_aa_elf_start[];
extern const u8 _binary_u_aa_elf_end[];
extern const u8 _binary_u_ab_elf_start[];
extern const u8 _binary_u_ab_elf_end[];

void shell_sem2_test(void)
{
    uproc_init();

    struct { const char *name; const u8 *s; const u8 *e; } procs[7] = {
        { "u_v",  _binary_u_v_elf_start,  _binary_u_v_elf_end },
        { "u_w",  _binary_u_w_elf_start,  _binary_u_w_elf_end },
        { "u_x",  _binary_u_x_elf_start,  _binary_u_x_elf_end },
        { "u_y",  _binary_u_y_elf_start,  _binary_u_y_elf_end },
        { "u_z",  _binary_u_z_elf_start,  _binary_u_z_elf_end },
        { "u_aa", _binary_u_aa_elf_start, _binary_u_aa_elf_end },
        { "u_ab", _binary_u_ab_elf_start, _binary_u_ab_elf_end },
    };
    for (int k = 0; k < 7; k++) {
        u64 sz = (u64)procs[k].e - (u64)procs[k].s;
        i32 pid = uproc_create(procs[k].name, procs[k].s, sz);
        if (pid < 0) {
            console_puts("[sem2-test] create failed: ");
            console_puts(procs[k].name);
            console_puts(" rc=");
            {
                char buf[12];
                int n = 0;
                i32 v = pid;
                if (v < 0) { console_putc('-'); v = -v; }
                if (v == 0) buf[n++] = '0';
                while (v > 0) { buf[n++] = '0' + (v % 10); v /= 10; }
                while (n > 0) console_putc(buf[--n]);
            }
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
    }

    console_puts("[sem2-test] launched u_v..u_ab\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[sem2-test] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}
#endif

/* V1.14: SEM_DESTROY wake + multi-round timeout retry regression.
 * u_ac blocks on sem0; u_ad spins to tick 30 then SEM_DESTROY(0), u_ac
 * resumes with XHG_EDESTROY (-10) and exits 0. u_ae does three 10-tick
 * timeout rounds on sem1, then blocks infinite; u_af posts sem1 at tick 40
 * and u_ae resumes with rax=0. u_ag inits sem2 with 5 tokens, destroys it,
 * and SEM_COUNT(2) must read 0. Only compiled into XHG_AUTO_SEM3 image. */
#ifdef XHG_AUTO_SEM3
extern const u8 _binary_u_ac_elf_start[];
extern const u8 _binary_u_ac_elf_end[];
extern const u8 _binary_u_ad_elf_start[];
extern const u8 _binary_u_ad_elf_end[];
extern const u8 _binary_u_ae_elf_start[];
extern const u8 _binary_u_ae_elf_end[];
extern const u8 _binary_u_af_elf_start[];
extern const u8 _binary_u_af_elf_end[];
extern const u8 _binary_u_ag_elf_start[];
extern const u8 _binary_u_ag_elf_end[];

void shell_sem3_test(void)
{
    uproc_init();

    struct { const char *name; const u8 *s; const u8 *e; } procs[5] = {
        { "u_ac", _binary_u_ac_elf_start, _binary_u_ac_elf_end },
        { "u_ad", _binary_u_ad_elf_start, _binary_u_ad_elf_end },
        { "u_ae", _binary_u_ae_elf_start, _binary_u_ae_elf_end },
        { "u_af", _binary_u_af_elf_start, _binary_u_af_elf_end },
        { "u_ag", _binary_u_ag_elf_start, _binary_u_ag_elf_end },
    };
    for (int k = 0; k < 5; k++) {
        u64 sz = (u64)procs[k].e - (u64)procs[k].s;
        i32 pid = uproc_create(procs[k].name, procs[k].s, sz);
        if (pid < 0) {
            console_puts("[sem3-test] create failed: ");
            console_puts(procs[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
    }

    console_puts("[sem3-test] launched u_ac..u_ag\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[sem3-test] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}
#endif

/* V1.17: SEM_DESTROY vs timeout boundary + destroy/reinit race regression.
 * u_ah blocks on sem0 with a 30-tick timeout; u_ai destroys sem0 at tick 5,
 * so u_ah resumes with XHG_EDESTROY (-10) before its deadline. u_aj waits on
 * sem1 with a 5-tick timeout, expires with XHG_ETIMEDOUT (-9), then destroys
 * the empty sem1 (returns 0). u_ak blocks on sem2 infinite; u_al destroys at
 * tick 10 (EDESTROY); u_ak re-blocks on the fresh incarnation and u_am
 * re-initializes sem2 with 3 tokens at tick 15, waking u_ak via the V1.17
 * wake-on-init path. Only compiled into XHG_AUTO_SEM4 image. */
#ifdef XHG_AUTO_SEM4
extern const u8 _binary_u_ah_elf_start[];
extern const u8 _binary_u_ah_elf_end[];
extern const u8 _binary_u_ai_elf_start[];
extern const u8 _binary_u_ai_elf_end[];
extern const u8 _binary_u_aj_elf_start[];
extern const u8 _binary_u_aj_elf_end[];
extern const u8 _binary_u_ak_elf_start[];
extern const u8 _binary_u_ak_elf_end[];
extern const u8 _binary_u_al_elf_start[];
extern const u8 _binary_u_al_elf_end[];
extern const u8 _binary_u_am_elf_start[];
extern const u8 _binary_u_am_elf_end[];

void shell_sem4_test(void)
{
    uproc_init();

    struct { const char *name; const u8 *s; const u8 *e; } procs[6] = {
        { "u_ah", _binary_u_ah_elf_start, _binary_u_ah_elf_end },
        { "u_ai", _binary_u_ai_elf_start, _binary_u_ai_elf_end },
        { "u_aj", _binary_u_aj_elf_start, _binary_u_aj_elf_end },
        { "u_ak", _binary_u_ak_elf_start, _binary_u_ak_elf_end },
        { "u_al", _binary_u_al_elf_start, _binary_u_al_elf_end },
        { "u_am", _binary_u_am_elf_start, _binary_u_am_elf_end },
    };
    for (int k = 0; k < 6; k++) {
        u64 sz = (u64)procs[k].e - (u64)procs[k].s;
        i32 pid = uproc_create(procs[k].name, procs[k].s, sz);
        if (pid < 0) {
            console_puts("[sem4-test] create failed: ");
            console_puts(procs[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
    }

    console_puts("[sem4-test] launched u_ah..u_am\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[sem4-test] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}
#endif

/* V1.18: multi-process concurrent disk write + MFS lock regression.
 * Mounts the disk MFS, launches u_an..u_as which each open c1..c6.txt with
 * O_CREAT|O_WRONLY, yield after open to interleave, fill a seeded payload,
 * FWRITE it, close and exit 0. After all processes exit, user_exit_halt calls
 * shell_disk_concurrent_verify() which runs dmfs_verify and reads every file
 * back against its seed pattern. Only compiled into XHG_AUTO_DISK_CONCURRENT. */
#ifdef XHG_AUTO_DISK_CONCURRENT
extern const u8 _binary_u_an_elf_start[];
extern const u8 _binary_u_an_elf_end[];
extern const u8 _binary_u_ao_elf_start[];
extern const u8 _binary_u_ao_elf_end[];
extern const u8 _binary_u_ap_elf_start[];
extern const u8 _binary_u_ap_elf_end[];
extern const u8 _binary_u_aq_elf_start[];
extern const u8 _binary_u_aq_elf_end[];
extern const u8 _binary_u_ar_elf_start[];
extern const u8 _binary_u_ar_elf_end[];
extern const u8 _binary_u_as_elf_start[];
extern const u8 _binary_u_as_elf_end[];

void shell_disk_concurrent_test(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[concurrent] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[concurrent] ATA device on 0x");
    print_dec((u64)base);
    console_puts("\n");

    if (dmfs_mount() != XHG_OK) {
        console_puts("[concurrent] mount failed\n");
        for (;;) asm volatile("hlt");
    }

    uproc_init();

    struct { const char *name; const u8 *s; const u8 *e; } procs[6] = {
        { "u_an", _binary_u_an_elf_start, _binary_u_an_elf_end },
        { "u_ao", _binary_u_ao_elf_start, _binary_u_ao_elf_end },
        { "u_ap", _binary_u_ap_elf_start, _binary_u_ap_elf_end },
        { "u_aq", _binary_u_aq_elf_start, _binary_u_aq_elf_end },
        { "u_ar", _binary_u_ar_elf_start, _binary_u_ar_elf_end },
        { "u_as", _binary_u_as_elf_start, _binary_u_as_elf_end },
    };
    for (int k = 0; k < 6; k++) {
        u64 sz = (u64)procs[k].e - (u64)procs[k].s;
        i32 pid = uproc_create(procs[k].name, procs[k].s, sz);
        if (pid < 0) {
            console_puts("[concurrent] create failed: ");
            console_puts(procs[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
    }

    console_puts("[concurrent] launched u_an..u_as\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[concurrent] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}

/* Called from user_exit_halt after all six processes exited. Verifies the
 * bitmap/directory consistency and reads each file back against its seed. */
void shell_disk_concurrent_verify(void)
{
    if (dmfs_verify() != XHG_OK) {
        console_puts("[concurrent] VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }

    struct { const char *name; u32 len; u8 seed; } files[6] = {
        { "c1.txt", 64,   'A' },
        { "c2.txt", 128,  'B' },
        { "c3.txt", 256,  'C' },
        { "c4.txt", 512,  'D' },
        { "c5.txt", 1000, 'E' },
        { "c6.txt", 300,  'F' },
    };
    static char crbuf[1024];
    for (int k = 0; k < 6; k++) {
        i32 idx = dmfs_lookup(files[k].name);
        if (idx < 0) {
            console_puts("[concurrent] missing ");
            console_puts(files[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
        for (u32 i = 0; i < sizeof(crbuf); i++) crbuf[i] = 0;
        i32 r = dmfs_read(idx, crbuf, files[k].len);
        if (r != (i32)files[k].len) {
            console_puts("[concurrent] read len fail: ");
            console_puts(files[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
        for (u32 i = 0; i < files[k].len; i++) {
            if (crbuf[i] != (char)files[k].seed) {
                console_puts("[concurrent] mismatch: ");
                console_puts(files[k].name);
                console_puts(" i=");
                print_dec((u64)i);
                console_puts("\n");
                for (;;) asm volatile("hlt");
            }
        }
        console_puts("[concurrent] ");
        console_puts(files[k].name);
        console_puts(" ok\n");
    }
    console_puts("[concurrent] CONCURRENT_OK\n");
}
#endif

/* V1.19: global fd table lock regression. Mounts the disk MFS, launches
 * u_at..u_ay which each open pN.txt O_CREAT|O_WRONLY, yield to interleave,
 * write a seeded payload, close, reopen O_RDONLY, read back, close and exit.
 * After all processes exit, shell_fd_lock_verify() runs dmfs_verify, reads
 * each file back against its seed, checks fd table consistency and that no
 * fd slot leaked. Only compiled into XHG_AUTO_FD_LOCK. */
#ifdef XHG_AUTO_FD_LOCK
extern const u8 _binary_u_at_elf_start[];
extern const u8 _binary_u_at_elf_end[];
extern const u8 _binary_u_au_elf_start[];
extern const u8 _binary_u_au_elf_end[];
extern const u8 _binary_u_av_elf_start[];
extern const u8 _binary_u_av_elf_end[];
extern const u8 _binary_u_aw_elf_start[];
extern const u8 _binary_u_aw_elf_end[];
extern const u8 _binary_u_ax_elf_start[];
extern const u8 _binary_u_ax_elf_end[];
extern const u8 _binary_u_ay_elf_start[];
extern const u8 _binary_u_ay_elf_end[];

void shell_fd_lock_test(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[fdlock] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[fdlock] ATA device on 0x");
    print_dec((u64)base);
    console_puts("\n");

    if (dmfs_mount() != XHG_OK) {
        console_puts("[fdlock] mount failed\n");
        for (;;) asm volatile("hlt");
    }

    uproc_init();

    struct { const char *name; const u8 *s; const u8 *e; } procs[6] = {
        { "u_at", _binary_u_at_elf_start, _binary_u_at_elf_end },
        { "u_au", _binary_u_au_elf_start, _binary_u_au_elf_end },
        { "u_av", _binary_u_av_elf_start, _binary_u_av_elf_end },
        { "u_aw", _binary_u_aw_elf_start, _binary_u_aw_elf_end },
        { "u_ax", _binary_u_ax_elf_start, _binary_u_ax_elf_end },
        { "u_ay", _binary_u_ay_elf_start, _binary_u_ay_elf_end },
    };
    for (int k = 0; k < 6; k++) {
        u64 sz = (u64)procs[k].e - (u64)procs[k].s;
        i32 pid = uproc_create(procs[k].name, procs[k].s, sz);
        if (pid < 0) {
            console_puts("[fdlock] create failed: ");
            console_puts(procs[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
    }

    console_puts("[fdlock] launched u_at..u_ay\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[fdlock] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}

/* Called from user_exit_halt after all six processes exited. */
void shell_fd_lock_verify(void)
{
    if (dmfs_verify() != XHG_OK) {
        console_puts("[fdlock] VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_verify() != XHG_OK) {
        console_puts("[fdlock] FD_VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_all_free() != XHG_OK) {
        console_puts("[fdlock] FD_LEAK\n");
        for (;;) asm volatile("hlt");
    }

    struct { const char *name; u32 len; u8 seed; } files[6] = {
        { "p1.txt", 64, 'A' },
        { "p2.txt", 64, 'B' },
        { "p3.txt", 64, 'C' },
        { "p4.txt", 64, 'D' },
        { "p5.txt", 64, 'E' },
        { "p6.txt", 64, 'F' },
    };
    static char crbuf[1024];
    for (int k = 0; k < 6; k++) {
        i32 idx = dmfs_lookup(files[k].name);
        if (idx < 0) {
            console_puts("[fdlock] missing ");
            console_puts(files[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
        for (u32 i = 0; i < sizeof(crbuf); i++) crbuf[i] = 0;
        i32 r = dmfs_read(idx, crbuf, files[k].len);
        if (r != (i32)files[k].len) {
            console_puts("[fdlock] read len fail: ");
            console_puts(files[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
        for (u32 i = 0; i < files[k].len; i++) {
            if (crbuf[i] != (char)files[k].seed) {
                console_puts("[fdlock] mismatch: ");
                console_puts(files[k].name);
                console_puts(" i=");
                print_dec((u64)i);
                console_puts("\n");
                for (;;) asm volatile("hlt");
            }
        }
        console_puts("[fdlock] ");
        console_puts(files[k].name);
        console_puts(" ok\n");
    }
    console_puts("[fdlock] FDLOCK_OK\n");
}
#endif

/* V1.20: per-process fd table isolation regression. Mounts the disk MFS,
 * launches u_ba..u_bf. Each process opens its own file and asserts fd==1
 * (fd numbers are local to the process), yields to interleave, writes, and
 * closes; u_be additionally probes an invalid fd (close/read of fd 99 must
 * return EINVAL). After all exit, shell_fd_perproc_verify() checks the disk
 * bitmap, reads a/b/c back against seeds and confirms all tables are free. */
#ifdef XHG_AUTO_FD_PERPROC
extern const u8 _binary_u_ba_elf_start[];
extern const u8 _binary_u_ba_elf_end[];
extern const u8 _binary_u_bb_elf_start[];
extern const u8 _binary_u_bb_elf_end[];
extern const u8 _binary_u_bc_elf_start[];
extern const u8 _binary_u_bc_elf_end[];
extern const u8 _binary_u_bd_elf_start[];
extern const u8 _binary_u_bd_elf_end[];
extern const u8 _binary_u_be_elf_start[];
extern const u8 _binary_u_be_elf_end[];
extern const u8 _binary_u_bf_elf_start[];
extern const u8 _binary_u_bf_elf_end[];

void shell_fd_perproc_test(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[fdpp] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[fdpp] ATA device on 0x");
    print_dec((u64)base);
    console_puts("\n");

    if (dmfs_mount() != XHG_OK) {
        console_puts("[fdpp] mount failed\n");
        for (;;) asm volatile("hlt");
    }

    uproc_init();

    struct { const char *name; const u8 *s; const u8 *e; } procs[6] = {
        { "u_ba", _binary_u_ba_elf_start, _binary_u_ba_elf_end },
        { "u_bb", _binary_u_bb_elf_start, _binary_u_bb_elf_end },
        { "u_bc", _binary_u_bc_elf_start, _binary_u_bc_elf_end },
        { "u_bd", _binary_u_bd_elf_start, _binary_u_bd_elf_end },
        { "u_be", _binary_u_be_elf_start, _binary_u_be_elf_end },
        { "u_bf", _binary_u_bf_elf_start, _binary_u_bf_elf_end },
    };
    for (int k = 0; k < 6; k++) {
        u64 sz = (u64)procs[k].e - (u64)procs[k].s;
        i32 pid = uproc_create(procs[k].name, procs[k].s, sz);
        if (pid < 0) {
            console_puts("[fdpp] create failed: ");
            console_puts(procs[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
    }

    console_puts("[fdpp] launched u_ba..u_bf\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[fdpp] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}

void shell_fd_perproc_verify(void)
{
    if (dmfs_verify() != XHG_OK) {
        console_puts("[fdpp] VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_verify() != XHG_OK) {
        console_puts("[fdpp] FD_VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_all_free() != XHG_OK) {
        console_puts("[fdpp] FD_LEAK\n");
        for (;;) asm volatile("hlt");
    }

    struct { const char *name; u32 len; u8 seed; } files[6] = {
        { "a.txt", 64, 'A' },
        { "b.txt", 64, 'B' },
        { "c.txt", 64, 'C' },
        { "d.txt", 64, 'D' },
        { "e.txt", 32, 'E' },
        { "f.txt", 32, 'F' },
    };
    static char crbuf[1024];
    for (int k = 0; k < 6; k++) {
        i32 idx = dmfs_lookup(files[k].name);
        if (idx < 0) {
            console_puts("[fdpp] missing ");
            console_puts(files[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
        for (u32 i = 0; i < sizeof(crbuf); i++) crbuf[i] = 0;
        i32 r = dmfs_read(idx, crbuf, files[k].len);
        if (r != (i32)files[k].len) {
            console_puts("[fdpp] read len fail: ");
            console_puts(files[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
        for (u32 i = 0; i < files[k].len; i++) {
            if (crbuf[i] != (char)files[k].seed) {
                console_puts("[fdpp] mismatch: ");
                console_puts(files[k].name);
                console_puts(" i=");
                print_dec((u64)i);
                console_puts("\n");
                for (;;) asm volatile("hlt");
            }
        }
        console_puts("[fdpp] ");
        console_puts(files[k].name);
        console_puts(" ok\n");
    }
    console_puts("[fdpp] PERPROC_OK\n");
}
#endif

/* V1.21: per-process fd quota + fd-number reuse regression.
 * u_bg opens q.txt 16 times (fills the 16-slot table), the 17th open must
 * return EMFILE (-11); it then closes fd 3 and reopens, expecting fd 3 again
 * (slot recycling), and closes all fds before exit. After exit,
 * shell_fd_quota_verify() checks the disk bitmap and that every fd table is
 * empty. Only compiled into XHG_AUTO_FD_QUOTA. */
#ifdef XHG_AUTO_FD_QUOTA
extern const u8 _binary_u_bg_elf_start[];
extern const u8 _binary_u_bg_elf_end[];

void shell_fd_quota_test(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[fdq] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[fdq] ATA device on 0x");
    print_dec((u64)base);
    console_puts("\n");

    if (dmfs_mount() != XHG_OK) {
        console_puts("[fdq] mount failed\n");
        for (;;) asm volatile("hlt");
    }

    uproc_init();

    u64 sz = (u64)_binary_u_bg_elf_end - (u64)_binary_u_bg_elf_start;
    i32 pid = uproc_create("u_bg", _binary_u_bg_elf_start, sz);
    if (pid < 0) {
        console_puts("[fdq] create failed\n");
        for (;;) asm volatile("hlt");
    }

    console_puts("[fdq] launched u_bg\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[fdq] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}

void shell_fd_quota_verify(void)
{
    if (dmfs_verify() != XHG_OK) {
        console_puts("[fdq] VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_all_free() != XHG_OK) {
        console_puts("[fdq] FD_LEAK\n");
        for (;;) asm volatile("hlt");
    }
    console_puts("[fdq] QUOTA_OK\n");
}
#endif

/* V1.22: configurable per-process fd limit regression.
 * u_bh queries the default cap (16), lowers it to 4, opens 4 files, the 5th
 * open must return EMFILE; lowering below the live count fails EINVAL; after
 * closing one fd the cap can be lowered to 3, and a new open is rejected;
 * raising to 8 reopens successfully. After exit, shell_fd_limit_verify()
 * checks the disk bitmap and that every fd table is empty. Only compiled into
 * XHG_AUTO_FD_LIMIT. */
#ifdef XHG_AUTO_FD_LIMIT
extern const u8 _binary_u_bh_elf_start[];
extern const u8 _binary_u_bh_elf_end[];

void shell_fd_limit_test(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[fdl] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[fdl] ATA device on 0x");
    print_dec((u64)base);
    console_puts("\n");

    if (dmfs_mount() != XHG_OK) {
        console_puts("[fdl] mount failed\n");
        for (;;) asm volatile("hlt");
    }

    uproc_init();

    u64 sz = (u64)_binary_u_bh_elf_end - (u64)_binary_u_bh_elf_start;
    i32 pid = uproc_create("u_bh", _binary_u_bh_elf_start, sz);
    if (pid < 0) {
        console_puts("[fdl] create failed\n");
        for (;;) asm volatile("hlt");
    }

    console_puts("[fdl] launched u_bh\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[fdl] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}

void shell_fd_limit_verify(void)
{
    if (dmfs_verify() != XHG_OK) {
        console_puts("[fdl] VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_all_free() != XHG_OK) {
        console_puts("[fdl] FD_LEAK\n");
        for (;;) asm volatile("hlt");
    }
    console_puts("[fdl] FDLIMIT_OK\n");
}
#endif

/* V1.23: system-wide fd budget regression. u_bi opens a1..a10 and blocks on
 * sem0; u_bj opens b1..b10 (global 20 = VFS_GLOBAL_FD_MAX), the 11th open
 * must return EMFILE even though its own per-process cap allows it; closing
 * b1 frees one global slot and the retry succeeds. u_bj posts sem0 to wake
 * u_bi, which closes its fds and exits. After all exit, shell_fd_global_verify()
 * checks the disk bitmap, every fd table and reads the files back. Only
 * compiled into XHG_AUTO_FD_GLOBAL. */
#ifdef XHG_AUTO_FD_GLOBAL
extern const u8 _binary_u_bi_elf_start[];
extern const u8 _binary_u_bi_elf_end[];
extern const u8 _binary_u_bj_elf_start[];
extern const u8 _binary_u_bj_elf_end[];

void shell_fd_global_test(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[fdg] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[fdg] ATA device on 0x");
    print_dec((u64)base);
    console_puts("\n");

    if (dmfs_mount() != XHG_OK) {
        console_puts("[fdg] mount failed\n");
        for (;;) asm volatile("hlt");
    }

    uproc_init();

    u64 sz_i = (u64)_binary_u_bi_elf_end - (u64)_binary_u_bi_elf_start;
    i32 pi = uproc_create("u_bi", _binary_u_bi_elf_start, sz_i);
    if (pi < 0) {
        console_puts("[fdg] create u_bi failed\n");
        for (;;) asm volatile("hlt");
    }
    u64 sz_j = (u64)_binary_u_bj_elf_end - (u64)_binary_u_bj_elf_start;
    i32 pj = uproc_create("u_bj", _binary_u_bj_elf_start, sz_j);
    if (pj < 0) {
        console_puts("[fdg] create u_bj failed\n");
        for (;;) asm volatile("hlt");
    }

    console_puts("[fdg] launched u_bi u_bj\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[fdg] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}

void shell_fd_global_verify(void)
{
    if (dmfs_verify() != XHG_OK) {
        console_puts("[fdg] VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_verify() != XHG_OK) {
        console_puts("[fdg] FD_VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_all_free() != XHG_OK) {
        console_puts("[fdg] FD_LEAK\n");
        for (;;) asm volatile("hlt");
    }

    struct { const char *name; u32 len; u8 seed; } files[20] = {
        { "a1.txt", 1, 'A' }, { "a2.txt", 1, 'A' }, { "a3.txt", 1, 'A' },
        { "a4.txt", 1, 'A' }, { "a5.txt", 1, 'A' }, { "a6.txt", 1, 'A' },
        { "a7.txt", 1, 'A' }, { "a8.txt", 1, 'A' }, { "a9.txt", 1, 'A' },
        { "a10.txt", 1, 'A' },
        { "b1.txt", 1, 'B' }, { "b2.txt", 1, 'B' }, { "b3.txt", 1, 'B' },
        { "b4.txt", 1, 'B' }, { "b5.txt", 1, 'B' }, { "b6.txt", 1, 'B' },
        { "b7.txt", 1, 'B' }, { "b8.txt", 1, 'B' }, { "b9.txt", 1, 'B' },
        { "b10.txt", 1, 'B' },
    };
    static char crbuf[1024];
    for (int k = 0; k < 20; k++) {
        i32 idx = dmfs_lookup(files[k].name);
        if (idx < 0) {
            console_puts("[fdg] missing ");
            console_puts(files[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
        for (u32 i = 0; i < sizeof(crbuf); i++) crbuf[i] = 0;
        i32 r = dmfs_read(idx, crbuf, files[k].len);
        if (r != (i32)files[k].len) {
            console_puts("[fdg] read len fail: ");
            console_puts(files[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
        if (crbuf[0] != (char)files[k].seed) {
            console_puts("[fdg] mismatch: ");
            console_puts(files[k].name);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[fdg] GLOBAL_OK\n");
}
#endif

/* V1.24: per-fd independent file offset regression. u_bk creates off.txt,
 * writes 16 bytes, then reads in chunks (position advances), seeks back to 0,
 * opens a second fd and reads from its own position while the first fd keeps
 * its place, seeks to 4 and overwrites with "XXXX", and finally reads the
 * whole file back. After exit, shell_fd_seek_verify() checks the disk bitmap,
 * every fd table and the final file content. Only compiled into
 * XHG_AUTO_FD_SEEK. */
#ifdef XHG_AUTO_FD_SEEK
extern const u8 _binary_u_bk_elf_start[];
extern const u8 _binary_u_bk_elf_end[];

void shell_fd_seek_test(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[fsk] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[fsk] ATA device on 0x");
    print_dec((u64)base);
    console_puts("\n");

    if (dmfs_mount() != XHG_OK) {
        console_puts("[fsk] mount failed\n");
        for (;;) asm volatile("hlt");
    }

    uproc_init();

    u64 sz = (u64)_binary_u_bk_elf_end - (u64)_binary_u_bk_elf_start;
    i32 pid = uproc_create("u_bk", _binary_u_bk_elf_start, sz);
    if (pid < 0) {
        console_puts("[fsk] create failed\n");
        for (;;) asm volatile("hlt");
    }

    console_puts("[fsk] launched u_bk\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[fsk] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}

void shell_fd_seek_verify(void)
{
    if (dmfs_verify() != XHG_OK) {
        console_puts("[fsk] VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_verify() != XHG_OK) {
        console_puts("[fsk] FD_VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_all_free() != XHG_OK) {
        console_puts("[fsk] FD_LEAK\n");
        for (;;) asm volatile("hlt");
    }

    i32 idx = dmfs_lookup("off.txt");
    if (idx < 0) {
        console_puts("[fsk] missing off.txt\n");
        for (;;) asm volatile("hlt");
    }
    static char crbuf[64];
    for (u32 i = 0; i < sizeof(crbuf); i++) crbuf[i] = 0;
    i32 r = dmfs_read(idx, crbuf, 16);
    if (r != 16) {
        console_puts("[fsk] read len fail: ");
        print_dec((u64)r);
        console_puts("\n");
        for (;;) asm volatile("hlt");
    }
    static const char expect[16] = {
        '0','1','2','3','X','X','X','X','8','9','A','B','C','D','E','F'
    };
    for (int k = 0; k < 16; k++) {
        if (crbuf[k] != expect[k]) {
            console_puts("[fsk] content mismatch at ");
            print_dec((u64)k);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[fsk] SEEK_OK\n");
}
#endif

/* V1.25: same-file multi-open refcount regression. u_bl creates r.txt, opens
 * it twice (fd1/fd2), queries the file-level refcount (expect 2), reads from
 * each independent position, closes fd1 and re-checks refcount (expect 1),
 * then opens a distinct s.txt and checks its refcount (expect 1). After exit,
 * shell_fd_ref_verify() checks disk bitmap, fd tables, ref table and content.
 * Only compiled into XHG_AUTO_FD_REF. */
#ifdef XHG_AUTO_FD_REF
extern const u8 _binary_u_bl_elf_start[];
extern const u8 _binary_u_bl_elf_end[];

void shell_fd_ref_test(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[frf] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[frf] ATA device on 0x");
    print_dec((u64)base);
    console_puts("\n");

    if (dmfs_mount() != XHG_OK) {
        console_puts("[frf] mount failed\n");
        for (;;) asm volatile("hlt");
    }

    uproc_init();

    u64 sz = (u64)_binary_u_bl_elf_end - (u64)_binary_u_bl_elf_start;
    i32 pid = uproc_create("u_bl", _binary_u_bl_elf_start, sz);
    if (pid < 0) {
        console_puts("[frf] create failed\n");
        for (;;) asm volatile("hlt");
    }

    console_puts("[frf] launched u_bl\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[frf] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}

void shell_fd_ref_verify(void)
{
    if (dmfs_verify() != XHG_OK) {
        console_puts("[frf] VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_verify() != XHG_OK) {
        console_puts("[frf] FD_VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_ref_verify() != XHG_OK) {
        console_puts("[frf] REF_VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_all_free() != XHG_OK) {
        console_puts("[frf] FD_LEAK\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_ref_all_free() != XHG_OK) {
        console_puts("[frf] REF_LEAK\n");
        for (;;) asm volatile("hlt");
    }

    i32 idx = dmfs_lookup("r.txt");
    if (idx < 0) {
        console_puts("[frf] missing r.txt\n");
        for (;;) asm volatile("hlt");
    }
    static char crbuf[32];
    for (u32 i = 0; i < sizeof(crbuf); i++) crbuf[i] = 0;
    i32 r = dmfs_read(idx, crbuf, 10);
    if (r != 10) {
        console_puts("[frf] read len fail: ");
        print_dec((u64)r);
        console_puts("\n");
        for (;;) asm volatile("hlt");
    }
    static const char expect[10] = { 'R','E','F','T','E','S','T','!','!','!' };
    for (int k = 0; k < 10; k++) {
        if (crbuf[k] != expect[k]) {
            console_puts("[frf] content mismatch at ");
            print_dec((u64)k);
            console_puts("\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[frf] REF_OK\n");
}
#endif

/* V1.26: distinct-file global budget. The harness lowers the file budget to
 * 12, then u_bm opens a..l (12 distinct files), the 13th new file m.txt is
 * rejected with EMFILE, reopening a.txt still succeeds, and after closing all
 * files m.txt opens again. Only compiled into XHG_AUTO_FD_FILES. */
#ifdef XHG_AUTO_FD_FILES
extern const u8 _binary_u_bm_elf_start[];
extern const u8 _binary_u_bm_elf_end[];

void shell_fd_files_test(void)
{
    u16 base = 0x170;
    if (!ata_probe(base)) {
        base = 0x1F0;
        if (!ata_probe(base)) {
            console_puts("[flf] no ATA device found\n");
            for (;;) asm volatile("hlt");
        }
    }
    console_puts("[flf] ATA device on 0x");
    print_dec((u64)base);
    console_puts("\n");

    if (dmfs_mount() != XHG_OK) {
        console_puts("[flf] mount failed\n");
        for (;;) asm volatile("hlt");
    }

    /* Lower the distinct-file budget to 12 for this test. */
    vfs_set_file_budget(12);

    uproc_init();

    u64 sz = (u64)_binary_u_bm_elf_end - (u64)_binary_u_bm_elf_start;
    i32 pid = uproc_create("u_bm", _binary_u_bm_elf_start, sz);
    if (pid < 0) {
        console_puts("[flf] create failed\n");
        for (;;) asm volatile("hlt");
    }

    console_puts("[flf] launched u_bm\n");

    u64 frame = uproc_enter_first();
    if (!frame) {
        console_puts("[flf] no ready process\n");
        for (;;) asm volatile("hlt");
    }
    xhg_iretq_frame(frame);
}

void shell_fd_files_verify(void)
{
    if (dmfs_verify() != XHG_OK) {
        console_puts("[flf] VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_verify() != XHG_OK) {
        console_puts("[flf] FD_VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_ref_verify() != XHG_OK) {
        console_puts("[flf] REF_VERIFY_FAIL\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_all_free() != XHG_OK) {
        console_puts("[flf] FD_LEAK\n");
        for (;;) asm volatile("hlt");
    }
    if (vfs_ref_all_free() != XHG_OK) {
        console_puts("[flf] REF_LEAK\n");
        for (;;) asm volatile("hlt");
    }

    i32 idx = dmfs_lookup("m.txt");
    if (idx < 0) {
        console_puts("[flf] missing m.txt\n");
        for (;;) asm volatile("hlt");
    }
    static char mb[8];
    for (u32 i = 0; i < sizeof(mb); i++) mb[i] = 0;
    i32 r = dmfs_read(idx, mb, 1);
    if (r != 1 || mb[0] != 'X') {
        console_puts("[flf] m.txt content fail\n");
        for (;;) asm volatile("hlt");
    }
    console_puts("[flf] FILES_OK\n");
}
#endif

void shell_run_line(const char *line)
{
    if (!line || xhg_strlen(line) == 0)
        return;

    if (xhg_strcmp(line, "help") == 0) {
        console_puts("Commands: help, version, ls, pginfo, tasks, uprocs, spawn, spin, run, ticks, exit\n");
    } else if (xhg_strcmp(line, "run") == 0) {
        console_puts("launching ring-3 multi-user demo...\n");
        user_launch();
    } else if (xhg_strcmp(line, "uprocs") == 0) {
        uproc_list();
    } else if (xhg_strcmp(line, "ticks") == 0) {
        console_puts("ticks=");
        print_dec(xhg_ticks);
        console_puts("\n");
    } else if (xhg_strcmp(line, "pginfo") == 0) {
        vm_print_status();
    } else if (xhg_strcmp(line, "version") == 0) {
        console_puts(XHG_VERSION_STRING);
        console_puts("\n");
    } else if (xhg_strcmp(line, "ls") == 0) {
        vfs_list();
    } else if (xhg_strcmp(line, "tasks") == 0) {
        task_list();
    } else if (xhg_strcmp(line, "spawn") == 0) {
        i32 pid = task_create("worker", demo_worker);
        if (pid < 0) {
            console_puts("spawn failed: ");
            print_dec((u64)(-pid));
            console_puts("\n");
        } else {
            console_puts("spawned pid=");
            print_dec((u64)pid);
            console_puts("\n");
            task_yield();
        }
    } else if (xhg_strcmp(line, "spin") == 0) {
        i32 pid = task_create("spin", spin_worker);
        if (pid < 0) {
            console_puts("spin failed: ");
            print_dec((u64)(-pid));
            console_puts("\n");
        } else {
            console_puts("spun pid=");
            print_dec((u64)pid);
            console_puts(" (preempted by tick)\n");
        }
    } else if (xhg_strcmp(line, "exit") == 0) {
        xhg_exit_code = 0;
    } else {
        console_puts("unknown command: ");
        console_puts(line);
        console_puts("\n");
    }
}
