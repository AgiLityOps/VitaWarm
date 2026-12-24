/*
 * Host tests for the menu plugin. They compile the real menu source files against menu_shim.h.
 * Each test runs in its own process, so every one starts with a freshly loaded plugin.
 */
#include "menu_shim.h"

#include <sys/wait.h>

#include "main.cpp"
#include "vitawarm_impose.cpp"
#include "vitawarm_log.cpp"

/* The linker script order of the real file: start, data, end. */
__asm__(".section .rodata\n.balign 16\n.global vitawarm_rco_start\n.global vitawarm_rco_end\n"
        "vitawarm_rco_start:\n.fill 64,1,0x5A\nvitawarm_rco_end:\n.text\n");

static int t_failed;
#define CHECK(cond) do { if (!(cond)) { t_failed = 1; printf("       line %d: %s\n", __LINE__, #cond); } } while (0)

static const uint32_t kBox = 0x0EE0C8AFu, kSep = 0x7AC075F7u;
using paf::ui::Widget;

/* ---- PSVshellPlus, reduced to its hook and Quick Menu code ---- */
static tai_hook_ref_t p_ref[2];
static SceUID p_id[2];
static bool p_open;
static int p_starts, p_calls;
static void psvs_task(void *) {
    Widget *box = paf::m_root->FindChild(kBox);
    if (!box) return;
    new Widget(box, kSep);
    new Widget(new Widget(box, "psvs_header"), "psvs_group_impose_title");
    new Widget(box, kSep);
    new Widget(box, "psvs_body");
    p_open = false;
    paf::common::MainThreadCallList::Unregister(psvs_task, NULL);
}
static bool psvs_ethernet() {
    p_calls++;
    if (!p_open) { p_open = true; paf::common::MainThreadCallList::Register(psvs_task, NULL); }
    return VITAWARM_TAI_CONTINUE(psvs_ethernet, p_ref[1]);
}
static int psvs_avconfig(SceUID a, int b) {
    p_starts++;
    p_id[1] = taiHookFunctionImport(&p_ref[1], "SceShell", 0x3D643CE8, 0xB7CFFF5C, (const void *)psvs_ethernet);
    taiHookRelease(p_id[0], p_ref[0]);
    return VITAWARM_TAI_CONTINUE(psvs_avconfig, p_ref[0], a, b);
}
static void psvs_start() { p_id[0] = taiHookFunctionImport(&p_ref[0], "SceShell", 0x79E0F03F, 0xFB5E3E74, (const void *)psvs_avconfig); }

/* ---- helpers ---- */
static Widget *menu_box() { return paf::m_root->FindChild(kBox); }
static void open_box() { (new Widget(new Widget(paf::m_root, kBox), "sony_row")); }
static void open_menu() { CHECK(call_ethernet()); frame(); open_box(); frames(2); }
static void close_box() {
    Widget *b = menu_box();
    auto &k = paf::m_root->kids;
    for (size_t i = 0; i < k.size(); i++) if (k[i] == b) k.erase(k.begin() + i);
    delete b;
}
static void close_menu() { close_box(); frame(); }
static Widget *find(const char *n) { return menu_box() ? menu_box()->FindChild(n) : NULL; }
static int count(const char *n) { int c = 0; for (Widget *k : menu_box()->kids) c += k->name.id == paf::IDParam(n).id; return c; }
static void tap(const char *n) { Widget *w = find(n); for (auto &l : w->listeners) l.second->Do(l.first, w, NULL); }
static void boot() { CHECK(module_start(0, NULL) == SCE_KERNEL_START_SUCCESS); CHECK(call_avconfig() == 0x1234); }
static void settle() { usleep(30000); }
static bool wait_log(const char *s) { for (int i = 0; i < 2000 && log_text().find(s) == std::string::npos; i++) usleep(500); return log_text().find(s) != std::string::npos; }
static int occurrences(const std::string &t, const char *s) { int c = 0; for (size_t p = 0; (p = t.find(s, p)) != std::string::npos; p++) c++; return c; }

/* module_stop from another thread while SceShell keeps drawing frames. */
static int s_result, s_done;
static void *stop_main(void *) { s_result = module_stop(0, NULL); __atomic_store_n(&s_done, 1, __ATOMIC_RELEASE); return NULL; }
static int stop_plugin() {
    pthread_t t;
    s_done = 0;
    pthread_create(&t, NULL, stop_main, NULL);
    while (!__atomic_load_n(&s_done, __ATOMIC_ACQUIRE)) { frame(); usleep(300); }
    pthread_join(t, NULL);
    return s_result;
}
/* True if SceShell can still call into the plugin. */
static bool still_referenced() {
    using namespace paf::common::MainThreadCallList;
    bool r = reaches(0, (void *)sce_avconfig_register_callback_patched) || reaches(0, (void *)avconfig_probe) ||
             reaches(1, (void *)paf_system_supports_wired_ethernet_patched) || reaches(1, (void *)ethernet_probe);
    for (auto &c : m_calls) r = r || c.first == impose_task || c.first == stop_task || c.first == VitawarmImpose::update;
    return r || VitawarmImpose::live_listeners() != 0;
}
#define STOPPED_CLEANLY() do { \
    CHECK(!still_referenced()); CHECK(VitawarmImpose::active() == NULL); CHECK(g_plugin == NULL); CHECK(g_impose_root == NULL); \
    CHECK(m_threads == 0 && m_semas == 0 && m_open_files == 0); \
    CHECK(g_hook_id[0] < 0 && g_hook_id[1] < 0 && g_probe_id[0] < 0 && g_probe_id[1] < 0); } while (0)

/* ---- startup ---- */
static void startup_ok() {
    m_dir = 1;
    boot();
    CHECK(g_startup_done && m_loads == 1);
    CHECK(m_chain[0].head == NULL); /* one-time hook released */
    CHECK(m_chain[1].head != NULL && find("vitawarm_row") == NULL);
    open_menu();
    CHECK(count("vitawarm_row") == 1 && count("vitawarm_kelvin_row") == 1);
    CHECK(find("vitawarm_title")->text == L"VitaWarm" && find("vitawarm_kelvin_value")->text == L"2700K");
    CHECK(VitawarmImpose::live_listeners() == 3);
    CHECK(!g_block_pending);
    CHECK(wait_log("STARTUP ok\nROW") || wait_log("ROW ok 0x00000003\n"));
    CHECK(m_path == "ux0:data/VitaWarm/vitawarm_menu_v1_5_4.txt");
}
static void startup_plugin_fails_then_arrives() {
    m_dir = 1; m_load_mode = 1;
    boot();
    CHECK(!g_startup_done);
    for (int i = 0; i < 3; i++) { open_menu(); CHECK(find("vitawarm_row") == NULL && !g_block_pending && !g_startup_done); close_menu(); }
    CHECK(m_loads == 1); /* never loaded twice */
    CHECK(wait_log("STARTUP fail vitawarm_ui\n")); settle();
    CHECK(occurrences(log_text(), "STARTUP") == 1); /* logged once, not on every opening */
    static paf::Plugin late;
    on_plugin_started(&late);
    open_menu();
    CHECK(g_startup_done && count("vitawarm_row") == 1 && m_loads == 1);
    CHECK(wait_log("STARTUP ok\n"));
}
static void startup_root_missing_then_ready() {
    m_dir = 1; m_no_power = 1;
    boot();
    CHECK(!g_startup_done);
    open_menu();
    CHECK(find("vitawarm_row") == NULL && !g_startup_done);
    close_menu();
    m_no_power = 0; m_no_root = 1;
    open_menu();
    CHECK(find("vitawarm_row") == NULL && !g_startup_done);
    close_menu();
    m_no_root = 0;
    open_menu();
    CHECK(g_startup_done && count("vitawarm_row") == 1 && VitawarmImpose::live_listeners() == 3 && m_loads == 1);
    CHECK(wait_log("STARTUP ok\n"));
    CHECK(occurrences(log_text(), "STARTUP fail impose_root") == 1);
}
static void startup_no_memory() {
    m_malloc_fail = 1;
    boot();
    CHECK(m_loads == 0 && !g_startup_done);
    open_menu();
    CHECK(find("vitawarm_row") == NULL);
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
}
static void startup_hook_fails() {
    m_dir = 1; m_hook_fail_at = 1;
    boot();
    CHECK(m_chain[1].head == NULL && m_chain[0].head == NULL);
    CHECK(wait_log("STARTUP fail hook 0xFFFFFFFB\n"));
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    STOPPED_CLEANLY();
}
static void startup_first_hook_fails() {
    m_hook_fail_at = 0;
    CHECK(module_start(0, NULL) == SCE_KERNEL_START_SUCCESS);
    CHECK(call_avconfig() == 0x1234 && m_loads == 0);
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    STOPPED_CLEANLY();
}
static void startup_runs_once() {
    m_release_fail = 1; /* the one-time hook could not be released, so SceShell can call it again */
    boot();
    CHECK(g_hook_id[0] >= 0);
    CHECK(call_avconfig() == 0x1234);
    CHECK(m_loads == 1 && g_hook_id[0] == -1);
    int hooks = 0;
    for (Hook *h = m_chain[1].head; h; h = h->next) hooks++;
    CHECK(hooks == 1);
}
static void rco_is_copied() {
    boot();
    const paf::Plugin::InitParam &p = g_plugin->init;
    CHECK(p.resource_data_size == 64 && memcmp(p.resource_data, vitawarm_rco_start, 64) == 0);
    CHECK(p.resource_data != vitawarm_rco_start && ((uintptr_t)p.resource_data & 15) == 0);
}

/* ---- rows ---- */
static void partial_template() {
    static const char *const parts[] = {"all", "vitawarm_row", "vitawarm_kelvin_row", "vitawarm_title", "vitawarm_toggle",
                                        "vitawarm_temp_label", "vitawarm_kelvin_value", "vitawarm_kelvin_down", "vitawarm_kelvin_up"};
    int blocks[9], n = 0;
    m_dir = 1;
    boot();
    open_box();
    for (const char *part : parts) {
        m_omit = part;
        CHECK(call_ethernet());
        frame();
        CHECK(menu_box()->kids.size() == 1); /* only Sony's row, no leftovers */
        CHECK(VitawarmImpose::active() == NULL && VitawarmImpose::live_listeners() == 0 && !g_block_pending);
        frames(5);
        settle();
        blocks[n++] = __atomic_load_n(&m_blocks, __ATOMIC_RELAXED);
    }
    CHECK(blocks[8] == blocks[4]); /* no memory left behind either */
    CHECK(wait_log("ROW fail template 0xFFFFFFFF\n") && wait_log("ROW fail template 0x00000000\n"));
    m_omit = "";
    CHECK(call_ethernet());
    frame();
    CHECK(count("vitawarm_row") == 1 && VitawarmImpose::live_listeners() == 3); /* works again */
}
static void separators_unavailable() {
    m_create_widget_fail = 1;
    boot();
    open_menu();
    CHECK(count("vitawarm_row") == 1 && menu_box()->kids.size() == 3);
}
static void reopen_and_repeat() {
    boot();
    open_menu();
    VitawarmImpose *first = VitawarmImpose::active();
    for (int i = 0; i < 5; i++) { call_ethernet(); frames(2); }
    CHECK(count("vitawarm_row") == 1 && VitawarmImpose::active() == first);
    for (int i = 0; i < 20; i++) { close_menu(); CHECK(VitawarmImpose::active() == NULL && VitawarmImpose::live_listeners() == 0); open_menu(); }
    CHECK(count("vitawarm_row") == 1 && VitawarmImpose::live_listeners() == 3);
    /* Closed and opened again between two frames. */
    call_ethernet();
    Widget *hold = menu_box();
    open_box();
    std::swap(paf::m_root->kids[0], paf::m_root->kids[1]);
    paf::m_root->kids.pop_back();
    delete hold;
    int updates = 0;
    frame();
    for (auto &c : paf::common::MainThreadCallList::m_calls) updates += c.first == VitawarmImpose::update;
    frame();
    CHECK(updates <= 1 && VitawarmImpose::active() != NULL && VitawarmImpose::active()->box() == menu_box());
    CHECK(count("vitawarm_row") == 1 && VitawarmImpose::live_listeners() == 3);
}
static void box_replaced_before_update() {
    boot();
    open_menu();
    paf::common::MainThreadCallList::Unregister(VitawarmImpose::update, VitawarmImpose::active());
    Widget *old = menu_box();
    paf::m_root->kids.clear();
    open_box();
    delete old;
    call_ethernet();
    frame();
    CHECK(VitawarmImpose::active() != NULL && VitawarmImpose::active()->box() == menu_box() && count("vitawarm_row") == 1);
    /* The same replacement again, now with the old object still registered. */
    old = menu_box();
    paf::m_root->kids.clear();
    open_box();
    delete old;
    CHECK(impose_step());
    int updates = 0;
    for (auto &c : paf::common::MainThreadCallList::m_calls) updates += c.first == VitawarmImpose::update;
    CHECK(updates == 1 && VitawarmImpose::active() != NULL && count("vitawarm_row") == 1);
}
static void open_times_out() {
    boot();
    call_ethernet();
    CHECK(g_block_pending);
    frames(125);
    CHECK(!g_block_pending && paf::common::MainThreadCallList::m_calls.empty());
    open_menu();
    CHECK(count("vitawarm_row") == 1);
}
static void buttons() {
    boot();
    open_menu();
    tap("vitawarm_toggle");
    CHECK(m_enabled == 1 && static_cast<paf::ui::CheckBox *>(find("vitawarm_toggle"))->checked);
    tap("vitawarm_toggle");
    CHECK(m_enabled == 0 && !static_cast<paf::ui::CheckBox *>(find("vitawarm_toggle"))->checked);
    for (int i = 0; i < 40; i++) tap("vitawarm_kelvin_up");
    CHECK(m_kelvin == 6300 && !find("vitawarm_kelvin_up")->enabled);
    int steps = 0;
    while (m_kelvin != 0 && steps < 40) { tap("vitawarm_kelvin_down"); steps++; }
    CHECK(steps == 25 && find("vitawarm_kelvin_value")->text == L"Red Light" && !find("vitawarm_kelvin_down")->enabled);
    tap("vitawarm_kelvin_up");
    CHECK(m_kelvin == 1500 && find("vitawarm_kelvin_down")->enabled);
}
static void stale_tap_ignored() {
    boot();
    open_menu();
    VitawarmImpose *old = VitawarmImpose::active();
    Widget *down = find("vitawarm_kelvin_down");
    old->remove();
    const int sets = m_sets;
    VitawarmImpose::on_toggle(0, NULL, NULL, old);
    VitawarmImpose::on_kelvin(0, down, NULL, old);
    CHECK(m_sets == sets);
    CHECK(menu_box()->kids.size() == 1);
    frames(5);
}

/* ---- both config.txt orders ---- */
static std::vector<uint32_t> layout(bool vitawarm_first) {
    if (vitawarm_first) { module_start(0, NULL); psvs_start(); } else { psvs_start(); module_start(0, NULL); }
    CHECK(call_avconfig() == 0x1234);
    CHECK(p_starts == 1 && g_startup_done);
    open_menu();
    std::vector<uint32_t> out;
    for (Widget *k : menu_box()->kids) out.push_back(k->name.id);
    return out;
}
/*
 * Host mock result: VitaWarm is above PSVshellPlus in both orders. Only its own thin separator
 * moves: it is above the VitaWarm row when VitaWarm is added first, and between its two rows when
 * it is added second. v1.5 has the same difference.
 * The real PS Vita 2000 Slim behaves differently: VitaWarmMenu above PSVshellPlus in
 * ur0:tai/config.txt puts VitaWarm above it in the Quick Menu, and VitaWarmMenu below PSVshellPlus
 * puts VitaWarm below it. The checks below describe the host mock only, not the console.
 */
static std::vector<uint32_t> expected_layout(bool vitawarm_first) {
    using paf::IDParam;
    const uint32_t row = IDParam("vitawarm_row").id;
    return {IDParam("sony_row").id, vitawarm_first ? kSep : row, vitawarm_first ? row : kSep, IDParam("vitawarm_kelvin_row").id,
            kSep, IDParam("psvs_header").id, kSep, IDParam("psvs_body").id};
}
static void order_vitawarm_first() { CHECK(layout(true) == expected_layout(true)); close_menu(); open_menu(); CHECK(count("vitawarm_row") == 1); }
static void order_psvshell_first() { CHECK(layout(false) == expected_layout(false)); close_menu(); open_menu(); CHECK(count("vitawarm_row") == 1); }

/* ---- unload ---- */
static void stop_menu_open() {
    m_dir = 1; m_destroy_frames = 10;
    boot();
    open_menu();
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    STOPPED_CLEANLY();
    CHECK(menu_box()->kids.size() == 1 && call_ethernet());
    CHECK(m_blocks > 0);
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS); /* harmless twice */
}
static void stop_menu_closed() {
    boot(); open_menu(); close_menu();
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    STOPPED_CLEANLY();
}
static void stop_box_gone_before_update() {
    boot(); open_menu(); close_box(); /* update has not run yet; the widgets are already deleted */
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    STOPPED_CLEANLY();
}
static void remove_after_box_gone() {
    boot(); open_menu(); close_box();
    VitawarmImpose::active()->remove();
    CHECK(paf::ui::m_dying.empty() && VitawarmImpose::active() == NULL); /* deleted widgets are not touched */
}
static void stop_while_opening() {
    boot();
    call_ethernet();
    CHECK(g_block_pending);
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    STOPPED_CLEANLY();
    open_box(); frames(3);
    CHECK(menu_box()->kids.size() == 1);
}
static void stop_before_startup() {
    module_start(0, NULL);
    CHECK(module_stop(0, NULL) == SCE_KERNEL_STOP_SUCCESS); /* works although no frame is drawn */
    STOPPED_CLEANLY();
    CHECK(call_avconfig() == 0x1234 && m_loads == 0);
}
static void stop_listener_left() {
    m_keep_listeners = 1;
    boot(); open_menu();
    Widget *row = find("vitawarm_row"), *krow = find("vitawarm_kelvin_row");
    std::vector<paf::ui::EventListener *> kept;
    for (Widget *w : {row->FindChild("vitawarm_toggle"), krow->FindChild("vitawarm_kelvin_down"), krow->FindChild("vitawarm_kelvin_up")})
        for (auto &l : w->listeners) kept.push_back(l.second);
    CHECK(kept.size() == 3);
    CHECK(stop_plugin() == SCE_KERNEL_STOP_FAIL);
    CHECK(g_hook_id[1] >= 0 && g_stop_state == STOP_RUNNING);
    call_ethernet(); frames(3);
    CHECK(find("vitawarm_row") == NULL && !g_block_pending); /* no new rows during a stop */
    for (auto *l : kept) delete l;
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    STOPPED_CLEANLY();
}
static void stop_with_psvshell_second() {
    layout(true);
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    STOPPED_CLEANLY();
    CHECK(menu_box()->kids.size() == 5); /* Sony's row and PSVshellPlus stay */
    const int calls = p_calls;
    CHECK(call_ethernet() && p_calls == calls + 1);
}
static void stop_with_psvshell_first() {
    layout(false);
    CHECK(stop_plugin() == SCE_KERNEL_STOP_FAIL);
    CHECK(g_hook_chained[1] && g_hook_id[1] >= 0 && VitawarmImpose::active() == NULL && menu_box()->kids.size() == 5);
    const int calls = p_calls, hooks = m_hook_calls;
    CHECK(call_ethernet() && p_calls == calls + 1);
    frames(3);
    CHECK(find("vitawarm_row") == NULL); /* the rows stay away; calls only pass through */
    CHECK(stop_plugin() == SCE_KERNEL_STOP_FAIL && m_hook_calls == hooks);
}
static void stop_release_fails(int nth) {
    boot(); open_menu();
    m_release_fail = nth;
    CHECK(stop_plugin() == SCE_KERNEL_STOP_FAIL);
    CHECK(g_hook_id[1] >= 0 || g_probe_id[1] >= 0);
    CHECK(call_ethernet());
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    STOPPED_CLEANLY();
}
static void stop_release_fails_hook() { stop_release_fails(1); }
static void stop_release_fails_probe() { stop_release_fails(2); }
static void stop_probe_fails() {
    boot(); open_menu();
    m_hook_fail_at = m_hook_calls;
    CHECK(stop_plugin() == SCE_KERNEL_STOP_FAIL && g_hook_id[1] >= 0);
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    STOPPED_CLEANLY();
}
static void stop_avconfig_release_fails() {
    module_start(0, NULL);
    m_release_fail = 1;
    CHECK(stop_plugin() == SCE_KERNEL_STOP_FAIL && g_hook_id[0] >= 0);
    CHECK(call_avconfig() == 0x1234 && m_loads == 0);
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    STOPPED_CLEANLY();
}
static void stop_thread_wait_fails() {
    m_dir = 1;
    boot();
    m_wait_end_fail = 1;
    CHECK(stop_plugin() == SCE_KERNEL_STOP_FAIL && g_thread >= 0 && g_sema >= 0 && m_threads == 1);
    m_wait_end_fail = 0; m_delete_thread_fail = 1;
    CHECK(stop_plugin() == SCE_KERNEL_STOP_FAIL && g_thread >= 0);
    m_delete_thread_fail = 0;
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    STOPPED_CLEANLY();
}
static void stop_called_on_main_thread() {
    boot(); open_menu();
    CHECK(module_stop(0, NULL) == SCE_KERNEL_STOP_FAIL); /* cannot wait for itself */
    frames(10);
    CHECK(module_stop(0, NULL) == SCE_KERNEL_STOP_SUCCESS);
    STOPPED_CLEANLY();
}

/* ---- log ---- */
static void log_no_folder() {
    boot(); open_menu();
    for (int i = 0; i < 5; i++) tap("vitawarm_toggle");
    for (int i = 0; i < 4000 && __atomic_load_n(&g_state, __ATOMIC_ACQUIRE) != LOG_OFF; i++) usleep(1000);
    CHECK(g_state == LOG_OFF);
    settle();
    CHECK(m_stats == 30 && m_opens == 0);
    const unsigned head = g_head;
    tap("vitawarm_toggle");
    CHECK(g_head == head && m_stats == 30); /* nothing queued or checked any more */
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    CHECK(m_threads == 0 && m_semas == 0);
}
static void log_folder_late() {
    boot();
    usleep(120000);
    pthread_mutex_lock(&m_io); m_dir = 1; pthread_mutex_unlock(&m_io);
    CHECK(wait_log("STARTUP ok\n"));
}
static void log_tap_lines() {
    m_dir = 1;
    boot(); open_menu();
    CHECK(wait_log("ROW ok 0x00000003\n"));
    settle();
    const size_t before = log_text().size();
    tap("vitawarm_toggle");
    CHECK(wait_log("SET 0x00000000\nGET 0x00000001\n"));
    settle();
    CHECK(log_text().substr(before) == "GET 0x00000000\nSET 0x00000000\nGET 0x00000001\n");
    tap("vitawarm_kelvin_up");
    CHECK(wait_log("SETK 0x00000000\nKELVIN 0x00000B54\n"));
}
static void log_ring_full() {
    m_dir = 1;
    boot();
    CHECK(wait_log("STARTUP ok\n"));
    settle();
    __atomic_store_n(&m_block_open, 1, __ATOMIC_RELEASE); /* storage stalls */
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (int i = 0; i < 1000; i++) vitawarm_log_value("N", i);
    clock_gettime(CLOCK_MONOTONIC, &b);
    CHECK((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000 < 500); /* the caller never waits */
    CHECK(g_head - g_tail == kSlots);
    __atomic_store_n(&m_block_open, 0, __ATOMIC_RELEASE);
    CHECK(wait_log("LOG_DROP\n"));
    const std::string t = log_text();
    CHECK(occurrences(t, "N 0x") == 32 && occurrences(t, "LOG_DROP") == 1);
    CHECK(t.find("N 0x0000001F\nLOG_DROP\n") != std::string::npos); /* the oldest 32, in order, unmixed */
    vitawarm_log_line("AFTER\n");
    CHECK(wait_log("AFTER\n"));
}
static void log_order_kept() {
    std::string want = "STARTUP ok\n";
    m_dir = 1;
    boot();
    CHECK(wait_log("STARTUP ok\n"));
    for (int i = 0; i < 600; i++) {
        char s[32];
        while (__atomic_load_n(&g_head, __ATOMIC_ACQUIRE) - __atomic_load_n(&g_tail, __ATOMIC_ACQUIRE) >= kSlots) usleep(50);
        vitawarm_log_value("Q", i);
        snprintf(s, sizeof(s), "Q 0x%08X\n", (unsigned)i);
        want += s;
    }
    CHECK(wait_log("Q 0x00000257\n"));
    CHECK(log_text() == want);
}
static void log_cap() {
    m_dir = 1;
    boot();
    for (int i = 0; i < 6000 && __atomic_load_n(&g_state, __ATOMIC_ACQUIRE) != LOG_OFF; i++) { vitawarm_log_value("FILL", i); usleep(100); }
    CHECK(g_state == LOG_OFF);
    settle();
    const std::string t = log_text();
    CHECK(t.size() <= 16384 && t.size() > 16384 - 64);
    CHECK(occurrences(t, "LOG_CAP\n") == 1 && t.compare(t.size() - 8, 8, "LOG_CAP\n") == 0);
    vitawarm_log_line("MORE\n");
    settle();
    CHECK(log_text() == t && m_open_files == 0);
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
}
static void log_line_limits() {
    char line[80];
    m_dir = 1;
    boot();
    CHECK(wait_log("STARTUP ok\n"));
    settle();
    const size_t before = log_text().size();
    memset(line, 'x', sizeof(line)); line[48] = 0;
    vitawarm_log_line(line);
    settle();
    CHECK(log_text().size() == before + 48);
    line[48] = 'x'; line[49] = 0;
    vitawarm_log_line(line); /* one too long: dropped, not cut or overrun */
    vitawarm_log_line(NULL);
    vitawarm_log_line("");
    vitawarm_log_value(NULL, 1);
    vitawarm_log_value(line, 1);
    settle();
    CHECK(log_text().size() == before + 48);
    vitawarm_log_line("END\n");
    CHECK(wait_log("END\n"));
}
static void log_open_fails() {
    m_dir = 1; m_open_fail = 1;
    boot(); open_menu();
    for (int i = 0; i < 100; i++) tap("vitawarm_toggle");
    settle();
    CHECK(log_text().empty() && count("vitawarm_row") == 1);
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    CHECK(m_opens > 0 && m_open_files == 0);
}
static void log_cannot_start(int *flag) {
    m_dir = 1; *flag = 1;
    boot(); open_menu();
    tap("vitawarm_toggle");
    CHECK(m_enabled == 1 && m_threads == 0 && m_semas == 0 && g_state == LOG_OFF);
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    STOPPED_CLEANLY();
}
static void log_no_sema() { log_cannot_start(&m_sema_fail); }
static void log_no_thread() { log_cannot_start(&m_thread_fail); }
static void log_no_thread_start() { log_cannot_start(&m_start_fail); }
static void log_flushed_on_stop() {
    m_dir = 1;
    boot(); open_menu();
    CHECK(wait_log("ROW ok"));
    for (int i = 0; i < 5; i++) tap("vitawarm_toggle");
    CHECK(stop_plugin() == SCE_KERNEL_STOP_SUCCESS);
    CHECK(occurrences(log_text(), "\nSET ") == 5);
}

struct Test { const char *name; void (*fn)(); };
#define T(fn, text) {text, fn}
static const Test k_tests[] = {
    T(startup_ok, "startup: one load, one row pair, one-time hook released"),
    T(startup_plugin_fails_then_arrives, "startup: failed UI load is not marked done, logged once, never loaded twice"),
    T(startup_root_missing_then_ready, "startup: missing Quick Menu root is checked again at the next opening"),
    T(startup_no_memory, "startup: no memory for the resource copy"),
    T(startup_hook_fails, "startup: Quick Menu hook fails and is logged"),
    T(startup_first_hook_fails, "startup: one-time hook fails"),
    T(startup_runs_once, "startup: a second one-time call does not load or hook again"),
    T(rco_is_copied, "startup: ScePaf gets an aligned copy of the resource, not module memory"),
    T(partial_template, "rows: any missing template part leaves nothing behind, and the next opening works"),
    T(separators_unavailable, "rows: still built when separators cannot be created"),
    T(reopen_and_repeat, "rows: 20 reopenings and repeated calls never duplicate or leak"),
    T(box_replaced_before_update, "rows: a replaced Quick Menu gets new rows"),
    T(open_times_out, "rows: waiting for the Quick Menu stops after 120 frames"),
    T(buttons, "rows: checkbox and all 26 color settings"),
    T(stale_tap_ignored, "rows: a tap on removed rows does nothing"),
    T(order_vitawarm_first, "order: VitaWarmMenu before PSVshellPlus puts VitaWarm above it"),
    T(order_psvshell_first, "order: PSVshellPlus before VitaWarmMenu also puts VitaWarm above it"),
    T(stop_menu_open, "stop: Quick Menu open, slow widget deletion"),
    T(stop_menu_closed, "stop: Quick Menu closed"),
    T(stop_box_gone_before_update, "stop: Quick Menu closed in the same frame"),
    T(remove_after_box_gone, "stop: widgets that ScePaf already deleted are left alone"),
    T(stop_while_opening, "stop: Quick Menu opening"),
    T(stop_before_startup, "stop: before SceShell startup"),
    T(stop_listener_left, "stop: fails while ScePaf still holds a listener, then succeeds"),
    T(stop_with_psvshell_second, "stop: PSVshellPlus hooked later keeps working"),
    T(stop_with_psvshell_first, "stop: refuses when PSVshellPlus is first in the hook chain"),
    T(stop_release_fails_hook, "stop: failed hook release keeps the handle, then succeeds"),
    T(stop_release_fails_probe, "stop: failed second hook release keeps the handle, then succeeds"),
    T(stop_probe_fails, "stop: failed position check keeps the hook, then succeeds"),
    T(stop_avconfig_release_fails, "stop: failed one-time hook release keeps the handle, then succeeds"),
    T(stop_thread_wait_fails, "stop: fails until the log thread has ended and is deleted"),
    T(stop_called_on_main_thread, "stop: from the main thread fails first, then succeeds"),
    T(log_no_folder, "log: no folder means 30 checks, no file, no more work"),
    T(log_folder_late, "log: a folder that appears late is found"),
    T(log_tap_lines, "log: same tap lines as before"),
    T(log_ring_full, "log: stalled storage drops lines without blocking the caller"),
    T(log_order_kept, "log: 600 lines arrive complete and in order"),
    T(log_cap, "log: stops at 16,384 bytes"),
    T(log_line_limits, "log: line length limits"),
    T(log_open_fails, "log: file cannot be opened"),
    T(log_no_sema, "log: semaphore fails, menu still works"),
    T(log_no_thread, "log: thread creation fails, menu still works"),
    T(log_no_thread_start, "log: thread start fails, menu still works"),
    T(log_flushed_on_stop, "log: queued lines are written before a stop"),
};

int main() {
    int passed = 0, failed = 0;
    setvbuf(stdout, NULL, _IONBF, 0);
    for (const Test &t : k_tests) {
        int status = 0;
        const pid_t pid = fork();
        if (pid == 0) {
            alarm(60);
            m_ui = pthread_self();
            paf::m_root = new Widget(NULL, "root");
            t.fn();
            /* These hold for every test. */
            CHECK(m_ui_io == 0);        /* no file access or waiting on the UI thread */
            CHECK(m_wrong_thread == 0); /* no widget access from another thread */
            vitawarm_log_stop();
            exit(t_failed);
        }
        waitpid(pid, &status, 0);
        const bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
        printf("[%s] %s\n", ok ? "PASS" : "FAIL", t.name);
        ok ? passed++ : failed++;
    }
    printf("menu: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
