#include <psp2kern/display.h>
#include <psp2kern/io/fcntl.h>
#include <psp2kern/io/stat.h>
#include <psp2kern/kernel/cpu.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/sysmem.h>
#include <psp2kern/kernel/sysmem/memtype.h>
#include <psp2kern/kernel/sysroot.h>
#include <psp2kern/kernel/threadmgr/thread.h>
#include <psp2kern/types.h>
#include <taihen.h>

int module_get_offset(SceUID pid, SceUID modid, int segidx, size_t offset, uintptr_t *addr);

/*
 * *KERNEL plugin. Starts off. The thread polls g_target_enabled.
 * module_start does not touch IFTU MMIO and does not open ux0.
 * LCD brightness is applied only after the four startup checks pass.
 */

#define VW_PAGE 0x1000u
#define VW_IDENTITY 0x200u
#define VW_KELVIN_MIN 1500
#define VW_KELVIN_MAX 6300
#define VW_KELVIN_STEP 200
#define VW_LUT_COUNT 26
#define VW_LUT_DEFAULT 7
#define VW_LOG_DIR "ux0:data/VitaWarm"
#define VW_LOG "ux0:data/VitaWarm/vitawarm_v1_5_3.txt"
#define VW_LCD_LOG_ATTEMPTS 30
/* Most bytes logged after one start. REAPPLY lines stop at half, so other lines still fit. */
#define VW_LOG_CAP 16384u
#define VW_LOG_FULL "LOG_CAP\n"

/* Index 0 is Red Light. Indices 1..25 are 1500K..6300K. Default index 7 is 2700K. */
static const uint32_t k_lut_green[VW_LUT_COUNT] = {
    0x000u,
    0x0D2u, 0x0EEu, 0x10Au, 0x122u, 0x137u, 0x14Au, 0x15Bu, 0x16Au, 0x178u,
    0x184u, 0x18Fu, 0x19Au, 0x1A4u, 0x1ADu, 0x1B5u, 0x1BDu, 0x1C4u, 0x1CBu,
    0x1D1u, 0x1D7u, 0x1DDu, 0x1E2u, 0x1E6u, 0x1EBu, 0x1EFu
};
static const uint32_t k_lut_blue[VW_LUT_COUNT] = {
    0x000u,
    0x000u, 0x000u, 0x000u, 0x048u, 0x072u, 0x094u, 0x0B3u, 0x0CFu, 0x0E8u,
    0x101u, 0x118u, 0x12Du, 0x142u, 0x155u, 0x168u, 0x179u, 0x18Au, 0x19Au,
    0x1A9u, 0x1B7u, 0x1C4u, 0x1D1u, 0x1DDu, 0x1E9u, 0x1F4u
};

static volatile int g_stop;
static volatile int g_enabled;
static volatile int g_target_enabled;
/*
 * The requested color is one table index, so a request can never be read half-updated.
 * g_applied_index is the worker's copy. It changes only at the start of a user pass, so both
 * planes always get the same color.
 */
static volatile int g_color_index = VW_LUT_DEFAULT;
static int g_applied_index = VW_LUT_DEFAULT;
static volatile int g_dirty;

/*
 * Write state for one display plane, used only by the worker thread. While the filter is
 * off, an owned plane is one that still has to be restored.
 */
typedef struct {
    int owned;       /* VitaWarm's gains were written and not restored or replaced yet */
    int yielded;     /* another writer took the plane; skip it until the next ON, OFF, or color change */
    uint32_t base_g; /* gains found before the first write; OFF puts these back */
    uint32_t base_b;
    uint32_t last_g; /* gains VitaWarm wrote last */
    uint32_t last_b;
} PlaneState;

enum { VW_RESTORE_DONE, VW_RESTORE_PENDING, VW_RESTORE_YIELDED };

static const uint32_t k_plane_pa[2] = {0xE5020000u, 0xE5021000u};
static PlaneState g_planes[2];
static volatile int g_restore_pending;

static SceUID g_thread = -1;
static int g_last_err;
static unsigned g_log_bytes;
static int g_log_full;
static uint32_t g_reapply_seen[4]; /* gains in the last REAPPLY mismatch */
static int g_reapply_open;         /* that mismatch has not been fixed yet */
static int g_lcd_logged;
static unsigned g_lcd_log_attempts;
static char g_lcd_status[96] = "LCD_INIT pending\n";

#define VW_TABLE_LEN 17
#define VW_KBL_BOOT_FLAG_OFF 0xE8u

static const uint8_t k_sony_stock[VW_TABLE_LEN] = {
    31, 37, 43, 50, 58, 67, 77, 88, 100, 114, 129, 147, 166, 182, 203, 227, 255
};
static const uint8_t vitabright_curve[VW_TABLE_LEN] = {
    1, 3, 5, 8, 13, 20, 29, 41, 57, 76, 95, 116, 137, 161, 190, 220, 255
};

typedef int (*LcdGetFn)(void);
typedef int (*LcdSetFn)(unsigned int brightness);

static LcdGetFn fn_get;
static LcdSetFn fn_set;
static SceUID lcd_table_inject = -1;
static SceUID lcd_set_brightness_hook = -1;
static SceUID power_set_max_brightness_hook = -1;
static tai_hook_ref_t lcd_set_brightness_ref;
static tai_hook_ref_t power_set_max_brightness_ref;

static void lcd_set_status(const char *s) {
    unsigned i = 0;
    while (s[i] && i + 1u < sizeof(g_lcd_status)) {
        g_lcd_status[i] = s[i];
        i++;
    }
    g_lcd_status[i] = 0;
}

static int lcd_bytes_equal(const uint8_t *a, const uint8_t *b, unsigned n) {
    unsigned i;
    for (i = 0; i < n; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
    }
    return 1;
}

static int lcd_curve_ok(void) {
    unsigned i;
    for (i = 0; i < VW_TABLE_LEN; i++) {
        if (vitabright_curve[i] < 1u) {
            return 0;
        }
    }
    return 1;
}

static int lcd_vitabright_loaded(void) {
    tai_module_info_t info;
    const char *names[3] = { "vitabright", "VitaBright", "VitaBrightEX" };
    unsigned i;
    for (i = 0; i < 3u; i++) {
        info.size = sizeof(info);
        if (taiGetModuleInfoForKernel(KERNEL_PID, names[i], &info) >= 0) {
            return 1;
        }
    }
    return 0;
}

/*
 * Hooks read their reference once. It is still 0 if a call arrives before taiHEN has stored
 * it, because taiHEN makes the hook live first.
 */
static tai_hook_ref_t hook_ref(const tai_hook_ref_t *ref) {
    return *(const volatile tai_hook_ref_t *)ref;
}

static int hook_ksceLcdSetBrightness(unsigned int brightness) {
    const tai_hook_ref_t ref = hook_ref(&lcd_set_brightness_ref);
    const LcdGetFn get = fn_get;
    int old_brightness;
    int old_index;

    if (ref == 0) {
        return 0;
    }
    if (brightness != 1u) {
        return TAI_CONTINUE(int, ref, brightness);
    }
    if (get == 0) {
        return TAI_CONTINUE(int, ref, brightness);
    }
    old_brightness = get();
    old_index = (old_brightness >= 2) ? (int)(16U * (unsigned int)(old_brightness - 2) / 65534U) : 0;
    if (old_index < 0) {
        old_index = 0;
    }
    if (old_index > 16) {
        old_index = 16;
    }
    if (old_brightness >= 2 && vitabright_curve[old_index] >= 25u) {
        return TAI_CONTINUE(int, ref, brightness);
    }
    return TAI_CONTINUE(int, ref, (unsigned int)old_brightness);
}

static int hook_kscePowerSetDisplayMaxBrightness(int limit) {
    const tai_hook_ref_t ref = hook_ref(&power_set_max_brightness_ref);
    (void)limit;
    if (ref == 0) {
        return 0;
    }
    return TAI_CONTINUE(int, ref, 0x10000);
}

/*
 * Sends the current brightness again so the panel uses the table that is now in place. 0 is
 * skipped because it would queue the display-off sequence.
 */
static void lcd_reapply_brightness(void) {
    int brightness;
    if (fn_get == 0 || fn_set == 0) {
        return;
    }
    brightness = fn_get();
    if (brightness > 0 && brightness <= 0x10000) {
        fn_set((unsigned int)brightness);
    }
}

/*
 * Releases the hooks and the table. Returns 1 when nothing is left installed. Anything that
 * fails to release keeps its handle, so a later call can try again. Pass display_on = 0 to
 * leave the brightness alone, because setting it could queue the display-on sequence.
 */
static int vitawarm_lcd_cleanup(int display_on) {
    if (lcd_set_brightness_hook >= 0 &&
        taiHookReleaseForKernel(lcd_set_brightness_hook, lcd_set_brightness_ref) >= 0) {
        lcd_set_brightness_hook = -1;
        lcd_set_brightness_ref = 0;
    }
    if (power_set_max_brightness_hook >= 0 &&
        taiHookReleaseForKernel(power_set_max_brightness_hook, power_set_max_brightness_ref) >= 0) {
        power_set_max_brightness_hook = -1;
        power_set_max_brightness_ref = 0;
    }
    if (lcd_table_inject >= 0 && taiInjectReleaseForKernel(lcd_table_inject) >= 0) {
        lcd_table_inject = -1;
        if (display_on) {
            lcd_reapply_brightness();
        }
    }
    if (lcd_set_brightness_hook >= 0 || power_set_max_brightness_hook >= 0 || lcd_table_inject >= 0) {
        return 0;
    }
    fn_get = 0;
    fn_set = 0;
    return 1;
}

static void vitawarm_lcd_init(void) {
    int sw_version;
    uint32_t fw_hi;
    uint32_t table_off = 0;
    uint32_t get_off = 0;
    uint32_t set_off = 0;
    int supported = 0;
    void *kbl_param;
    uint8_t boot_flag;
    tai_module_info_t info;
    uintptr_t table_addr = 0;
    uintptr_t get_addr = 0;
    uintptr_t set_addr = 0;
    uint8_t current[VW_TABLE_LEN];
    unsigned i;

    fn_get = 0;
    fn_set = 0;
    lcd_table_inject = -1;
    lcd_set_brightness_hook = -1;
    power_set_max_brightness_hook = -1;
    lcd_set_brightness_ref = 0;
    power_set_max_brightness_ref = 0;

    sw_version = ksceKernelSysrootGetSystemSwVersion();
    fw_hi = ((uint32_t)sw_version) >> 16;
    if (fw_hi == 0x360u) {
        table_off = 0x1B00u;
        get_off = 0x0EFCu | 1u;
        set_off = 0x1170u | 1u;
        supported = 1;
    } else if (fw_hi == 0x365u || fw_hi == 0x367u || fw_hi == 0x368u || fw_hi == 0x369u || fw_hi == 0x370u) {
        table_off = 0x1B48u;
        get_off = 0x0F08u | 1u;
        set_off = 0x117Cu | 1u;
        supported = 1;
    }
    if (!supported) {
        lcd_set_status("LCD_INIT skip fw\n");
        return;
    }

    kbl_param = ksceKernelSysrootGetKblParam();
    if (kbl_param == 0) {
        lcd_set_status("LCD_INIT skip not_lcd\n");
        return;
    }
    boot_flag = *(const uint8_t *)((uintptr_t)kbl_param + VW_KBL_BOOT_FLAG_OFF);
    if ((boot_flag & 9u) == 0u) {
        lcd_set_status("LCD_INIT skip not_lcd\n");
        return;
    }

    if (lcd_vitabright_loaded()) {
        lcd_set_status("LCD_INIT skip vitabright\n");
        return;
    }

    info.size = sizeof(info);
    if (taiGetModuleInfoForKernel(KERNEL_PID, "SceLcd", &info) < 0) {
        lcd_set_status("LCD_INIT skip scelcd\n");
        return;
    }
    if (module_get_offset(KERNEL_PID, info.modid, 0, table_off, &table_addr) < 0 || table_addr == 0) {
        lcd_set_status("LCD_INIT skip table\n");
        return;
    }
    for (i = 0; i < VW_TABLE_LEN; i++) {
        current[i] = ((const uint8_t *)table_addr)[i];
    }
    if (!lcd_bytes_equal(current, k_sony_stock, VW_TABLE_LEN)) {
        lcd_set_status("LCD_INIT skip mismatch\n");
        return;
    }
    if (!lcd_curve_ok()) {
        lcd_set_status("LCD_INIT skip curve\n");
        return;
    }

    lcd_table_inject = taiInjectDataForKernel(KERNEL_PID, info.modid, 0, table_off, vitabright_curve, VW_TABLE_LEN);
    if (lcd_table_inject < 0) {
        lcd_set_status("LCD_INIT skip inject\n");
        return;
    }

    if (module_get_offset(KERNEL_PID, info.modid, 0, get_off, &get_addr) >= 0 && get_addr != 0) {
        fn_get = (LcdGetFn)get_addr;
    }
    if (module_get_offset(KERNEL_PID, info.modid, 0, set_off, &set_addr) >= 0 && set_addr != 0) {
        fn_set = (LcdSetFn)set_addr;
    }
    lcd_reapply_brightness();

    lcd_set_brightness_hook = taiHookFunctionExportForKernel(
        KERNEL_PID, &lcd_set_brightness_ref, "SceLcd", TAI_ANY_LIBRARY, 0x581D3A87u, hook_ksceLcdSetBrightness);
    if (lcd_set_brightness_hook < 0) {
        lcd_set_status(vitawarm_lcd_cleanup(1) ? "LCD_INIT fail dim_hook rolled_back\n"
                                               : "LCD_INIT fail dim_hook rollback_fail\n");
        return;
    }
    power_set_max_brightness_hook = taiHookFunctionExportForKernel(
        KERNEL_PID, &power_set_max_brightness_ref, "ScePower", TAI_ANY_LIBRARY, 0x77027B6Bu, hook_kscePowerSetDisplayMaxBrightness);

    if (power_set_max_brightness_hook < 0) {
        lcd_set_status(vitawarm_lcd_cleanup(1) ? "LCD_INIT fail max_hook rolled_back\n"
                                               : "LCD_INIT fail max_hook rollback_fail\n");
        return;
    }

    /* Without the getter, idle-dim protection is inactive and brightness is not re-applied. */
    if (fn_get == 0) {
        lcd_set_status("LCD_INIT partial table max_hook no_getter\n");
    } else if (fn_set == 0) {
        lcd_set_status("LCD_INIT partial table hooks no_setter\n");
    } else {
        lcd_set_status("LCD_INIT ok table hooks\n");
    }
}

/* Rounds to the nearest table entry. Returns -1 unless kelvin is 0 or 1500..6300. */
static int kelvin_index(int kelvin) {
    if (kelvin == 0) {
        return 0;
    }
    if (kelvin < VW_KELVIN_MIN || kelvin > VW_KELVIN_MAX) {
        return -1;
    }
    return 1 + (kelvin - VW_KELVIN_MIN + (VW_KELVIN_STEP / 2)) / VW_KELVIN_STEP;
}

static int index_kelvin(int idx) {
    return idx == 0 ? 0 : VW_KELVIN_MIN + (idx - 1) * VW_KELVIN_STEP;
}

int vitawarmGetEnabled(void) {
    int state;
    ENTER_SYSCALL(state);
    int res = g_target_enabled;
    EXIT_SYSCALL(state);
    return res;
}

int vitawarmSetEnabled(int enabled) {
    int state;
    ENTER_SYSCALL(state);
    if ((enabled != 0 && enabled != 1) || g_stop) {
        EXIT_SYSCALL(state);
        return -1;
    }
    g_target_enabled = enabled;
    EXIT_SYSCALL(state);
    return 0;
}

int vitawarmGetKelvin(void) {
    int state;
    ENTER_SYSCALL(state);
    int res = index_kelvin(g_color_index);
    EXIT_SYSCALL(state);
    return res;
}

int vitawarmSetKelvin(int kelvin) {
    int state;
    int idx;
    ENTER_SYSCALL(state);
    idx = kelvin_index(kelvin);
    if (idx < 0) {
        EXIT_SYSCALL(state);
        return -1;
    }
    g_color_index = idx;
    __atomic_thread_fence(__ATOMIC_SEQ_CST); /* the worker must see the index once it sees g_dirty */
    g_dirty = 1;
    EXIT_SYSCALL(state);
    return index_kelvin(idx);
}

static int lut_green_ok(uint32_t value) {
    unsigned i;
    for (i = 0; i < VW_LUT_COUNT; i++) {
        if (k_lut_green[i] == value) {
            return 1;
        }
    }
    return 0;
}

static int lut_blue_ok(uint32_t value) {
    unsigned i;
    for (i = 0; i < VW_LUT_COUNT; i++) {
        if (k_lut_blue[i] == value) {
            return 1;
        }
    }
    return 0;
}

static int value_ok(uint32_t value) {
    return value == VW_IDENTITY || lut_green_ok(value) || lut_blue_ok(value);
}

static int off_refused(uint32_t off) {
    return off == 0x40u || off == 0x54u || off == 0x58u || off == 0x90u;
}

static int paddr_ok(uint32_t pa) {
    return pa == 0xE3101000u || pa == 0xE3102000u || pa == 0xE5020000u || pa == 0xE5021000u || pa == 0xE5022000u;
}

static void zero_bytes(void *dst, unsigned n) {
    unsigned char *p = (unsigned char *)dst;
    unsigned i;
    for (i = 0; i < n; i++) {
        p[i] = 0;
    }
}

static unsigned slen(const char *s) {
    unsigned n = 0;
    while (s[n]) {
        n++;
    }
    return n;
}

/*
 * Appends one line unless it would take this start's total past limit. The count goes up even
 * if the write fails, so the limit always holds.
 */
static void log_write(const char *s, unsigned limit) {
    SceIoStat st;
    SceUID fd;
    unsigned n = slen(s);
    const int full = g_log_bytes + n > limit;
    if (g_log_full || (full && limit < VW_LOG_CAP - (sizeof(VW_LOG_FULL) - 1u))) {
        return;
    }
    if (ksceIoGetstat(VW_LOG_DIR, &st) < 0 || !SCE_S_ISDIR(st.st_mode)) {
        return;
    }
    fd = ksceIoOpen(VW_LOG, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (fd < 0) {
        return;
    }
    if (full) {
        g_log_full = 1;
        s = VW_LOG_FULL;
        n = sizeof(VW_LOG_FULL) - 1u;
    }
    g_log_bytes += n;
    ksceIoWrite(fd, s, n);
    ksceIoClose(fd);
}

static void log_line(const char *s) {
    log_write(s, VW_LOG_CAP - (sizeof(VW_LOG_FULL) - 1u));
}

static void log_err(int rc) {
    char line[16];
    static const char hex[] = "0123456789ABCDEF";
    unsigned v = (unsigned)rc;
    unsigned i;
    if (rc == g_last_err) {
        return;
    }
    g_last_err = rc;
    line[0] = 'E';
    line[1] = 'R';
    line[2] = 'R';
    line[3] = ' ';
    for (i = 0; i < 8u; i++) {
        line[4u + i] = hex[(v >> (28u - 4u * i)) & 0xFu];
    }
    line[12] = '\n';
    line[13] = 0;
    log_line(line);
}

/* Logs a mismatch once. It is logged again only if the gains change or it comes back after a fix. */
static void log_reapply(uint32_t a148, uint32_t a158, uint32_t b148, uint32_t b158) {
    char line[56];
    static const char hex[] = "0123456789ABCDEF";
    uint32_t w[4];
    unsigned i;
    unsigned p = 0;
    int same = g_reapply_open;
    const char *tag = "REAPPLY";
    w[0] = a148;
    w[1] = a158;
    w[2] = b148;
    w[3] = b158;
    for (i = 0; i < 4u; i++) {
        same = same && g_reapply_seen[i] == w[i];
        g_reapply_seen[i] = w[i];
    }
    g_reapply_open = 1;
    if (same) {
        return;
    }
    while (*tag && p < sizeof(line) - 1u) {
        line[p++] = *tag++;
    }
    for (i = 0; i < 4u && p + 10u < sizeof(line); i++) {
        unsigned b;
        line[p++] = ' ';
        for (b = 0; b < 8u; b++) {
            line[p++] = hex[(w[i] >> (28u - 4u * b)) & 0xFu];
        }
    }
    line[p++] = '\n';
    line[p] = 0;
    log_write(line, VW_LOG_CAP / 2u);
}

static int load32(const volatile uint32_t *page, uint32_t off, const uint32_t *allow, unsigned nallow, uint32_t *out) {
    unsigned i;
    uint32_t value;
    int ok = 0;
    if (page == 0 || out == 0 || allow == 0 || off_refused(off) || (off & 3u) != 0u || off >= VW_PAGE) {
        return -21;
    }
    for (i = 0; i < nallow; i++) {
        if (allow[i] == off) {
            ok = 1;
            break;
        }
    }
    if (!ok) {
        return -23;
    }
    asm volatile("dmb sy" ::: "memory");
    value = *(const volatile uint32_t *)((uintptr_t)page + off);
    asm volatile("dmb sy" ::: "memory");
    *out = value;
    return 0;
}

/* Only table values, neutral, and the plane's own saved gain can be written. */
static int store_148(volatile uint32_t *page, uint32_t value, uint32_t base) __attribute__((noinline));
static int store_158(volatile uint32_t *page, uint32_t value, uint32_t base) __attribute__((noinline));

static int store_148(volatile uint32_t *page, uint32_t value, uint32_t base) {
    if (page == 0 || (!value_ok(value) && value != base)) {
        return -47;
    }
    asm volatile("dmb sy" ::: "memory");
    asm volatile("dsb sy" ::: "memory");
    *(volatile uint32_t *)((uintptr_t)page + 0x148u) = value;
    asm volatile("dmb sy" ::: "memory");
    asm volatile("dsb sy" ::: "memory");
    return 0;
}

static int store_158(volatile uint32_t *page, uint32_t value, uint32_t base) {
    if (page == 0 || (!value_ok(value) && value != base)) {
        return -47;
    }
    asm volatile("dmb sy" ::: "memory");
    asm volatile("dsb sy" ::: "memory");
    *(volatile uint32_t *)((uintptr_t)page + 0x158u) = value;
    asm volatile("dmb sy" ::: "memory");
    asm volatile("dsb sy" ::: "memory");
    return 0;
}

static int map_page(uint32_t pa, SceUID *uid_out, void **page) {
    SceKernelAllocMemBlockKernelOpt opt;
    SceUID uid;
    void *va = 0;
    int rc;
    *uid_out = -1;
    *page = 0;
    if (!paddr_ok(pa)) {
        return -24;
    }
    zero_bytes(&opt, sizeof(opt));
    opt.size = (SceSize)sizeof(opt);
    opt.attr = (SceUInt32)SCE_KERNEL_ALLOC_MEMBLOCK_ATTR_HAS_PADDR;
    opt.paddr = pa;
    uid = ksceKernelAllocMemBlock("vitawarm4", SCE_KERNEL_MEMBLOCK_TYPE_KERNEL_IO_SO_RW, VW_PAGE, &opt);
    if (uid < 0) {
        return (int)uid;
    }
    rc = ksceKernelGetMemBlockBase(uid, &va);
    if (rc < 0 || va == 0) {
        ksceKernelFreeMemBlock(uid);
        return rc < 0 ? rc : -25;
    }
    *uid_out = uid;
    *page = va;
    return 0;
}

static void unmap_page(SceUID uid) {
    if (uid >= 0) {
        ksceKernelFreeMemBlock(uid);
    }
}

static int read_at(uint32_t pa, uint32_t off, const uint32_t *allow, unsigned n, uint32_t *out) {
    SceUID uid = -1;
    void *page = 0;
    int rc = map_page(pa, &uid, &page);
    if (rc < 0) {
        return rc;
    }
    rc = load32((const volatile uint32_t *)page, off, allow, n, out);
    unmap_page(uid);
    return rc;
}

/* 0 when the LCD path is gated, asleep, or not the handheld head. */
static int display_ready(void) {
    static const uint32_t gate_off[1] = {0x80u};
    static const uint32_t ctrl_off[1] = {0x00u};
    uint32_t reset80 = 0;
    uint32_t gate80 = 0;
    uint32_t ctrl0 = 0;
    if (ksceDisplayGetPrimaryHead() != 0) {
        return 0;
    }
    if (read_at(0xE3101000u, 0x80u, gate_off, 1u, &reset80) < 0) {
        return 0;
    }
    if (read_at(0xE3102000u, 0x80u, gate_off, 1u, &gate80) < 0) {
        return 0;
    }
    if ((reset80 & 7u) != 0u || (gate80 & 0xFu) == 0u) {
        return 0;
    }
    if (read_at(0xE5022000u, 0x00u, ctrl_off, 1u, &ctrl0) < 0) {
        return 0;
    }
    return (ctrl0 & 1u) != 0u;
}

/* Plane enabled, red gain neutral, and all six off-diagonal terms zero. */
static int plane_safe(volatile uint32_t *page) {
    static const uint32_t offs[8] = {0x100u, 0x138u, 0x13Cu, 0x140u, 0x144u, 0x14Cu, 0x150u, 0x154u};
    uint32_t w = 0;
    unsigned i;
    if (load32(page, 0x100u, offs, 8u, &w) < 0 || w != 1u) {
        return 0;
    }
    for (i = 1; i < 8u; i++) {
        if (load32(page, offs[i], offs, 8u, &w) < 0 || (w & 0xFFFu) != (i == 1u ? VW_IDENTITY : 0u)) {
            return 0;
        }
    }
    return 1;
}

static int read_pair(uint32_t pa, uint32_t *g, uint32_t *b) {
    static const uint32_t offs[2] = {0x148u, 0x158u};
    SceUID uid = -1;
    void *page = 0;
    int rc = map_page(pa, &uid, &page);
    if (rc < 0) {
        return rc;
    }
    rc = load32((const volatile uint32_t *)page, 0x148u, offs, 2u, g);
    if (rc == 0) {
        rc = load32((const volatile uint32_t *)page, 0x158u, offs, 2u, b);
    }
    unmap_page(uid);
    return rc;
}

static int load_gains(const volatile uint32_t *page, uint32_t *g, uint32_t *b) {
    static const uint32_t offs[2] = {0x148u, 0x158u};
    return load32(page, 0x148u, offs, 2u, g) == 0 && load32(page, 0x158u, offs, 2u, b) == 0;
}

/*
 * Waits for vblank, then reads both gains again. Returns a negative value if the display or
 * plane is no longer usable, 0 if either gain changed during the wait, and 1 if a write can
 * go ahead. The gains are valid for 0 and 1. The display check comes first, so the plane is
 * not read again if the display has already powered off.
 */
static int wait_and_recheck(volatile uint32_t *page, uint32_t *g, uint32_t *b) {
    uint32_t g_before = 0;
    uint32_t b_before = 0;
    if (!load_gains(page, &g_before, &b_before) || ksceDisplayWaitVblankStart() < 0) {
        return -1;
    }
    if (!display_ready() || !plane_safe(page) || !load_gains(page, g, b)) {
        return -1;
    }
    return *g == g_before && *b == b_before;
}

/*
 * A gain that is not VitaWarm's last value, the saved original, or neutral came from another
 * writer. Each gain is checked separately, so a system reset caught halfway is not foreign.
 */
static int foreign(uint32_t value, uint32_t last, uint32_t base) {
    return value != last && value != base && value != VW_IDENTITY;
}

static void log_yield(int idx) {
    log_line(idx ? "YIELD B\n" : "YIELD A\n");
}

/*
 * Tints one plane. The first write saves the gains it replaces, and later writes keep them.
 * If another writer has changed an owned plane, a watchdog pass (user_request 0) gives the
 * plane up. A user request tints it and saves the other writer's gains as the new original.
 */
static int apply_plane(int idx, int user_request) {
    PlaneState *s = &g_planes[idx];
    SceUID uid = -1;
    void *page = 0;
    uint32_t g = 0;
    uint32_t b = 0;
    uint32_t target_g;
    uint32_t target_b;
    int rc;
    if (s->yielded) {
        return 0;
    }
    rc = map_page(k_plane_pa[idx], &uid, &page);
    if (rc < 0) {
        log_err(rc);
        return rc;
    }
    if (!plane_safe((volatile uint32_t *)page) || wait_and_recheck((volatile uint32_t *)page, &g, &b) != 1) {
        unmap_page(uid);
        return 0;
    }
    if (s->owned && !user_request && (foreign(g, s->last_g, s->base_g) || foreign(b, s->last_b, s->base_b))) {
        s->owned = 0;
        s->yielded = 1;
        unmap_page(uid);
        log_yield(idx);
        return 0;
    }
    if (!s->owned || foreign(g, s->last_g, s->base_g)) {
        s->base_g = g;
    }
    if (!s->owned || foreign(b, s->last_b, s->base_b)) {
        s->base_b = b;
    }
    target_g = k_lut_green[g_applied_index];
    target_b = k_lut_blue[g_applied_index];
    s->last_g = target_g;
    s->last_b = target_b;
    s->owned = 1;
    rc = store_148((volatile uint32_t *)page, target_g, s->base_g);
    if (rc == 0) {
        rc = store_158((volatile uint32_t *)page, target_b, s->base_b);
    }
    unmap_page(uid);
    if (rc < 0) {
        log_err(rc);
    } else {
        g_last_err = 0;
    }
    return rc;
}

/*
 * A user pass picks up the latest requested color once, for both planes. A change that arrives
 * later sets g_dirty again and gets its own pass. A watchdog pass keeps the current color.
 */
static void apply_both(int user_request) {
    if (user_request) {
        g_dirty = 0;
        __atomic_thread_fence(__ATOMIC_SEQ_CST); /* clear g_dirty before reading the index */
        g_applied_index = g_color_index;
    }
    if (!display_ready()) {
        return;
    }
    apply_plane(0, user_request);
    if (!display_ready()) {
        return;
    }
    apply_plane(1, user_request);
}

/* Puts the saved gains back on an owned plane. Never touches a plane VitaWarm does not own. */
static int restore_plane(int idx) {
    PlaneState *s = &g_planes[idx];
    SceUID uid = -1;
    void *page = 0;
    uint32_t g = 0;
    uint32_t b = 0;
    int same;
    int rc;
    if (!s->owned) {
        return VW_RESTORE_DONE;
    }
    if (!display_ready()) {
        return VW_RESTORE_PENDING;
    }
    rc = map_page(k_plane_pa[idx], &uid, &page);
    if (rc < 0) {
        log_err(rc);
        return VW_RESTORE_PENDING;
    }
    same = plane_safe((volatile uint32_t *)page) ? wait_and_recheck((volatile uint32_t *)page, &g, &b) : -1;
    if (same < 0) {
        unmap_page(uid);
        return VW_RESTORE_PENDING;
    }
    if (foreign(g, s->last_g, s->base_g) || foreign(b, s->last_b, s->base_b)) {
        s->owned = 0;
        unmap_page(uid);
        log_yield(idx);
        return VW_RESTORE_YIELDED;
    }
    if (g == s->last_g || b == s->last_b) {
        if (!same || store_148((volatile uint32_t *)page, s->base_g, s->base_g) < 0 ||
            store_158((volatile uint32_t *)page, s->base_b, s->base_b) < 0) {
            unmap_page(uid);
            return VW_RESTORE_PENDING;
        }
    }
    /* Otherwise the system already reset both gains, so there is nothing to put back. */
    s->owned = 0;
    unmap_page(uid);
    return VW_RESTORE_DONE;
}

static void restore_both(void) {
    int a = restore_plane(0);
    int b = restore_plane(1);
    g_restore_pending = a == VW_RESTORE_PENDING || b == VW_RESTORE_PENDING;
}

static void clear_yielded(void) {
    g_planes[0].yielded = 0;
    g_planes[1].yielded = 0;
}

static void turn_off(void) {
    g_enabled = 0;
    g_dirty = 0;
    clear_yielded();
    restore_both();
    log_line(g_restore_pending ? "OFF pending\n" : "OFF\n");
}

static void watchdog(void) {
    uint32_t a148 = 0;
    uint32_t a158 = 0;
    uint32_t b148 = 0;
    uint32_t b158 = 0;
    const uint32_t g = k_lut_green[g_applied_index];
    const uint32_t b = k_lut_blue[g_applied_index];
    if (!display_ready()) {
        return;
    }
    if (read_pair(k_plane_pa[0], &a148, &a158) < 0 || read_pair(k_plane_pa[1], &b148, &b158) < 0) {
        return;
    }
    if ((g_planes[0].yielded || (a148 == g && a158 == b)) &&
        (g_planes[1].yielded || (b148 == g && b158 == b))) {
        g_reapply_open = 0;
        return;
    }
    log_reapply(a148, a158, b148, b158);
    apply_both(0);
}

static int tint_thread(SceSize args, void *argp) {
    unsigned tick = 0;
    (void)args;
    (void)argp;
    while (!g_stop) {
        const int want = g_target_enabled;
        if (want != g_enabled) {
            if (want) {
                g_enabled = 1;
                g_restore_pending = 0;
                clear_yielded();
                apply_both(1);
                log_line("ON\n");
            } else {
                turn_off();
            }
        } else if (g_dirty && g_enabled) {
            clear_yielded();
            apply_both(1);
        }
        tick++;
        if (!g_lcd_logged && (tick % 20u) == 0u) {
            SceIoStat st;
            g_lcd_log_attempts++;
            if (ksceIoGetstat(VW_LOG_DIR, &st) >= 0 && SCE_S_ISDIR(st.st_mode)) {
                log_line(g_lcd_status);
                g_lcd_logged = 1;
            } else if (g_lcd_log_attempts >= VW_LCD_LOG_ATTEMPTS) {
                g_lcd_logged = 1;
            }
        }
        if (g_enabled && (tick % 20u) == 0u) {
            watchdog();
        } else if (g_restore_pending && (tick % 20u) == 0u) {
            restore_both();
            if (!g_restore_pending) {
                log_line("OFF done\n");
            }
        }
        ksceKernelDelayThread(50000);
    }
    if (g_enabled || g_restore_pending) {
        turn_off();
    }
    return 0;
}

int module_start(SceSize args, const void *argp) {
    (void)args;
    (void)argp;
    g_stop = 0;
    g_enabled = 0;
    g_target_enabled = 0;
    g_color_index = VW_LUT_DEFAULT;
    g_applied_index = VW_LUT_DEFAULT;
    g_dirty = 0;
    zero_bytes(g_planes, sizeof(g_planes));
    g_restore_pending = 0;
    g_lcd_logged = 0;
    g_lcd_log_attempts = 0;
    g_log_bytes = 0;
    g_log_full = 0;
    g_reapply_open = 0;
    vitawarm_lcd_init();
    g_thread = ksceKernelCreateThread("VitaWarmThread", tint_thread, 0xA0, 0x2000, 0, 0, NULL);
    if (g_thread >= 0 && ksceKernelStartThread(g_thread, 0, NULL) < 0) {
        ksceKernelDeleteThread(g_thread);
        g_thread = -1;
    }
    if (g_thread < 0) {
        g_stop = 1;
        /* If a hook could not be released, stay loaded: SceLcd or ScePower still calls this code. */
        return vitawarm_lcd_cleanup(1) ? SCE_KERNEL_START_FAILED : SCE_KERNEL_START_SUCCESS;
    }
    return SCE_KERNEL_START_SUCCESS;
}

/*
 * Fails, and leaves the rest in place, if the worker may still be running or an LCD patch could
 * not be released. Unloading then would free code that is still in use. Stop can be called again.
 */
int module_stop(SceSize args, const void *argp) {
    int stat = 0;
    SceUInt timeout = 3000000;
    (void)args;
    (void)argp;
    g_stop = 1;
    g_target_enabled = 0;
    if (g_thread >= 0) {
        if (ksceKernelWaitThreadEnd(g_thread, &stat, &timeout) < 0 || ksceKernelDeleteThread(g_thread) < 0) {
            return SCE_KERNEL_STOP_FAIL;
        }
        g_thread = -1;
    }
    if (g_enabled) {
        g_enabled = 0;
        restore_both();
    }
    if (!vitawarm_lcd_cleanup(display_ready())) {
        log_line("STOP_FAIL lcd\n");
        return SCE_KERNEL_STOP_FAIL;
    }
    return SCE_KERNEL_STOP_SUCCESS;
}

int _start(SceSize args, const void *argp) __attribute__((weak, alias("module_start")));
