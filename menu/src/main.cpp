#include <paf.h>
#include <psp2/kernel/modulemgr.h>
#include <psp2/kernel/threadmgr.h>
#include <stddef.h>
#include <stdint.h>
#include <taihen.h>

#include "vitawarm_impose.h"
#include "vitawarm_log.h"

/** SceShell import NIDs used by Caffeine and PSVshellPlus on FW 3.65. */
#define SCE_SHELL_AVCONFIG_LIBRARY 0x79E0F03FU
#define SCE_SHELL_AVCONFIG_FUNCTION 0xFB5E3E74U
#define SCE_SHELL_WIRED_ETHERNET_LIBRARY 0x3D643CE8U
#define SCE_SHELL_WIRED_ETHERNET_FUNCTION 0xB7CFFF5CU

/** Offset in power_manage_plugin interface 1 holding the impose root accessor. */
#define POWER_ROOT_IMPOSE_ROOT_OFFSET 0x54U

/** Max frames to wait for the Quick Menu box after the open hook fires. */
#define IMPOSE_RETRY_FRAMES 120U

/** module_stop waits up to 3 seconds for the main thread to remove the menu rows and hooks. */
#define STOP_POLL_US 10000U
#define STOP_POLL_COUNT 300
/** Lets the main thread return from this module after its last step. */
#define STOP_GRACE_US 100000U

extern "C" {
extern const uint8_t vitawarm_rco_start[];
extern const uint8_t vitawarm_rco_end[];
}

void* operator new(size_t size) { return sce_paf_malloc(size); }

void operator delete(void* ptr) noexcept { sce_paf_free(ptr); }

void operator delete(void* ptr, size_t size) noexcept {
    (void)size;
    sce_paf_free(ptr);
}

/**
 * C++ equivalent of TAI_CONTINUE. The SDK macro casts through `type(*)()`,
 * which C++ treats as a zero-argument function and rejects extra hook args.
 * This keeps the same next-hook / original-function chain.
 */
#define VITAWARM_TAI_CONTINUE(fn, href, ...)                                                                       \
    ({                                                                                                             \
        struct _tai_hook_user* cur_ = (struct _tai_hook_user*)(href);                                              \
        struct _tai_hook_user* next_ = (struct _tai_hook_user*)cur_->next;                                         \
        (next_ == NULL) ? ((__typeof__(&fn))cur_->old)(__VA_ARGS__) : ((__typeof__(&fn))next_->func)(__VA_ARGS__); \
    })

namespace {

using GetImposeRootFn = paf::ui::Widget* (*)();

enum { HOOK_AVCONFIG, HOOK_ETHERNET, HOOK_COUNT };
enum { STOP_NONE, STOP_RUNNING, STOP_DONE, STOP_FAILED };

tai_hook_ref_t g_hook_ref[HOOK_COUNT];
SceUID g_hook_id[HOOK_COUNT] = {-1, -1};
tai_hook_ref_t g_probe_ref[HOOK_COUNT];
SceUID g_probe_id[HOOK_COUNT] = {-1, -1};
bool g_hook_chained[HOOK_COUNT];

paf::Plugin* g_plugin = NULL;
paf::ui::Widget* g_impose_root = NULL;
bool g_startup_entered = false; /* the one-time shell hook ran, so vitawarm_ui was requested */
bool g_startup_done = false;    /* vitawarm_ui and the Quick Menu root are both ready */
const char* g_startup_error = NULL;
bool g_block_pending = false;
uint32_t g_impose_frames = 0;
int g_stop_state = STOP_NONE;

int stop_state() { return __atomic_load_n(&g_stop_state, __ATOMIC_ACQUIRE); }

void on_plugin_started(paf::Plugin* plugin) { g_plugin = plugin; }

/**
 * ScePaf keeps the resource pointer for as long as vitawarm_ui exists, which is until SceShell
 * exits. This copy is never freed, so the pointer stays valid if this module is unloaded.
 */
uint8_t* copy_rco(uint32_t size) {
    uint8_t* block = static_cast<uint8_t*>(sce_paf_malloc(size + 15U));
    if (block == NULL) {
        return NULL;
    }
    /* Same 16-byte alignment as the embedded file. */
    block = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(block) + 15U) & ~static_cast<uintptr_t>(15U));
    sce_paf_memcpy(block, vitawarm_rco_start, size);
    return block;
}

/** Runs once. Loading the same plugin name twice is never attempted. */
void load_plugin() {
    const uint32_t rco_size = (uint32_t)(vitawarm_rco_end - vitawarm_rco_start);
    uint8_t* rco = (rco_size == 0) ? NULL : copy_rco(rco_size);
    if (rco == NULL) {
        return;
    }

    paf::Plugin::InitParam init_param;
    init_param.name = "vitawarm_ui";
    init_param.caller_name = "__main__";
    init_param.resource_data = rco;
    init_param.resource_data_size = rco_size;
    init_param.start_func = on_plugin_started;
    paf::Plugin::LoadSync(init_param);
}

paf::ui::Widget* find_impose_root() {
    paf::Plugin* power_manage = paf::Plugin::Find("power_manage_plugin");
    if (power_manage == NULL) {
        return NULL;
    }

    void* power_root = power_manage->GetInterface(1);
    if (power_root == NULL) {
        return NULL;
    }

    const GetImposeRootFn get_impose_root = *reinterpret_cast<const GetImposeRootFn*>(
        reinterpret_cast<uintptr_t>(power_root) + POWER_ROOT_IMPOSE_ROOT_OFFSET);
    return (get_impose_root == NULL) ? NULL : get_impose_root();
}

/**
 * Only looks things up, so it is safe to repeat. It runs at startup, then once per Quick Menu
 * opening until it succeeds. Each different failure is logged once.
 */
bool finish_startup() {
    const char* error = NULL;

    if (g_startup_done) {
        return true;
    }
    if (g_plugin == NULL) {
        error = "STARTUP fail vitawarm_ui\n";
    } else {
        g_impose_root = find_impose_root();
        if (g_impose_root == NULL) {
            error = "STARTUP fail impose_root\n";
        }
    }
    if (error != NULL) {
        if (error != g_startup_error) {
            vitawarm_log_line(error);
            g_startup_error = error;
        }
        return false;
    }
    g_startup_done = true;
    vitawarm_log_line("STARTUP ok\n");
    return true;
}

/** True when there is nothing left to do for this Quick Menu opening. */
bool impose_step() {
    if (!finish_startup()) {
        return true;
    }

    paf::ui::Widget* box = g_impose_root->FindChild(paf::IDParam(kVitawarmQuickMenuBoxId));
    if (box == NULL) {
        return false;
    }

    VitawarmImpose* active = VitawarmImpose::active();
    if (active != NULL && active->box() != box) {
        /* That Quick Menu is gone, and its widgets with it. */
        delete active;
    }
    if (box->FindChild(paf::IDParam(kVitawarmIdRow)) != NULL) {
        return true;
    }
    delete VitawarmImpose::active();

    VitawarmImpose* impose = new VitawarmImpose(g_plugin, g_impose_root, box);
    if (impose->failed()) {
        delete impose;
    }
    return true;
}

void impose_task(void* arg) {
    (void)arg;

    if (++g_impose_frames > IMPOSE_RETRY_FRAMES || impose_step()) {
        g_block_pending = false;
        paf::common::MainThreadCallList::Unregister(impose_task, NULL);
    }
}

bool paf_system_supports_wired_ethernet_patched() {
    if (!g_block_pending && stop_state() == STOP_NONE) {
        g_block_pending = true;
        g_impose_frames = 0;
        paf::common::MainThreadCallList::Register(impose_task, NULL);
    }
    return VITAWARM_TAI_CONTINUE(paf_system_supports_wired_ethernet_patched, g_hook_ref[HOOK_ETHERNET]);
}

int sce_avconfig_register_callback_patched(SceUID cbid, int a2) {
    if (!g_startup_entered && stop_state() == STOP_NONE) {
        g_startup_entered = true;
        load_plugin();
        finish_startup();
        /* Installed even after a failure, because every Quick Menu opening checks again. */
        g_hook_id[HOOK_ETHERNET] = taiHookFunctionImport(&g_hook_ref[HOOK_ETHERNET],
                                                         "SceShell",
                                                         SCE_SHELL_WIRED_ETHERNET_LIBRARY,
                                                         SCE_SHELL_WIRED_ETHERNET_FUNCTION,
                                                         (const void*)paf_system_supports_wired_ethernet_patched);
        if (g_hook_id[HOOK_ETHERNET] < 0) {
            vitawarm_log_value("STARTUP fail hook", g_hook_id[HOOK_ETHERNET]);
        }
    }

    const int orig_ret =
        VITAWARM_TAI_CONTINUE(sce_avconfig_register_callback_patched, g_hook_ref[HOOK_AVCONFIG], cbid, a2);

    /*
     * Always released after the first call, even if startup failed. Keeping it for a retry could
     * run another plugin's one-time startup twice.
     */
    if (g_hook_id[HOOK_AVCONFIG] >= 0 && taiHookRelease(g_hook_id[HOOK_AVCONFIG], g_hook_ref[HOOK_AVCONFIG]) >= 0) {
        g_hook_id[HOOK_AVCONFIG] = -1;
    }

    return orig_ret;
}

int avconfig_probe(SceUID cbid, int a2) {
    return VITAWARM_TAI_CONTINUE(avconfig_probe, g_probe_ref[HOOK_AVCONFIG], cbid, a2);
}

bool ethernet_probe() { return VITAWARM_TAI_CONTINUE(ethernet_probe, g_probe_ref[HOOK_ETHERNET]); }

/**
 * Releases a hook only when that is safe before an unload.
 *
 * taiHEN puts a new hook directly after the first hook in a chain. When it releases a hook that is
 * not first, it leaves the first hook's user-mode next pointer aimed at the released one. The
 * other plugin would then call code that no longer exists. A second hook shows the position: if
 * our next pointer now leads to it, ours is first. Ours is then released before the second one,
 * so each is first when it goes.
 *
 * If another plugin is first, both stay installed and only pass calls on.
 */
bool release_hook(int i) {
    static const uint32_t library[HOOK_COUNT] = {SCE_SHELL_AVCONFIG_LIBRARY, SCE_SHELL_WIRED_ETHERNET_LIBRARY};
    static const uint32_t function[HOOK_COUNT] = {SCE_SHELL_AVCONFIG_FUNCTION, SCE_SHELL_WIRED_ETHERNET_FUNCTION};
    const void* const probe[HOOK_COUNT] = {(const void*)avconfig_probe, (const void*)ethernet_probe};

    if (g_hook_chained[i]) {
        return false;
    }
    if (g_hook_id[i] >= 0) {
        if (g_probe_id[i] < 0) {
            g_probe_id[i] = taiHookFunctionImport(&g_probe_ref[i], "SceShell", library[i], function[i], probe[i]);
            if (g_probe_id[i] < 0) {
                return false;
            }
        }
        if (((const struct _tai_hook_user*)g_hook_ref[i])->next != g_probe_ref[i]) {
            g_hook_chained[i] = true;
            return false;
        }
        if (taiHookRelease(g_hook_id[i], g_hook_ref[i]) < 0) {
            return false;
        }
        g_hook_id[i] = -1;
    }
    if (g_probe_id[i] >= 0) {
        if (taiHookRelease(g_probe_id[i], g_probe_ref[i]) < 0) {
            return false;
        }
        g_probe_id[i] = -1;
    }
    return true;
}

int release_hooks() {
    const bool avconfig = release_hook(HOOK_AVCONFIG);
    const bool ethernet = release_hook(HOOK_ETHERNET);
    return (avconfig && ethernet) ? STOP_DONE : STOP_FAILED;
}

/** Runs every frame on the main thread, the only thread that may touch widgets. */
void stop_task(void* arg) {
    (void)arg;

    if (g_block_pending) {
        g_block_pending = false;
        paf::common::MainThreadCallList::Unregister(impose_task, NULL);
    }
    if (VitawarmImpose::active() != NULL) {
        VitawarmImpose::active()->remove();
    }
    /* ScePaf may delete widgets some frames later. Each remaining listener still needs this module. */
    if (VitawarmImpose::live_listeners() != 0) {
        return;
    }

    const int result = release_hooks();
    paf::common::MainThreadCallList::Unregister(stop_task, NULL);
    __atomic_store_n(&g_stop_state, result, __ATOMIC_RELEASE);
}

/** False if anything in this module may still be called. */
bool stop_menu() {
    const int state = stop_state();

    if (state == STOP_NONE || state == STOP_FAILED) {
        __atomic_store_n(&g_stop_state, STOP_RUNNING, __ATOMIC_RELEASE);
        if (!g_startup_entered) {
            /* SceShell has not reached the first hook, so there is no menu to remove. */
            __atomic_store_n(&g_stop_state, release_hooks(), __ATOMIC_RELEASE);
        } else {
            paf::common::MainThreadCallList::Register(stop_task, NULL);
        }
    }
    for (int i = 0; i < STOP_POLL_COUNT && stop_state() == STOP_RUNNING; i++) {
        sceKernelDelayThread(STOP_POLL_US);
    }
    if (stop_state() != STOP_DONE) {
        return false;
    }
    sceKernelDelayThread(STOP_GRACE_US);
    g_plugin = NULL;
    g_impose_root = NULL;
    return true;
}

}  // namespace

extern "C" {

int module_start(SceSize args, const void* argp) {
    (void)args;
    (void)argp;

    vitawarm_log_start();
    g_hook_id[HOOK_AVCONFIG] = taiHookFunctionImport(&g_hook_ref[HOOK_AVCONFIG],
                                                     "SceShell",
                                                     SCE_SHELL_AVCONFIG_LIBRARY,
                                                     SCE_SHELL_AVCONFIG_FUNCTION,
                                                     (const void*)sce_avconfig_register_callback_patched);

    return SCE_KERNEL_START_SUCCESS;
}

int _start(SceSize args, const void* argp) __attribute__((weak, alias("module_start")));

/** Fails, and stays loaded, when unloading could leave SceShell calling freed code. Can be called again. */
int module_stop(SceSize args, const void* argp) {
    (void)args;
    (void)argp;

    if (!stop_menu() || !vitawarm_log_stop()) {
        return SCE_KERNEL_STOP_FAIL;
    }
    return SCE_KERNEL_STOP_SUCCESS;
}

}  // extern "C"
