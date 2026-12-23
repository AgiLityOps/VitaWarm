#include <paf.h>
#include <psp2/kernel/modulemgr.h>
#include <stddef.h>
#include <stdint.h>
#include <taihen.h>

#include "vitawarm_impose.h"

/** SceShell import NIDs used by Caffeine and PSVshellPlus on FW 3.65. */
#define SCE_SHELL_AVCONFIG_LIBRARY 0x79E0F03FU
#define SCE_SHELL_AVCONFIG_FUNCTION 0xFB5E3E74U
#define SCE_SHELL_WIRED_ETHERNET_LIBRARY 0x3D643CE8U
#define SCE_SHELL_WIRED_ETHERNET_FUNCTION 0xB7CFFF5CU

/** Offset in power_manage_plugin interface 1 holding the impose root accessor. */
#define POWER_ROOT_IMPOSE_ROOT_OFFSET 0x54U

/** Max frames to wait for the Quick Menu box after the open hook fires. */
#define IMPOSE_RETRY_FRAMES 120U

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

tai_hook_ref_t g_hook_ref[2];
SceUID g_hook_id[2] = {-1, -1};

paf::Plugin* g_plugin = NULL;
paf::ui::Widget* g_impose_root = NULL;
bool g_startup_done = false;
bool g_block_pending = false;
uint32_t g_impose_frames = 0;

void on_plugin_started(paf::Plugin* plugin) { g_plugin = plugin; }

bool load_ui() {
    paf::Plugin::InitParam init_param;
    const uint32_t rco_size = (uint32_t)(vitawarm_rco_end - vitawarm_rco_start);

    if (rco_size == 0) {
        return false;
    }

    init_param.name = "vitawarm_ui";
    init_param.caller_name = "__main__";
    init_param.resource_data = const_cast<uint8_t*>(vitawarm_rco_start);
    init_param.resource_data_size = rco_size;
    init_param.start_func = on_plugin_started;

    paf::Plugin::LoadSync(init_param);
    if (g_plugin == NULL) {
        return false;
    }

    paf::Plugin* power_manage = paf::Plugin::Find("power_manage_plugin");
    if (power_manage == NULL) {
        return false;
    }

    void* power_root = power_manage->GetInterface(1);
    if (power_root == NULL) {
        return false;
    }

    const GetImposeRootFn get_impose_root = *reinterpret_cast<const GetImposeRootFn*>(
        reinterpret_cast<uintptr_t>(power_root) + POWER_ROOT_IMPOSE_ROOT_OFFSET);
    if (get_impose_root == NULL) {
        return false;
    }

    g_impose_root = get_impose_root();
    return g_impose_root != NULL;
}

void impose_task(void* arg) {
    (void)arg;

    if (++g_impose_frames > IMPOSE_RETRY_FRAMES) {
        g_block_pending = false;
        paf::common::MainThreadCallList::Unregister(impose_task, NULL);
        return;
    }

    if (g_plugin == NULL || g_impose_root == NULL) {
        g_block_pending = false;
        paf::common::MainThreadCallList::Unregister(impose_task, NULL);
        return;
    }

    paf::ui::Widget* box = g_impose_root->FindChild(paf::IDParam(kVitawarmQuickMenuBoxId));
    if (box == NULL) {
        return;
    }

    if (box->FindChild(paf::IDParam(kVitawarmIdRow)) != NULL) {
        g_block_pending = false;
        paf::common::MainThreadCallList::Unregister(impose_task, NULL);
        return;
    }

    VitawarmImpose* impose = new VitawarmImpose(g_plugin, g_impose_root, box);
    if (impose->failed()) {
        delete impose;
    }

    g_block_pending = false;
    paf::common::MainThreadCallList::Unregister(impose_task, NULL);
}

bool paf_system_supports_wired_ethernet_patched() {
    if (!g_block_pending && g_impose_root != NULL) {
        g_block_pending = true;
        g_impose_frames = 0;
        paf::common::MainThreadCallList::Register(impose_task, NULL);
    }
    return VITAWARM_TAI_CONTINUE(paf_system_supports_wired_ethernet_patched, g_hook_ref[1]);
}

int sce_avconfig_register_callback_patched(SceUID cbid, int a2) {
    if (!g_startup_done) {
        g_startup_done = true;
        if (load_ui()) {
            g_hook_id[1] = taiHookFunctionImport(&g_hook_ref[1],
                                                 "SceShell",
                                                 SCE_SHELL_WIRED_ETHERNET_LIBRARY,
                                                 SCE_SHELL_WIRED_ETHERNET_FUNCTION,
                                                 (const void*)paf_system_supports_wired_ethernet_patched);
        }
    }

    const int orig_ret = VITAWARM_TAI_CONTINUE(sce_avconfig_register_callback_patched, g_hook_ref[0], cbid, a2);

    if (g_hook_id[0] >= 0) {
        taiHookRelease(g_hook_id[0], g_hook_ref[0]);
        g_hook_id[0] = -1;
    }

    return orig_ret;
}

}  // namespace

extern "C" {

int module_start(SceSize args, const void* argp) {
    (void)args;
    (void)argp;

    g_hook_id[0] = taiHookFunctionImport(&g_hook_ref[0],
                                         "SceShell",
                                         SCE_SHELL_AVCONFIG_LIBRARY,
                                         SCE_SHELL_AVCONFIG_FUNCTION,
                                         (const void*)sce_avconfig_register_callback_patched);

    return SCE_KERNEL_START_SUCCESS;
}

int _start(SceSize args, const void* argp) __attribute__((weak, alias("module_start")));

int module_stop(SceSize args, const void* argp) {
    (void)args;
    (void)argp;

    if (g_block_pending) {
        paf::common::MainThreadCallList::Unregister(impose_task, NULL);
        g_block_pending = false;
    }

    if (g_hook_id[0] >= 0) {
        taiHookRelease(g_hook_id[0], g_hook_ref[0]);
        g_hook_id[0] = -1;
    }
    if (g_hook_id[1] >= 0) {
        taiHookRelease(g_hook_id[1], g_hook_ref[1]);
        g_hook_id[1] = -1;
    }

    return SCE_KERNEL_STOP_SUCCESS;
}

}  // extern "C"
