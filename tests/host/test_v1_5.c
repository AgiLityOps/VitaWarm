/*
 * Host regression tests for the VitaWarm v1.5.1 kernel plugin, against the v1.5 baseline.
 *
 * run_tests.sh copies the kernel source without its 10 ARM barrier lines to
 * kernel_under_test.c and includes it here, so the real functions run against
 * mocked registers and syscalls. Nothing here touches Vita hardware.
 *
 * PASS()  - behavior that must stay correct.
 * KNOWN() - a documented v1.5 bug that is not fixed yet. It must still reproduce exactly. When a
 *           later version fixes it, change the entry to a PASS() of the fix.
 */
#include "shim.h"
#include "kernel_under_test.c"
#include <sys/wait.h>
#include <unistd.h>

static int n_pass, n_known, n_fail;

static void check(int ok, const char *label, const char *what) {
    printf("[%s] %s\n", ok ? label : "FAIL", what);
    if (!ok) {
        n_fail++;
    } else if (label[0] == 'P') {
        n_pass++;
    } else {
        n_known++;
    }
}
#define PASS(cond, what) check((cond), "PASS", what)
#define KNOWN(cond, what) check((cond), "KNOWN-V1.5-BUG", what)

/* ---- Mocked registers ---- */

enum { PG_RESET, PG_GATE, PG_A, PG_B, PG_CTRL, PG_COUNT };
static const uint32_t page_pa[PG_COUNT] = {
    0xE3101000u, 0xE3102000u, 0xE5020000u, 0xE5021000u, 0xE5022000u
};
static uint32_t regs[PG_COUNT][1024];
#define REG(page, off) regs[page][(off) / 4u]
#define PLANE_A page_pa[PG_A]
#define PLANE_B page_pa[PG_B]

static void set_pair(int page, uint32_t g, uint32_t b) {
    REG(page, 0x148) = g;
    REG(page, 0x158) = b;
}

static int is_pair(int page, uint32_t g, uint32_t b) {
    return REG(page, 0x148) == g && REG(page, 0x158) == b;
}

static void set_power(int on) {
    REG(PG_RESET, 0x80) = on ? 0u : 7u;
    REG(PG_GATE, 0x80) = on ? 0xFu : 0u;
    REG(PG_CTRL, 0x00) = on ? 1u : 0u;
}

/* ---- Mocked display, memory, I/O, and threads ---- */

static int maps_open, vblanks, ticks, reapply_lines, reapply_bytes;
static void (*on_vblank)(int count);
static void (*on_tick)(int count);

int ksceDisplayGetPrimaryHead(void) { return 0; }
int ksceDisplayWaitVblankStart(void) {
    vblanks++;
    if (on_vblank) {
        on_vblank(vblanks);
    }
    return 0;
}

SceUID ksceKernelAllocMemBlock(const char *name, int type, unsigned size, void *opt) {
    unsigned pa = ((SceKernelAllocMemBlockKernelOpt *)opt)->paddr;
    int i;
    (void)name; (void)type; (void)size;
    for (i = 0; i < PG_COUNT; i++) {
        if (page_pa[i] == pa) {
            maps_open++;
            return 100 + i;
        }
    }
    return -1;
}
int ksceKernelGetMemBlockBase(SceUID uid, void **base) { *base = regs[uid - 100]; return 0; }
int ksceKernelFreeMemBlock(SceUID uid) { (void)uid; maps_open--; return 0; }

int ksceIoGetstat(const char *path, SceIoStat *st) { (void)path; st->st_mode = 1; return 0; }
SceUID ksceIoOpen(const char *path, int flags, int mode) { (void)path; (void)flags; (void)mode; return 5; }
int ksceIoClose(int fd) { (void)fd; return 0; }
int ksceIoWrite(int fd, const void *data, unsigned n) {
    (void)fd;
    if (n >= 7 && memcmp(data, "REAPPLY", 7) == 0) {
        reapply_lines++;
        reapply_bytes += (int)n;
    }
    return (int)n;
}

int ksceKernelDelayThread(int us) {
    (void)us;
    ticks++;
    if (on_tick) {
        on_tick(ticks);
    }
    if (ticks > 100000) {
        fprintf(stderr, "worker loop did not stop\n");
        exit(1);
    }
    return 0;
}

static int create_rc, start_rc, wait_rc, delete_calls;
SceUID ksceKernelCreateThread(const char *name, void *entry, int prio, int stack, int attr, int cpu, void *opt) {
    (void)name; (void)entry; (void)prio; (void)stack; (void)attr; (void)cpu; (void)opt;
    return create_rc < 0 ? create_rc : 77;
}
int ksceKernelStartThread(SceUID uid, int size, void *arg) { (void)uid; (void)size; (void)arg; return start_rc; }
int ksceKernelDeleteThread(SceUID uid) { (void)uid; delete_calls++; return 0; }
int ksceKernelWaitThreadEnd(SceUID uid, int *stat, SceUInt *timeout) {
    (void)uid; (void)stat; (void)timeout;
    return wait_rc;
}

/* ---- Mocked firmware, SceLcd, and taiHEN ---- */

static uint8_t kbl_param[256];
static uint8_t lcd_table[VW_TABLE_LEN];
static int firmware, vitabright_present, getter_missing;
static int brightness_now, brightness_set, set_calls, max_brightness;
static int hook_rc[2], release_rc, table_patched;
static struct _tai_hook_user hook_user[2];

static int mock_get_brightness(void) { return brightness_now; }
static int mock_set_brightness(unsigned value) { brightness_set = (int)value; set_calls++; return 0; }
static int mock_set_max(int value) { max_brightness = value; return 0; }

int ksceKernelSysrootGetSystemSwVersion(void) { return firmware; }
void *ksceKernelSysrootGetKblParam(void) { return kbl_param; }

int taiGetModuleInfoForKernel(int pid, const char *name, tai_module_info_t *info) {
    (void)pid;
    if (strcmp(name, "SceLcd") == 0) {
        info->modid = 3;
        return 0;
    }
    return (vitabright_present && strcmp(name, "vitabright") == 0) ? 0 : -1;
}

int module_get_offset(SceUID pid, SceUID modid, int seg, size_t off, uintptr_t *addr) {
    (void)pid; (void)modid; (void)seg;
    if (off == 0x1B48u) {
        *addr = (uintptr_t)lcd_table;
    } else if (off == (0x0F08u | 1u) && !getter_missing) {
        *addr = (uintptr_t)mock_get_brightness;
    } else if (off == (0x117Cu | 1u)) {
        *addr = (uintptr_t)mock_set_brightness;
    } else {
        return -1;
    }
    return 0;
}

SceUID taiInjectDataForKernel(int pid, int modid, int seg, unsigned off, const void *data, unsigned n) {
    (void)pid; (void)modid; (void)seg; (void)off;
    memcpy(lcd_table, data, n);
    table_patched = 1;
    return 9;
}
int taiInjectReleaseForKernel(SceUID uid) {
    (void)uid;
    memcpy(lcd_table, k_sony_stock, VW_TABLE_LEN);
    table_patched = 0;
    return 0;
}
SceUID taiHookFunctionExportForKernel(int pid, tai_hook_ref_t *ref, const char *module, unsigned lib, unsigned nid,
                                      const void *func) {
    int i = nid == 0x581D3A87u ? 0 : 1;
    (void)pid; (void)module; (void)lib;
    if (hook_rc[i] < 0) {
        return hook_rc[i];
    }
    hook_user[i].next = 0;
    hook_user[i].func = (void *)(uintptr_t)func;
    hook_user[i].old = i == 0 ? (void *)(uintptr_t)mock_set_brightness : (void *)(uintptr_t)mock_set_max;
    *ref = (uintptr_t)&hook_user[i];
    return 11 + i;
}
int taiHookReleaseForKernel(SceUID uid, tai_hook_ref_t ref) { (void)uid; (void)ref; return release_rc; }

/* ---- Helpers ---- */

/* Healthy 3.65 LCD console: display on, both planes active and neutral, filter off. */
static void reset(void) {
    memset(regs, 0, sizeof(regs));
    set_power(1);
    REG(PG_A, 0x100) = REG(PG_B, 0x100) = 1;
    REG(PG_A, 0x138) = REG(PG_B, 0x138) = 512;
    set_pair(PG_A, 512, 512);
    set_pair(PG_B, 512, 512);
    maps_open = vblanks = ticks = reapply_lines = reapply_bytes = 0;
    on_vblank = 0;
    on_tick = 0;
    create_rc = start_rc = wait_rc = delete_calls = 0;
    firmware = 0x03650000;
    vitabright_present = getter_missing = 0;
    brightness_now = 40000;
    brightness_set = -1;
    set_calls = 0;
    max_brightness = -1;
    hook_rc[0] = hook_rc[1] = release_rc = table_patched = 0;
    memset(kbl_param, 0, sizeof(kbl_param));
    kbl_param[VW_KBL_BOOT_FLAG_OFF] = 1;
    memcpy(lcd_table, k_sony_stock, VW_TABLE_LEN);
    g_stop = g_enabled = g_target_enabled = 0;
    g_lcd_logged = 1;
    g_thread = -1;
    vitawarmSetKelvin(2700);
    g_dirty = 0;
}

static void run_worker(void (*driver)(int)) {
    on_tick = driver;
    tint_thread(0, 0);
}

static int status_is(const char *s) { return strcmp(g_lcd_status, s) == 0; }

/* Runs fn in a child process. Returns the fatal signal, or 0 if it survived. */
static int fatal_signal(void (*fn)(void)) {
    int st = 0;
    pid_t pid;
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        fn();
        _exit(0);
    }
    if (pid < 0 || waitpid(pid, &st, 0) != pid) {
        perror("fork/waitpid");
        exit(1);
    }
    return WIFSIGNALED(st) ? WTERMSIG(st) : 0;
}

/* ---- Worker scenarios: ON at tick 5, OFF at tick 10, end at tick 60 ---- */

static int tinted_ok, quiet_when_healthy;

static void on_off(int t) {
    if (t == 5) {
        vitawarmSetEnabled(1);
    }
    if (t == 10) {
        tinted_ok = is_pair(PG_A, 347, 179) && is_pair(PG_B, 347, 179) && REG(PG_A, 0x138) == 512 &&
                    REG(PG_B, 0x138) == 512;
        vitawarmSetEnabled(0);
    }
    if (t == 60) {
        g_stop = 1;
    }
}
static void stop_while_on(int t) {
    if (t == 5) {
        vitawarmSetEnabled(1);
    }
    if (t == 10) {
        g_stop = 1;
    }
}
static void asleep_at_off(int t) {
    if (t == 10) {
        set_power(0);
    }
    if (t == 11) {
        set_power(1);
    }
    on_off(t);
}
static void plane_b_inactive_at_off(int t) {
    if (t == 10) {
        REG(PG_B, 0x100) = 0;
    }
    if (t == 11) {
        REG(PG_B, 0x100) = 1;
    }
    on_off(t);
}
static void plane_b_never_tinted(int t) {
    if (t == 5) {
        REG(PG_B, 0x100) = 0;
    }
    if (t == 10) {
        REG(PG_B, 0x100) = 1;
        set_pair(PG_B, 210, 499);
    }
    on_off(t);
}
/* ON is skipped by a power-off during its vblank wait; the display returns at tick 8. */
static void on_with_power_dip(int t) {
    if (t == 5) {
        vitawarmSetEnabled(1);
    }
    if (t == 8) {
        quiet_when_healthy = is_pair(PG_A, 512, 512) && is_pair(PG_B, 512, 512) && vblanks == 1;
        set_power(1);
    }
    if (t == 45) {
        tinted_ok = is_pair(PG_A, 347, 179) && is_pair(PG_B, 347, 179);
        g_stop = 1;
    }
}
/* Same dip during OFF. ON uses vblanks 1 and 2, so OFF starts at vblank 3. */
static void off_with_power_dip(int t) {
    if (t == 12) {
        set_power(1);
    }
    on_off(t);
}
static void external_reset(int t) {
    if (t == 5) {
        vitawarmSetEnabled(1);
    }
    if (t == 25) {
        quiet_when_healthy = reapply_lines == 0;
        set_pair(PG_A, 512, 512);
    }
    if (t == 45) {
        tinted_ok = is_pair(PG_A, 347, 179) && is_pair(PG_B, 347, 179);
        g_stop = 1;
    }
}
static void plane_a_stuck_60s(int t) {
    if (t == 5) {
        vitawarmSetEnabled(1);
        REG(PG_A, 0x100) = 0;
    }
    if (t == 1205) {
        g_stop = 1;
    }
}

static void power_off_in_vblank(int n) { (void)n; set_power(0); }
static void green_499_in_vblank(int n) { (void)n; REG(PG_A, 0x148) = 499; }
static void blue_499_in_vblank(int n) { (void)n; REG(PG_A, 0x158) = 499; }
static void plane_a_off_in_vblank(int n) { (void)n; REG(PG_A, 0x100) = 0; }
static void red_400_in_vblank(int n) { (void)n; REG(PG_A, 0x138) = 400; }
static void coeff_in_vblank(int n) { (void)n; REG(PG_A, 0x154) = 1; }
static void power_off_in_first_vblank(int n) {
    if (n == 1) {
        set_power(0);
    }
}
static void power_off_in_third_vblank(int n) {
    if (n == 3) {
        set_power(0);
    }
}
static void kelvin_6300_before_b(int n) {
    if (n == 2) {
        vitawarmSetKelvin(6300);
    }
}

/* ---- Tests ---- */

static void test_settings(void) {
    int k, i, bad = 0, red = 0;
    reset();
    for (k = -5000; k < 10000; k++) {
        int r = vitawarmSetKelvin(k);
        int idx = kelvin_index(k);
        if (idx < 0 || idx >= VW_LUT_COUNT || (r != 0 && (r < 1500 || r > 6300)) || r != vitawarmGetKelvin() ||
            g_green != k_lut_green[idx] || g_blue != k_lut_blue[idx]) {
            bad++;
        }
        if (k != 0 && k < 1500 && r == 0) {
            red++;
        }
    }
    PASS(bad == 0, "15,000 integer inputs stay inside the color table");
    KNOWN(red == 6499, "Invalid nonzero inputs below 1500 select Red Light instead of being rejected");

    for (i = 0, bad = 0; i < 26; i++) {
        k = i ? 1500 + (i - 1) * 200 : 0;
        if (vitawarmSetKelvin(k) != k || vitawarmGetKelvin() != k || kelvin_index(k) != i) {
            bad++;
        }
    }
    PASS(bad == 0, "All 26 selectable settings round-trip");
    PASS(vitawarmSetEnabled(2) == -1 && vitawarmSetEnabled(-1) == -1 && vitawarmGetEnabled() == 0,
         "SetEnabled rejects values other than 0 and 1");
}

static void test_filter(void) {
    reset();
    tinted_ok = 0;
    run_worker(on_off);
    PASS(tinted_ok, "ON at 2700K tints both planes and leaves red at 512");
    PASS(is_pair(PG_A, 512, 512) && is_pair(PG_B, 512, 512), "OFF restores both planes to 512");
    PASS(maps_open == 0, "Every mapped register page is released");

    reset();
    run_worker(stop_while_on);
    PASS(is_pair(PG_A, 512, 512) && is_pair(PG_B, 512, 512), "Stopping the worker while ON restores both planes");

    reset();
    tinted_ok = 0;
    run_worker(external_reset);
    PASS(tinted_ok && quiet_when_healthy && reapply_lines == 1, "Watchdog reapplies an external reset once and is silent when healthy");

    reset();
    set_power(0);
    apply_both();
    PASS(is_pair(PG_A, 512, 512) && is_pair(PG_B, 512, 512), "No write when the display is already off");

    reset();
    REG(PG_A, 0x100) = 0;
    REG(PG_B, 0x13C) = 1;
    apply_both();
    PASS(is_pair(PG_A, 512, 512) && is_pair(PG_B, 512, 512), "No write to an inactive plane or unexpected matrix");

    reset();
    set_pair(PG_A, 499, 179);
    restore_plane(PLANE_A);
    PASS(is_pair(PG_A, 499, 512), "A foreign value already present before the restore read is left alone");

    reset();
    g_enabled = 1;
    on_vblank = kelvin_6300_before_b;
    apply_both();
    KNOWN(is_pair(PG_A, 347, 179) && is_pair(PG_B, 495, 500),
          "A color change between planes leaves A and B mismatched for one pass");
    on_vblank = 0;
    PASS(g_dirty == 1, "That color change stays queued for the next pass");
    g_dirty = 0;
    apply_both();
    PASS(is_pair(PG_A, 495, 500) && is_pair(PG_B, 495, 500), "The next pass brings both planes to the new color");
}

/* Runs one plane operation, changing hardware state during its vblank wait. */
static int plane_after(void (*op)(uint32_t), void (*change)(int), uint32_t g, uint32_t b) {
    reset();
    set_pair(PG_A, g, b);
    on_vblank = change;
    op(PLANE_A);
    return vblanks == 1 && maps_open == 0;
}
static void apply_op(uint32_t pa) { apply_plane(pa); }

static void test_write_recheck(void) {
    PASS(plane_after(apply_op, 0, 512, 512) && is_pair(PG_A, 347, 179), "H2: apply writes when nothing changes during the wait");
    PASS(plane_after(restore_plane, 0, 347, 179) && is_pair(PG_A, 512, 512),
         "H2: restore writes when nothing changes during the wait");

    PASS(plane_after(apply_op, power_off_in_vblank, 512, 512) && !display_ready() && is_pair(PG_A, 512, 512),
         "H2: apply does not write after power-off during the vblank wait");
    PASS(plane_after(restore_plane, power_off_in_vblank, 347, 179) && !display_ready() && is_pair(PG_A, 347, 179),
         "H2: restore does not write after power-off during the vblank wait");

    PASS(plane_after(apply_op, plane_a_off_in_vblank, 512, 512) && is_pair(PG_A, 512, 512),
         "H2: apply does not write if the plane turns off during the wait");
    PASS(plane_after(restore_plane, plane_a_off_in_vblank, 347, 179) && is_pair(PG_A, 347, 179),
         "H2: restore does not write if the plane turns off during the wait");

    PASS(plane_after(apply_op, blue_499_in_vblank, 512, 512) && is_pair(PG_A, 512, 499),
         "H2: apply keeps a blue 499 written by another writer during the wait");
    PASS(plane_after(apply_op, green_499_in_vblank, 512, 512) && is_pair(PG_A, 499, 512),
         "H2: apply keeps a green 499 written by another writer during the wait");
    PASS(plane_after(restore_plane, green_499_in_vblank, 347, 179) && is_pair(PG_A, 499, 179),
         "Ownership: green 499 written during the restore wait is not overwritten");
    PASS(plane_after(restore_plane, blue_499_in_vblank, 347, 179) && is_pair(PG_A, 347, 499),
         "Ownership: blue 499 written during the restore wait is not overwritten");

    PASS(plane_after(apply_op, red_400_in_vblank, 512, 512) && is_pair(PG_A, 512, 512) &&
             plane_after(restore_plane, red_400_in_vblank, 347, 179) && is_pair(PG_A, 347, 179) &&
             plane_after(apply_op, coeff_in_vblank, 512, 512) && is_pair(PG_A, 512, 512) &&
             plane_after(restore_plane, coeff_in_vblank, 347, 179) && is_pair(PG_A, 347, 179),
         "H2: a red-gain or off-diagonal change during the wait blocks apply and restore");

    reset();
    REG(PG_A, 0x138) = 400;
    apply_plane(PLANE_A);
    PASS(is_pair(PG_A, 512, 512) && vblanks == 0 && maps_open == 0, "An unexpected red gain (400) blocks a write");

    reset();
    on_vblank = power_off_in_first_vblank;
    tinted_ok = quiet_when_healthy = 0;
    run_worker(on_with_power_dip);
    PASS(tinted_ok && quiet_when_healthy && reapply_lines == 1 && maps_open == 0,
         "H2: an ON skipped by a power dip does not spin, and one watchdog pass applies it after wake");
}

static void test_filter_known_bugs(void) {
    reset();
    run_worker(asleep_at_off);
    KNOWN(is_pair(PG_A, 347, 179) && is_pair(PG_B, 347, 179) && vitawarmGetEnabled() == 0,
          "H1: display asleep at OFF leaves both planes tinted after wake, with no retry");

    reset();
    run_worker(plane_b_inactive_at_off);
    KNOWN(is_pair(PG_A, 512, 512) && is_pair(PG_B, 347, 179) && vitawarmGetEnabled() == 0,
          "H1: plane B inactive at OFF leaves plane B tinted, with no retry");

    reset();
    on_vblank = power_off_in_third_vblank;
    run_worker(off_with_power_dip);
    KNOWN(is_pair(PG_A, 347, 179) && is_pair(PG_B, 347, 179) && vitawarmGetEnabled() == 0 && maps_open == 0,
          "H1: an OFF skipped by a power-off during the vblank wait is not retried after wake");

    reset();
    set_pair(PG_A, 500, 512);
    set_pair(PG_B, 500, 512);
    tinted_ok = 0;
    run_worker(on_off);
    KNOWN(tinted_ok && is_pair(PG_A, 512, 512) && is_pair(PG_B, 512, 512),
          "Ownership: green 500 before ON becomes 512 after OFF, not 500");

    reset();
    run_worker(plane_b_never_tinted);
    KNOWN(is_pair(PG_B, 512, 499), "Ownership: a never-tinted 210/499 plane becomes 512/499 after OFF");

    reset();
    run_worker(plane_a_stuck_60s);
    KNOWN(reapply_lines == 60 && reapply_bytes == 60 * 44,
          "M3: an unwritable plane logs 60 REAPPLY lines per minute with no cap");
}

static void test_lcd(void) {
    static const int fw_ok[] = { 0x03650000, 0x03670000, 0x03680000, 0x03690000, 0x03700000 };
    unsigned i;
    int bad = 0;

    for (i = 0; i < sizeof(fw_ok) / sizeof(fw_ok[0]); i++) {
        reset();
        firmware = fw_ok[i];
        module_start(0, 0);
        bad += !(table_patched && status_is("LCD_INIT ok table hooks\n") && brightness_set == 40000);
    }
    PASS(bad == 0, "LCD table and hooks install on 3.65-3.70");

    module_stop(0, 0);
    PASS(!table_patched && lcd_bytes_equal(lcd_table, k_sony_stock, VW_TABLE_LEN) && lcd_set_brightness_hook < 0 &&
             power_set_max_brightness_hook < 0,
         "Clean unload restores the stock LCD table and releases both hooks");

    reset();
    firmware = 0x03740000;
    module_start(0, 0);
    PASS(!table_patched && status_is("LCD_INIT skip fw\n"), "LCD patch is skipped on an unsupported firmware");
    reset();
    kbl_param[VW_KBL_BOOT_FLAG_OFF] = 0;
    module_start(0, 0);
    PASS(!table_patched && status_is("LCD_INIT skip not_lcd\n"), "LCD patch is skipped on a non-LCD console");
    reset();
    vitabright_present = 1;
    module_start(0, 0);
    PASS(!table_patched && status_is("LCD_INIT skip vitabright\n"), "LCD patch is skipped when Vitabright is loaded");
    reset();
    lcd_table[8]++;
    module_start(0, 0);
    PASS(!table_patched && status_is("LCD_INIT skip mismatch\n"), "LCD patch is skipped when the stock table differs");

    {
        static const int in[] = { -5, 0, 1, 2, 20000, 24577, 24578, 40000, 65536 };
        static const int out[] = { -5, 0, 1, 2, 20000, 24577, 1, 1, 1 };
        reset();
        module_start(0, 0);
        for (i = 0, bad = 0; i < sizeof(in) / sizeof(in[0]); i++) {
            brightness_now = in[i];
            hook_ksceLcdSetBrightness(1);
            bad += brightness_set != out[i];
        }
        hook_ksceLcdSetBrightness(30000);
        bad += brightness_set != 30000;
        PASS(bad == 0, "Idle-dim keeps dim levels unchanged and passes other requests through");
        hook_kscePowerSetDisplayMaxBrightness(5);
        PASS(max_brightness == 0x10000, "Max-brightness hook always requests 0x10000");
    }
}

static void null_brightness_ref(void) {
    int (*volatile hook)(unsigned) = hook_ksceLcdSetBrightness;
    *(volatile tai_hook_ref_t *)&lcd_set_brightness_ref = 0;
    hook(5);
}
static void null_max_ref(void) {
    int (*volatile hook)(int) = hook_kscePowerSetDisplayMaxBrightness;
    *(volatile tai_hook_ref_t *)&power_set_max_brightness_ref = 0;
    hook(5);
}

static void test_lifecycle_known_bugs(void) {
    int rc;

    reset();
    create_rc = -5;
    rc = module_start(0, 0);
    KNOWN(rc == 0 && g_thread < 0 && table_patched && lcd_set_brightness_hook >= 0,
          "Start: thread creation failure still returns success with LCD patches active");

    reset();
    start_rc = -6;
    rc = module_start(0, 0);
    KNOWN(rc == 0 && g_thread < 0 && delete_calls == 1 && table_patched && lcd_set_brightness_hook >= 0,
          "Start: thread start failure still returns success with LCD patches active");

    reset();
    module_start(0, 0);
    wait_rc = -1;
    rc = module_stop(0, 0);
    KNOWN(rc == 0 && g_thread < 0 && !table_patched, "M1: module_stop returns 0 when the worker wait times out");

    reset();
    module_start(0, 0);
    release_rc = -1;
    rc = module_stop(0, 0);
    KNOWN(rc == 0 && lcd_set_brightness_hook < 0 && power_set_max_brightness_hook < 0,
          "Stop: hook handles are dropped even when their release fails");

    reset();
    module_start(0, 0);
    set_calls = 0;
    module_stop(0, 0);
    KNOWN(set_calls == 0, "Stop: current brightness is not re-applied after the stock table returns");

    PASS(fatal_signal(null_max_ref) == 0, "Max-brightness hook survives a null hook reference");
    KNOWN(fatal_signal(null_brightness_ref) != 0, "M2: brightness hook crashes on a null hook reference");

    reset();
    getter_missing = 1;
    module_start(0, 0);
    hook_ksceLcdSetBrightness(1);
    KNOWN(status_is("LCD_INIT ok table hooks\n") && brightness_set == 1,
          "Missing brightness getter is reported as ok while idle-dim protection is inactive");

    reset();
    hook_rc[0] = -7;
    module_start(0, 0);
    rc = table_patched && power_set_max_brightness_hook >= 0 && status_is("LCD_INIT ok table hook_fail\n");
    reset();
    hook_rc[1] = -7;
    module_start(0, 0);
    KNOWN(rc && table_patched && lcd_set_brightness_hook >= 0 && status_is("LCD_INIT ok table hook_fail\n"),
          "One failed brightness hook leaves the table and the other hook active");
}

int main(void) {
    test_settings();
    test_filter();
    test_write_recheck();
    test_filter_known_bugs();
    test_lcd();
    test_lifecycle_known_bugs();
    printf("\n%d passed, %d known v1.5 bugs reproduced, %d failed\n", n_pass, n_known, n_fail);
    return n_fail ? 1 : 0;
}
