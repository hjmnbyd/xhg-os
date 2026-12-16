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
