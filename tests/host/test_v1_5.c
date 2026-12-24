/*
 * Host regression tests for the VitaWarm v1.5.3 kernel plugin, against the v1.5 baseline.
 *
 * run_tests.sh copies the kernel source without its 10 ARM barrier lines to
 * kernel_under_test.c and includes it here, so the real functions run against
 * mocked registers and syscalls. Nothing here touches Vita hardware.
 *
 * PASS()  - behavior that must stay correct.
 * KNOWN() - a documented v1.5 bug that is not fixed yet. It must still reproduce exactly. When a
 *           later version fixes it, change the entry to a PASS() of the fix. None are left in v1.5.3.
 */
#include "shim.h"
#include "kernel_under_test.c"
#include <limits.h>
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

static void set_pair(int page, uint32_t g, uint32_t b) {
    REG(page, 0x148) = g;
    REG(page, 0x158) = b;
}

static int is_pair(int page, uint32_t g, uint32_t b) {
    return REG(page, 0x148) == g && REG(page, 0x158) == b;
}

/* Marks a plane as tinted by VitaWarm at 2700K over the given original gains. */
static void own(int idx, uint32_t base_g, uint32_t base_b) {
    PlaneState s = {.owned = 1, .base_g = base_g, .base_b = base_b, .last_g = 347, .last_b = 179};
    g_planes[idx] = s;
}

static void set_power(int on) {
    REG(PG_RESET, 0x80) = on ? 0u : 7u;
    REG(PG_GATE, 0x80) = on ? 0xFu : 0u;
    REG(PG_CTRL, 0x00) = on ? 1u : 0u;
}

/* ---- Mocked display, memory, I/O, and threads ---- */

static int maps_open, maps_total, vblanks, ticks, reapply_lines, reapply_bytes, yield_lines, pending_lines, done_lines;
static int log_bytes, cap_lines, stop_fail_lines, write_rc;
static char last_line[128];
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
            maps_total++;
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
    log_bytes += (int)n;
    snprintf(last_line, sizeof(last_line), "%.*s", (int)n, (const char *)data);
    cap_lines += strcmp(last_line, "LOG_CAP\n") == 0;
    stop_fail_lines += strcmp(last_line, "STOP_FAIL lcd\n") == 0;
    if (n >= 7 && memcmp(data, "REAPPLY", 7) == 0) {
        reapply_lines++;
        reapply_bytes += (int)n;
    }
    yield_lines += n >= 5 && memcmp(data, "YIELD", 5) == 0;
    pending_lines += n == 12 && memcmp(data, "OFF pending\n", 12) == 0;
    done_lines += n == 9 && memcmp(data, "OFF done\n", 9) == 0;
    return write_rc < 0 ? write_rc : (int)n;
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

static int create_rc, start_rc, wait_rc, wait_calls, delete_rc, delete_calls, wait_runs_worker;
static int tint_thread(SceSize args, void *argp);
SceUID ksceKernelCreateThread(const char *name, void *entry, int prio, int stack, int attr, int cpu, void *opt) {
    (void)name; (void)entry; (void)prio; (void)stack; (void)attr; (void)cpu; (void)opt;
    return create_rc < 0 ? create_rc : 77;
}
int ksceKernelStartThread(SceUID uid, int size, void *arg) { (void)uid; (void)size; (void)arg; return start_rc; }
int ksceKernelDeleteThread(SceUID uid) { (void)uid; delete_calls++; return delete_rc; }
int ksceKernelWaitThreadEnd(SceUID uid, int *stat, SceUInt *timeout) {
    (void)uid; (void)stat; (void)timeout;
    wait_calls++;
    if (wait_rc >= 0 && wait_runs_worker) {
        tint_thread(0, 0);
    }
    return wait_rc;
}

/* ---- Mocked firmware, SceLcd, and taiHEN ---- */

static uint8_t kbl_param[256];
static uint8_t lcd_table[VW_TABLE_LEN];
static int firmware, vitabright_present, getter_missing, setter_missing;
static int brightness_now, brightness_set, set_calls, set_on_stock, max_brightness;
/* release_rc[0..1] are the brightness and max-brightness hooks, and [2] is the table. */
static int hook_rc[2], inject_rc, release_rc[3], release_calls[3], hook_live[2], table_patched, call_during_install;
static struct _tai_hook_user hook_user[2];

static int mock_get_brightness(void) { return brightness_now; }
static int mock_set_brightness(unsigned value) {
    brightness_set = (int)value;
    set_calls++;
    set_on_stock = !table_patched;
    return 0;
}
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
    } else if (off == (0x117Cu | 1u) && !setter_missing) {
        *addr = (uintptr_t)mock_set_brightness;
    } else {
        return -1;
    }
    return 0;
}

SceUID taiInjectDataForKernel(int pid, int modid, int seg, unsigned off, const void *data, unsigned n) {
    (void)pid; (void)modid; (void)seg; (void)off;
    if (inject_rc < 0) {
        return inject_rc;
    }
    memcpy(lcd_table, data, n);
    table_patched = 1;
    return 9;
}
int taiInjectReleaseForKernel(SceUID uid) {
    release_calls[2]++;
    if (uid != 9 || release_rc[2] < 0) {
        return uid == 9 ? release_rc[2] : -1;
    }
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
    hook_live[i] = 1;
    if (call_during_install) { /* taiHEN makes the hook live before it stores the reference */
        ((int (*)(unsigned))hook_user[i].func)(5);
    }
    *ref = (uintptr_t)&hook_user[i];
    return 11 + i;
}
int taiHookReleaseForKernel(SceUID uid, tai_hook_ref_t ref) {
    int i = uid - 11;
    if (i < 0 || i > 1 || ref != (uintptr_t)&hook_user[i]) {
        return -1;
    }
    release_calls[i]++;
    if (release_rc[i] >= 0) {
        hook_live[i] = 0;
    }
    return release_rc[i];
}

/* ---- Helpers ---- */

/* Healthy 3.65 LCD console: display on, both planes active and neutral, filter off. */
static void reset(void) {
    memset(regs, 0, sizeof(regs));
    set_power(1);
    REG(PG_A, 0x100) = REG(PG_B, 0x100) = 1;
    REG(PG_A, 0x138) = REG(PG_B, 0x138) = 512;
    set_pair(PG_A, 512, 512);
    set_pair(PG_B, 512, 512);
    maps_open = maps_total = vblanks = ticks = reapply_lines = reapply_bytes = 0;
    yield_lines = pending_lines = done_lines = 0;
    log_bytes = cap_lines = stop_fail_lines = write_rc = 0;
    last_line[0] = 0;
    g_log_bytes = 0;
    g_log_full = g_reapply_open = g_last_err = 0;
    on_vblank = 0;
    on_tick = 0;
    create_rc = start_rc = wait_rc = wait_calls = delete_rc = delete_calls = wait_runs_worker = 0;
    firmware = 0x03650000;
    vitabright_present = getter_missing = setter_missing = 0;
    brightness_now = 40000;
    brightness_set = -1;
    set_calls = set_on_stock = 0;
    max_brightness = -1;
    hook_rc[0] = hook_rc[1] = inject_rc = table_patched = call_during_install = 0;
    memset(release_rc, 0, sizeof(release_rc));
    memset(release_calls, 0, sizeof(release_calls));
    memset(hook_live, 0, sizeof(hook_live));
    memset(kbl_param, 0, sizeof(kbl_param));
    kbl_param[VW_KBL_BOOT_FLAG_OFF] = 1;
    memcpy(lcd_table, k_sony_stock, VW_TABLE_LEN);
    g_stop = g_enabled = g_target_enabled = 0;
    memset(g_planes, 0, sizeof(g_planes));
    g_restore_pending = 0;
    g_lcd_logged = 1;
    g_thread = -1;
    vitawarmSetKelvin(2700);
    g_applied_index = g_color_index;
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

/* ---- Worker scenarios: ON at tick 5, OFF at tick 10, end at tick 60. Tick 20 is one second ---- */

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

/*
 * General script: ON at 5, then one change to plane A or the display at tick 25, then OFF at
 * off_tick (0 = never), and stop at end_tick. extra runs on every tick.
 */
static int off_tick, end_tick;
static void (*extra)(int);
static void script(int t) {
    if (t == 5) {
        vitawarmSetEnabled(1);
    }
    if (extra) {
        extra(t);
    }
    if (t == off_tick) {
        vitawarmSetEnabled(0);
    }
    if (t == end_tick) {
        g_stop = 1;
    }
}
static void run_script(void (*fn)(int), int off, int end) {
    extra = fn;
    off_tick = off;
    end_tick = end;
    run_worker(script);
}

static int seen, count_a, count_b;
static void foreign_a_400_300(int t) {
    if (t == 25) {
        set_pair(PG_A, 400, 300);
    }
    if (t == 119) {
        seen = is_pair(PG_A, 400, 300) && is_pair(PG_B, 347, 179) && g_planes[0].yielded && !g_planes[0].owned &&
               !g_planes[1].yielded;
    }
}
static void foreign_a_then_reset_b(int t) {
    foreign_a_400_300(t);
    if (t == 50) {
        set_pair(PG_B, 512, 512);
    }
}
static void foreign_a_then_toggle(int t) {
    foreign_a_400_300(t);
    if (t == 125) {
        vitawarmSetEnabled(1);
    }
    if (t == 130) {
        count_a = is_pair(PG_A, 347, 179);
        vitawarmSetEnabled(0);
    }
}
static void foreign_a_then_color(int t) {
    foreign_a_400_300(t);
    if (t == 120) {
        vitawarmSetKelvin(1900);
    }
    if (t == 125) {
        count_a = is_pair(PG_A, 266, 0);
    }
}
/* The color change arrives before a watchdog pass has seen the other writer. */
static void foreign_a_color_first(int t) {
    if (t == 22) {
        set_pair(PG_A, 400, 179);
        vitawarmSetKelvin(1900);
    }
    if (t == 24) {
        seen = is_pair(PG_A, 266, 0);
    }
}
static void reset_a_neutral(int t) {
    if (t == 25) {
        set_pair(PG_A, 512, 512);
    }
    if (t == 45) {
        seen = is_pair(PG_A, 347, 179);
    }
}
static void reset_a_base(int t) {
    if (t == 25) {
        set_pair(PG_A, 500, 400);
    }
    if (t == 45) {
        seen = is_pair(PG_A, 347, 179);
    }
}
static void reset_a_half(int t) {
    if (t == 25) {
        set_pair(PG_A, 512, 179);
    }
    if (t == 45) {
        seen = is_pair(PG_A, 347, 179);
    }
}
static void a_499_at_off(int t) {
    if (t == 25) {
        REG(PG_A, 0x148) = 499;
    }
}
static void a_neutral_at_off(int t) {
    if (t == 25) {
        set_pair(PG_A, 512, 512);
    }
}
static void a_half_reset_at_off(int t) {
    if (t == 25) {
        set_pair(PG_A, 512, 179);
    }
}
/* Asleep from the OFF at 25 until 125 (5 seconds). */
static void asleep_5s(int t) {
    if (t == 25) {
        set_power(0);
        count_a = maps_total;
        count_b = vblanks;
    }
    if (t == 125) {
        seen = is_pair(PG_A, 347, 179) && is_pair(PG_B, 347, 179) && g_restore_pending;
        count_a = maps_total - count_a;
        count_b = vblanks - count_b;
        set_power(1);
    }
    if (t == 146) {
        seen = seen && is_pair(PG_A, 500, 400) && is_pair(PG_B, 512, 512) && !g_restore_pending;
        maps_total = 0;
    }
}
static void asleep_then_on(int t) {
    if (t == 25) {
        set_power(0);
    }
    if (t == 50) {
        seen = g_restore_pending;
        vitawarmSetEnabled(1);
    }
    if (t == 60) {
        set_power(1);
        seen = seen && !g_restore_pending;
    }
    if (t == 90) {
        seen = seen && is_pair(PG_A, 347, 179) && is_pair(PG_B, 347, 179) && reapply_lines == 0;
        vitawarmSetKelvin(1900);
    }
    if (t == 95) {
        seen = seen && is_pair(PG_A, 266, 0) && is_pair(PG_B, 266, 0);
        vitawarmSetEnabled(0);
    }
}
static void asleep_foreign_before_wake(int t) {
    if (t == 25) {
        set_power(0);
    }
    if (t == 50) {
        set_pair(PG_A, 400, 300);
        set_power(1);
    }
    if (t == 65) {
        seen = !g_restore_pending;
        maps_total = 0;
    }
}
static void asleep_at_stop(int t) {
    if (t == 25) {
        set_power(0);
    }
    if (t == 27) {
        set_power(1);
    }
}
static void colors_then_off(int t) {
    static const int kelvin[4] = {1900, 6300, 0, 1900};
    if (t >= 10 && t < 14) {
        vitawarmSetKelvin(kelvin[t - 10]);
    }
}
/* Every second, plane A gets a different reset that is not another writer's value. */
static void plane_a_flaps(int t) {
    static const uint32_t gains[3][2] = {{512, 512}, {512, 179}, {347, 512}};
    if (t >= 20 && t % 20 == 0) {
        const uint32_t *w = gains[(t / 20) % 3];
        set_pair(PG_A, w[0], w[1]);
    }
}
static void reset_a_twice(int t) {
    if (t == 25 || t == 65) {
        set_pair(PG_A, 512, 512);
    }
}
static void color_at_10(int t) {
    if (t == 6) {
        count_a = is_pair(PG_A, 347, 179) && is_pair(PG_B, 347, 179);
    }
    seen += REG(PG_A, 0x148) != REG(PG_B, 0x148) || REG(PG_A, 0x158) != REG(PG_B, 0x158);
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
static void a_499_in_third_vblank(int n) {
    if (n == 3) {
        REG(PG_A, 0x148) = 499;
    }
}
static void a_half_reset_in_third_vblank(int n) {
    if (n == 3) {
        set_pair(PG_A, 512, 179);
    }
}
static void kelvin_6300_before_a(int n) {
    if (n == 1) {
        vitawarmSetKelvin(6300);
    }
}
static void kelvin_6300_before_b(int n) {
    if (n == 2) {
        vitawarmSetKelvin(6300);
    }
}

/* ---- Tests ---- */

/* Both planes hold their originals and nothing is owned, waiting, or still mapped. */
static int settled(uint32_t ag, uint32_t ab, uint32_t bg, uint32_t bb) {
    return is_pair(PG_A, ag, ab) && is_pair(PG_B, bg, bb) && !g_planes[0].owned && !g_planes[1].owned &&
           !g_restore_pending && maps_open == 0;
}

static void test_settings(void) {
    static const int rejected[] = { INT_MIN, -1500, -1, 1, 200, 1499, 6301, 6500, INT_MAX };
    int k, i, bad = 0, wrong = 0;
    reset();
    for (k = -5000; k < 10000; k++) {
        int valid = k == 0 || (k >= 1500 && k <= 6300);
        int expected = k == 0 ? 0 : 1500 + (k - 1500 + 100) / 200 * 200;
        int before = vitawarmGetKelvin();
        int r;
        g_dirty = 0;
        r = vitawarmSetKelvin(k);
        if (g_color_index < 0 || g_color_index >= VW_LUT_COUNT) {
            bad++;
        }
        wrong += valid ? r != expected || vitawarmGetKelvin() != expected || !g_dirty
                       : r != -1 || vitawarmGetKelvin() != before || g_dirty;
    }
    PASS(bad == 0, "15,000 integer inputs stay inside the color table");
    PASS(wrong == 0, "SetKelvin accepts only 0 and 1500-6300, rounds to the nearest 200, and changes nothing when it rejects");
    for (i = 0, bad = 0; i < (int)(sizeof(rejected) / sizeof(rejected[0])); i++) {
        bad += vitawarmSetKelvin(rejected[i]) != -1;
    }
    PASS(bad == 0, "SetKelvin returns -1 for INT_MIN, -1, 1, 1499, 6301, INT_MAX, and similar values");
    PASS(vitawarmSetKelvin(0) == 0 && vitawarmSetKelvin(1500) == 1500 && vitawarmSetKelvin(1599) == 1500 &&
             vitawarmSetKelvin(1600) == 1700 && vitawarmSetKelvin(6300) == 6300,
         "SetKelvin accepts 0, 1500, and 6300 and keeps the v1.5 rounding");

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
    apply_both(1);
    PASS(is_pair(PG_A, 512, 512) && is_pair(PG_B, 512, 512), "No write when the display is already off");

    reset();
    REG(PG_A, 0x100) = 0;
    REG(PG_B, 0x13C) = 1;
    apply_both(1);
    PASS(is_pair(PG_A, 512, 512) && is_pair(PG_B, 512, 512), "No write to an inactive plane or unexpected matrix");

    reset();
    own(0, 512, 512);
    set_pair(PG_A, 499, 179);
    PASS(restore_plane(0) == VW_RESTORE_YIELDED && is_pair(PG_A, 499, 179) && !g_planes[0].owned && maps_open == 0,
         "A foreign gain already present before the restore read makes the plane yield, and neither gain is written");

    reset();
    g_enabled = 1;
    on_vblank = kelvin_6300_before_b;
    apply_both(1);
    PASS(is_pair(PG_A, 347, 179) && is_pair(PG_B, 347, 179),
         "A color change between planes does not mix colors: both planes finish the pass with the old one");
    on_vblank = 0;
    PASS(g_dirty == 1, "That color change stays queued for the next pass");
    apply_both(1);
    PASS(is_pair(PG_A, 495, 500) && is_pair(PG_B, 495, 500), "The next pass brings both planes to the new color");
    PASS(g_dirty == 0, "A color change is cleared by the pass that applies it");

    reset();
    on_vblank = kelvin_6300_before_a;
    apply_both(1);
    PASS(is_pair(PG_A, 347, 179) && is_pair(PG_B, 347, 179) && g_dirty == 1,
         "A color change during plane A's wait also keeps both planes on one color and stays queued");

    reset();
    seen = count_a = 0;
    on_vblank = kelvin_6300_before_b;
    run_script(color_at_10, 0, 15);
    PASS(seen == 0 && count_a && vblanks == 6 && reapply_lines == 0 && settled(512, 512, 512, 512),
         "Worker: a color change in the middle of ON never shows two colors between passes");

    reset();
    set_pair(PG_A, 347, 179);
    set_pair(PG_B, 347, 179);
    own(0, 512, 512);
    own(1, 512, 512);
    vitawarmSetKelvin(6300);
    watchdog();
    PASS(is_pair(PG_A, 347, 179) && is_pair(PG_B, 347, 179) && reapply_lines == 0 && g_dirty == 1,
         "Watchdog leaves a queued color change to the next user pass");

    set_pair(PG_A, 512, 512);
    watchdog();
    PASS(is_pair(PG_A, 347, 179) && is_pair(PG_B, 347, 179) && reapply_lines == 1 && g_dirty == 1,
         "Watchdog fixes a reset with the current color and keeps a queued color change queued");

    reset();
    set_power(0);
    vitawarmSetKelvin(1900);
    apply_both(1);
    set_power(1);
    watchdog();
    PASS(is_pair(PG_A, 266, 0) && is_pair(PG_B, 266, 0), "A color change made while asleep is applied by the watchdog after wake");
}

static int restore_result;
static void apply_op(int idx) { apply_plane(idx, 1); }
static void restore_op(int idx) { restore_result = restore_plane(idx); }

/* Runs one plane operation, changing hardware state during its vblank wait. */
static int plane_after(void (*op)(int), void (*change)(int), uint32_t g, uint32_t b) {
    reset();
    set_pair(PG_A, g, b);
    if (op == restore_op) {
        own(0, 512, 512);
    }
    on_vblank = change;
    op(0);
    return vblanks == 1 && maps_open == 0;
}

static void test_write_recheck(void) {
    PASS(plane_after(apply_op, 0, 512, 512) && is_pair(PG_A, 347, 179), "H2: apply writes when nothing changes during the wait");
    PASS(plane_after(restore_op, 0, 347, 179) && is_pair(PG_A, 512, 512),
         "H2: restore writes when nothing changes during the wait");

    PASS(plane_after(apply_op, power_off_in_vblank, 512, 512) && !display_ready() && is_pair(PG_A, 512, 512),
         "H2: apply does not write after power-off during the vblank wait");
    PASS(plane_after(restore_op, power_off_in_vblank, 347, 179) && restore_result == VW_RESTORE_PENDING && !display_ready() && is_pair(PG_A, 347, 179),
         "H2: restore does not write after power-off during the vblank wait");

    PASS(plane_after(apply_op, plane_a_off_in_vblank, 512, 512) && is_pair(PG_A, 512, 512),
         "H2: apply does not write if the plane turns off during the wait");
    PASS(plane_after(restore_op, plane_a_off_in_vblank, 347, 179) && restore_result == VW_RESTORE_PENDING && is_pair(PG_A, 347, 179),
         "H2: restore does not write if the plane turns off during the wait");

    PASS(plane_after(apply_op, blue_499_in_vblank, 512, 512) && is_pair(PG_A, 512, 499),
         "H2: apply keeps a blue 499 written by another writer during the wait");
    PASS(plane_after(apply_op, green_499_in_vblank, 512, 512) && is_pair(PG_A, 499, 512),
         "H2: apply keeps a green 499 written by another writer during the wait");
    PASS(plane_after(restore_op, green_499_in_vblank, 347, 179) && restore_result == VW_RESTORE_YIELDED && is_pair(PG_A, 499, 179),
         "Ownership: green 499 written during the restore wait is not overwritten");
    PASS(plane_after(restore_op, blue_499_in_vblank, 347, 179) && restore_result == VW_RESTORE_YIELDED && is_pair(PG_A, 347, 499),
         "Ownership: blue 499 written during the restore wait is not overwritten");

    PASS(plane_after(apply_op, red_400_in_vblank, 512, 512) && is_pair(PG_A, 512, 512) &&
             plane_after(restore_op, red_400_in_vblank, 347, 179) && is_pair(PG_A, 347, 179) &&
             plane_after(apply_op, coeff_in_vblank, 512, 512) && is_pair(PG_A, 512, 512) &&
             plane_after(restore_op, coeff_in_vblank, 347, 179) && is_pair(PG_A, 347, 179),
         "H2: a red-gain or off-diagonal change during the wait blocks apply and restore");

    reset();
    REG(PG_A, 0x138) = 400;
    apply_plane(0, 1);
    PASS(is_pair(PG_A, 512, 512) && vblanks == 0 && maps_open == 0, "An unexpected red gain (400) blocks a write");

    reset();
    on_vblank = power_off_in_first_vblank;
    tinted_ok = quiet_when_healthy = 0;
    run_worker(on_with_power_dip);
    PASS(tinted_ok && quiet_when_healthy && reapply_lines == 1 && maps_open == 0 && !g_planes[0].owned,
         "H2: an ON skipped by a power dip does not spin, and one watchdog pass applies it after wake");
}

static void test_off_retry(void) {
    reset();
    run_worker(asleep_at_off);
    PASS(settled(512, 512, 512, 512) && pending_lines == 1 && done_lines == 1,
         "H1: display asleep at OFF is retried after wake and restores both planes");

    reset();
    run_worker(plane_b_inactive_at_off);
    PASS(settled(512, 512, 512, 512) && pending_lines == 1 && done_lines == 1,
         "H1: plane B inactive at OFF is retried and restored once it is active again");

    reset();
    set_pair(PG_A, 500, 400);
    own(0, 500, 400);
    own(1, 512, 512);
    set_pair(PG_A, 347, 179);
    set_pair(PG_B, 347, 179);
    REG(PG_B, 0x100) = 0;
    restore_both();
    PASS(is_pair(PG_A, 500, 400) && is_pair(PG_B, 347, 179) && !g_planes[0].owned && g_planes[1].owned && g_restore_pending,
         "H1: an inactive plane B does not delay plane A and stays pending");
    REG(PG_B, 0x100) = 1;
    REG(PG_A, 0x100) = 0;
    own(0, 512, 512);
    restore_both();
    PASS(is_pair(PG_B, 512, 512) && g_planes[0].owned && !g_planes[1].owned && g_restore_pending,
         "H1: an inactive plane A does not delay plane B and stays pending");

    reset();
    on_vblank = power_off_in_third_vblank;
    run_worker(off_with_power_dip);
    PASS(settled(512, 512, 512, 512) && pending_lines == 1 && done_lines == 1,
         "H1: an OFF skipped by a power-off during the vblank wait is retried after wake");

    reset();
    set_pair(PG_A, 500, 400);
    seen = 0;
    run_script(asleep_5s, 25, 400);
    PASS(seen && settled(500, 400, 512, 512), "H1: OFF stays pending for 5 seconds of sleep, then restores the exact originals");
    PASS(count_a >= 10 && count_a <= 36 && count_b == 0,
         "H1: retries run about once per second while asleep and never wait for vblank");
    PASS(maps_total == 0, "H1: retries stop completely after the restore");

    reset();
    set_pair(PG_A, 500, 400);
    seen = 0;
    run_script(asleep_then_on, 25, 140);
    PASS(seen && settled(500, 400, 512, 512),
         "H1: ON during a pending OFF cancels it, and a later OFF still restores the first originals");

    reset();
    set_pair(PG_A, 500, 400);
    run_script(asleep_at_stop, 25, 28);
    PASS(settled(500, 400, 512, 512), "H1: stopping the worker makes one last attempt at a pending OFF");

    reset();
    own(0, 512, 512);
    set_pair(PG_A, 347, 179);
    set_power(0);
    module_start(0, 0);
    PASS(!g_planes[0].owned && !g_restore_pending, "Plugin start clears the saved plane state");
    module_stop(0, 0);
}

static void test_ownership(void) {
    reset();
    set_pair(PG_A, 500, 512);
    set_pair(PG_B, 500, 512);
    tinted_ok = 0;
    run_worker(on_off);
    PASS(tinted_ok && settled(500, 512, 500, 512), "Ownership: green 500 before ON is 500 again after OFF");

    reset();
    set_pair(PG_A, 0xABC00300u, 400);
    tinted_ok = 0;
    run_worker(on_off);
    PASS(tinted_ok && settled(0xABC00300u, 400, 512, 512), "Ownership: originals outside the color table are restored exactly");

    reset();
    run_worker(plane_b_never_tinted);
    PASS(settled(512, 512, 210, 499), "Ownership: a never-tinted 210/499 plane is left alone at OFF");

    reset();
    set_pair(PG_A, 500, 512);
    run_script(colors_then_off, 20, 60);
    PASS(settled(500, 512, 512, 512), "Ownership: several color changes keep the first originals");

    reset();
    seen = 0;
    run_script(foreign_a_400_300, 0, 119);
    PASS(seen && yield_lines == 1 && reapply_lines == 1 && settled(400, 300, 512, 512),
         "Ownership: the watchdog yields to another writer once, stays quiet, and stopping leaves its gains alone");

    reset();
    seen = 0;
    run_script(foreign_a_then_reset_b, 0, 119);
    PASS(seen && yield_lines == 1 && reapply_lines == 2, "Ownership: plane B is still reapplied while plane A is yielded");

    reset();
    seen = count_a = 0;
    run_script(foreign_a_then_toggle, 120, 160);
    PASS(seen && count_a && settled(400, 300, 512, 512),
         "Ownership: OFF then ON tints a yielded plane again, and OFF returns the other writer's gains");

    reset();
    seen = count_a = 0;
    run_script(foreign_a_then_color, 130, 160);
    PASS(seen && count_a && settled(400, 300, 512, 512),
         "Ownership: a color change tints a yielded plane again, and OFF returns the other writer's gains");

    reset();
    seen = 0;
    run_script(foreign_a_color_first, 30, 60);
    PASS(seen && yield_lines == 0 && settled(400, 512, 512, 512),
         "Ownership: a color change saves only the gain another writer changed, never VitaWarm's own tint");

    reset();
    set_pair(PG_A, 500, 400);
    seen = 0;
    run_script(reset_a_neutral, 50, 80);
    PASS(seen && reapply_lines == 1 && yield_lines == 0 && settled(500, 400, 512, 512),
         "Watchdog: a reset to neutral is reapplied and keeps the originals");
    reset();
    set_pair(PG_A, 500, 400);
    seen = 0;
    run_script(reset_a_base, 50, 80);
    PASS(seen && reapply_lines == 1 && yield_lines == 0 && settled(500, 400, 512, 512),
         "Watchdog: a reset to the originals is reapplied and keeps them");
    reset();
    seen = 0;
    run_script(reset_a_half, 50, 80);
    PASS(seen && reapply_lines == 1 && yield_lines == 0 && settled(512, 512, 512, 512),
         "Watchdog: a reset caught halfway is reapplied, not treated as another writer");

    reset();
    run_script(a_499_at_off, 25, 80);
    PASS(settled(499, 179, 512, 512) && yield_lines == 1 && pending_lines == 0 && vblanks == 4,
         "Ownership: another writer's 499 before OFF is kept, with no retry");
    reset();
    on_vblank = a_499_in_third_vblank;
    run_script(0, 25, 80);
    PASS(settled(499, 179, 512, 512) && yield_lines == 1 && pending_lines == 0 && vblanks == 4,
         "Ownership: another writer's 499 during the OFF wait is kept, with no retry");
    reset();
    seen = 0;
    run_script(asleep_foreign_before_wake, 25, 120);
    PASS(seen && settled(400, 300, 512, 512) && yield_lines == 1 && maps_total == 0,
         "Ownership: a pending OFF yields if another writer changes the plane before wake");

    reset();
    set_pair(PG_A, 500, 400);
    run_script(a_neutral_at_off, 25, 80);
    PASS(settled(512, 512, 512, 512) && yield_lines == 0, "OFF accepts a plane the system already reset to neutral");
    reset();
    run_script(a_half_reset_at_off, 25, 80);
    PASS(settled(512, 512, 512, 512) && yield_lines == 0, "OFF finishes a reset caught halfway");
    reset();
    on_vblank = a_half_reset_in_third_vblank;
    run_script(0, 25, 80);
    PASS(settled(512, 512, 512, 512) && yield_lines == 0 && pending_lines == 1 && done_lines == 1,
         "OFF retries when a reset is caught halfway during the wait");
}

static void test_log_limits(void) {
    int i;
    reset();
    run_worker(plane_a_stuck_60s);
    PASS(reapply_lines == 1 && reapply_bytes == 44, "M3: an unwritable plane logs one REAPPLY line in a minute, not 60");

    reset();
    run_script(reset_a_twice, 0, 100);
    PASS(reapply_lines == 2, "M3: the same reset is logged again after it was fixed in between");

    reset();
    run_script(plane_a_flaps, 0, 1010);
    PASS(reapply_lines == 49, "M3: a different mismatch each second is still logged while under the limit");

    reset();
    run_script(plane_a_flaps, 20001, 20040);
    PASS(reapply_lines == 186 && reapply_bytes <= (int)(VW_LOG_CAP / 2u) && strcmp(last_line, "OFF\n") == 0 &&
             cap_lines == 0 && settled(512, 512, 512, 512),
         "M3: 1,000 changing mismatches stop at half the limit, and OFF still works and is logged");

    reset();
    for (i = 0; i < 20000; i++) {
        log_line(i % 2 ? "ON\n" : "OFF\n");
        log_err(-1 - i % 2);
    }
    PASS(log_bytes <= (int)VW_LOG_CAP && log_bytes > (int)VW_LOG_CAP - 32 && cap_lines == 1 &&
             strcmp(last_line, "LOG_CAP\n") == 0,
         "M3: all lines together stop at 16,384 bytes, and the last line is LOG_CAP");

    reset();
    write_rc = -1;
    for (i = 0; i < 20000; i++) {
        log_line("ON\n");
    }
    PASS(log_bytes <= (int)VW_LOG_CAP, "M3: failed writes also count toward the limit");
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
             power_set_max_brightness_hook < 0 && lcd_table_inject < 0 && !hook_live[0] && !hook_live[1],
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

static void calls_during_install(void) {
    call_during_install = 1;
    module_start(0, 0);
    if (set_calls != 1 || max_brightness != -1 || !status_is("LCD_INIT ok table hooks\n")) {
        abort();
    }
}

/* The stock table is back, no hook or handle is left, and brightness was sent again on the stock table. */
static int lcd_clean(int expected_set_calls) {
    return !table_patched && lcd_table_inject < 0 && lcd_set_brightness_hook < 0 && power_set_max_brightness_hook < 0 &&
           lcd_set_brightness_ref == 0 && power_set_max_brightness_ref == 0 && !hook_live[0] && !hook_live[1] &&
           set_calls == expected_set_calls && set_on_stock && fn_get == 0 && fn_set == 0;
}

/* Everything LCD-related is still installed and tracked. */
static int lcd_active(void) {
    return table_patched && lcd_table_inject >= 0 && lcd_set_brightness_hook >= 0 && power_set_max_brightness_hook >= 0 &&
           hook_live[0] && hook_live[1] && fn_get != 0;
}

static void test_start_failures(void) {
    int rc;

    reset();
    create_rc = -5;
    rc = module_start(0, 0);
    PASS(rc == SCE_KERNEL_START_FAILED && g_thread < 0 && delete_calls == 0 && lcd_clean(2) && brightness_set == 40000,
         "Start: thread creation failure rolls back the LCD patches and returns START_FAILED");

    reset();
    start_rc = -6;
    rc = module_start(0, 0);
    PASS(rc == SCE_KERNEL_START_FAILED && g_thread < 0 && delete_calls == 1 && lcd_clean(2),
         "Start: thread start failure deletes the thread, rolls back, and returns START_FAILED");

    reset();
    create_rc = -5;
    release_rc[1] = -1;
    rc = module_start(0, 0);
    PASS(rc == SCE_KERNEL_START_SUCCESS && hook_live[1] && power_set_max_brightness_hook >= 0 && !hook_live[0] &&
             vitawarmSetEnabled(1) == -1 && vitawarmGetEnabled() == 0,
         "Start: if a hook cannot be released, the plugin stays loaded and refuses ON");
}

static void test_stop_failures(void) {
    int rc;

    reset();
    module_start(0, 0);
    vitawarmSetEnabled(1);
    wait_rc = -1;
    rc = module_stop(0, 0);
    PASS(rc == SCE_KERNEL_STOP_FAIL && g_thread == 77 && delete_calls == 0 && lcd_active() && release_calls[0] == 0 &&
             release_calls[2] == 0 && set_calls == 1,
         "M1: a worker wait timeout returns STOP_FAIL, keeps the thread, and leaves the LCD patches alone");
    PASS(vitawarmGetEnabled() == 0 && vitawarmSetEnabled(1) == -1, "M1: after a failed stop the setting reads OFF and ON is refused");
    wait_rc = 0;
    rc = module_stop(0, 0);
    PASS(rc == SCE_KERNEL_STOP_SUCCESS && wait_calls == 2 && delete_calls == 1 && g_thread < 0 && lcd_clean(2),
         "M1: a second stop finishes once the worker has ended");

    reset();
    module_start(0, 0);
    delete_rc = -1;
    rc = module_stop(0, 0);
    PASS(rc == SCE_KERNEL_STOP_FAIL && g_thread == 77 && lcd_active(), "M1: a failed thread delete returns STOP_FAIL and keeps the handle");

    reset();
    module_start(0, 0);
    g_enabled = g_target_enabled = 1;
    set_pair(PG_A, 347, 179);
    set_pair(PG_B, 347, 179);
    own(0, 500, 400);
    own(1, 512, 512);
    wait_runs_worker = 1;
    rc = module_stop(0, 0);
    PASS(rc == SCE_KERNEL_STOP_SUCCESS && settled(500, 400, 512, 512) && lcd_clean(2),
         "Stop while ON restores both planes, the stock table, and the current brightness");

    reset();
    module_start(0, 0);
    release_rc[0] = -1;
    rc = module_stop(0, 0);
    PASS(rc == SCE_KERNEL_STOP_FAIL && lcd_set_brightness_hook == 11 && lcd_set_brightness_ref != 0 && fn_get != 0 &&
             power_set_max_brightness_hook < 0 && lcd_table_inject < 0 && stop_fail_lines == 1,
         "Stop: a brightness hook that fails to release keeps its handle and returns STOP_FAIL");
    brightness_now = 20000;
    hook_ksceLcdSetBrightness(1);
    PASS(brightness_set == 20000, "Stop: a brightness hook left in place still works");
    release_rc[0] = 0;
    rc = module_stop(0, 0);
    PASS(rc == SCE_KERNEL_STOP_SUCCESS && lcd_set_brightness_hook < 0 && lcd_set_brightness_ref == 0 && !hook_live[0] &&
             release_calls[0] == 2 && release_calls[1] == 1 && release_calls[2] == 1 && delete_calls == 1,
         "Stop: a second stop releases only what was left");

    reset();
    module_start(0, 0);
    release_rc[1] = -1;
    rc = module_stop(0, 0);
    PASS(rc == SCE_KERNEL_STOP_FAIL && power_set_max_brightness_hook == 12 && power_set_max_brightness_ref != 0 &&
             lcd_set_brightness_hook < 0 && lcd_table_inject < 0,
         "Stop: a max-brightness hook that fails to release keeps its handle and returns STOP_FAIL");

    reset();
    module_start(0, 0);
    release_rc[2] = -1;
    rc = module_stop(0, 0);
    PASS(rc == SCE_KERNEL_STOP_FAIL && table_patched && lcd_table_inject == 9 && set_calls == 1 && !hook_live[0] && !hook_live[1],
         "Stop: a table that fails to release keeps its handle, and brightness is not re-applied");

    reset();
    module_start(0, 0);
    brightness_now = 12345;
    rc = module_stop(0, 0);
    PASS(rc == 0 && lcd_clean(2) && brightness_set == 12345, "Stop: current brightness is re-applied after the stock table returns");

    reset();
    module_start(0, 0);
    set_power(0);
    rc = module_stop(0, 0);
    PASS(rc == 0 && !table_patched && set_calls == 1, "Stop: brightness is not sent while the display is asleep, so it cannot wake the panel");

    reset();
    module_start(0, 0);
    brightness_now = 0;
    rc = module_stop(0, 0);
    PASS(rc == 0 && !table_patched && set_calls == 1, "Stop: a current brightness of 0 is not sent, so it cannot turn the panel off");

    reset();
    getter_missing = 1;
    module_start(0, 0);
    rc = module_stop(0, 0);
    PASS(rc == 0 && !table_patched && set_calls == 0, "Stop: a missing brightness getter is not called");
}

static void test_lcd_failures(void) {
    static const char *const rolled_back[2] = {
        "LCD_INIT fail dim_hook rolled_back\n", "LCD_INIT fail max_hook rolled_back\n"
    };
    static const char *const stuck[2] = {
        "LCD_INIT fail dim_hook rollback_fail\n", "LCD_INIT fail max_hook rollback_fail\n"
    };
    int i, rc;

    PASS(fatal_signal(null_max_ref) == 0, "Max-brightness hook survives a null hook reference");
    PASS(fatal_signal(null_brightness_ref) == 0, "M2: brightness hook survives a null hook reference");
    reset();
    PASS(fatal_signal(calls_during_install) == 0, "M2: calls that arrive while taiHEN is still installing the hooks are ignored safely");

    reset();
    getter_missing = 1;
    module_start(0, 0);
    hook_ksceLcdSetBrightness(1);
    PASS(status_is("LCD_INIT partial table max_hook no_getter\n") && brightness_set == 1 && set_calls == 1,
         "A missing brightness getter is reported, not logged as ok");
    reset();
    setter_missing = 1;
    module_start(0, 0);
    PASS(status_is("LCD_INIT partial table hooks no_setter\n") && set_calls == 0, "A missing brightness setter is reported, not logged as ok");
    PASS(module_stop(0, 0) == 0 && !table_patched && set_calls == 0, "A missing brightness setter is not called on stop");

    reset();
    inject_rc = -4;
    rc = module_start(0, 0);
    PASS(rc == 0 && status_is("LCD_INIT skip inject\n") && !hook_live[0] && !hook_live[1] && set_calls == 0,
         "A failed table patch installs no hooks");

    for (i = 0; i < 2; i++) {
        reset();
        hook_rc[i] = -7;
        rc = module_start(0, 0);
        PASS(rc == 0 && g_thread == 77 && lcd_clean(2) && brightness_set == 40000 && status_is(rolled_back[i]),
             i ? "A failed max-brightness hook rolls back the table and the other hook, and the filter still starts"
               : "A failed brightness hook rolls back the table, and the filter still starts");

        reset();
        hook_rc[i] = -7;
        release_rc[2] = -1;
        module_start(0, 0);
        PASS(table_patched && lcd_table_inject == 9 && !hook_live[0] && !hook_live[1] && status_is(stuck[i]),
             i ? "Max-brightness hook failure: a rollback that also fails is reported and keeps the table handle"
               : "Brightness hook failure: a rollback that also fails is reported and keeps the table handle");
    }

    reset();
    getter_missing = 1;
    module_start(0, 0);
    g_lcd_logged = 0;
    run_script(0, 0, 25);
    PASS(g_lcd_logged && log_bytes == (int)strlen("LCD_INIT partial table max_hook no_getter\nON\nOFF\n"),
         "The startup result is written to the log");
}

int main(void) {
    test_settings();
    test_filter();
    test_write_recheck();
    test_off_retry();
    test_ownership();
    test_log_limits();
    test_lcd();
    test_lcd_failures();
    test_start_failures();
    test_stop_failures();
    printf("\n%d passed, %d known v1.5 bugs reproduced, %d failed\n", n_pass, n_known, n_fail);
    return n_fail ? 1 : 0;
}
