/*
 * Host stand-ins for the ScePaf, taiHEN, and VitaSDK parts that the menu plugin uses.
 * They record what the plugin does and can be told to fail.
 */
#pragma once
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

/* ---- kernel types ---- */
typedef int SceUID;
typedef unsigned SceSize, SceUInt;
typedef struct { int st_mode; } SceIoStat;
typedef int (*SceKernelThreadEntry)(SceSize, void *);
typedef uintptr_t tai_hook_ref_t;
struct _tai_hook_user { uintptr_t next; void *func; void *old; };
#define SCE_KERNEL_START_SUCCESS 0
#define SCE_KERNEL_STOP_SUCCESS 0
#define SCE_KERNEL_STOP_FAIL 1
#define SCE_S_ISDIR(mode) (mode)
#define SCE_O_WRONLY 1
#define SCE_O_CREAT 2
#define SCE_O_APPEND 4

/* ---- controls and records ---- */
static pthread_t m_ui;
static int m_ui_io, m_wrong_thread, m_blocks; /* violations, and live sce_paf_malloc blocks */
static int m_malloc_fail, m_load_mode, m_no_power, m_no_root, m_loads, m_create_widget_fail;
static int m_destroy_frames = 3, m_keep_listeners;
static std::string m_omit;
static bool on_ui() { return pthread_equal(pthread_self(), m_ui); }
static void ui_only() { if (!on_ui()) __atomic_add_fetch(&m_wrong_thread, 1, __ATOMIC_RELAXED); }

static inline void *sce_paf_malloc(size_t n) {
    if (m_malloc_fail && n == 64 + 15) return NULL; /* the resource copy */
    __atomic_add_fetch(&m_blocks, 1, __ATOMIC_RELAXED);
    return malloc(n);
}
static inline void sce_paf_free(void *p) {
    if (p) __atomic_sub_fetch(&m_blocks, 1, __ATOMIC_RELAXED);
    free(p);
}
static inline void *sce_paf_memcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }

/* ---- ScePaf ---- */
namespace paf {
typedef std::string string;
typedef std::wstring wstring;
struct IDParam {
    uint32_t id;
    IDParam(uint32_t v) : id(v) {}
    IDParam(const char *s) : id(2166136261u) { while (*s) id = (id ^ (uint8_t)*s++) * 16777619u; }
    uint32_t GetIDHash() const { return id; }
};
namespace math { struct v4 { v4(float, float, float, float) {} }; }

namespace ui {
class Handler;
class Event;
typedef void (*HandlerCB)(int32_t, Handler *, Event *, void *);
class EventListener {
   public:
    virtual ~EventListener() {}
    virtual int32_t Do(int32_t, Handler *, Event *) = 0;
};
class EventCBListener : public EventListener {
   public:
    EventCBListener(HandlerCB f, void *d) : m_data(d), m_func(f) {}
    virtual int32_t Do(int32_t t, Handler *s, Event *e) { m_func(t, s, e, m_data); return 0; }
   protected:
    void *m_data;
    HandlerCB m_func;
};
class Handler {
   public:
    std::vector<std::pair<int32_t, EventListener *>> listeners;
    virtual ~Handler() {
        for (auto &l : listeners) if (!m_keep_listeners) delete l.second;
    }
    int32_t AddEventListener(int32_t t, EventListener *l, bool = false) { ui_only(); listeners.push_back({t, l}); return 0; }
};
class Widget;
static std::vector<std::pair<Widget *, int>> m_dying;
class Widget : public Handler {
   public:
    IDParam name;
    Widget *parent;
    std::vector<Widget *> kids;
    std::wstring text;
    bool enabled = true, checked = false, dying = false;
    Widget(Widget *p, IDParam n) : name(n), parent(p) { if (p) p->kids.push_back(this); }
    virtual ~Widget() { for (Widget *k : kids) delete k; }
    /* Leaves the tree now and is deleted some frames later. */
    virtual void DestroyWidget() {
        ui_only();
        if (dying) abort();
        dying = true;
        for (size_t i = 0; i < parent->kids.size(); i++) if (parent->kids[i] == this) { parent->kids.erase(parent->kids.begin() + i); break; }
        m_dying.push_back({this, m_destroy_frames});
    }
    IDParam const &GetName() const { return name; }
    int32_t GetChildrenNum() { ui_only(); return (int32_t)kids.size(); }
    Widget *GetChild(int32_t i) const { ui_only(); return kids[(size_t)i]; }
    Widget *FindChild(IDParam const &id, int32_t = 0) {
        ui_only();
        for (Widget *k : kids) {
            if (k->name.id == id.id) return k;
            if (Widget *w = k->FindChild(id)) return w;
        }
        return NULL;
    }
    int32_t SetBehind(Widget *target) {
        ui_only();
        std::vector<Widget *> out;
        for (Widget *k : parent->kids) {
            if (k == target) out.push_back(this);
            if (k != this) out.push_back(k);
        }
        parent->kids = out;
        return 0;
    }
    void SetSize(math::v4 const &) { ui_only(); }
    void SetString(paf::wstring const &s) { ui_only(); text = s; }
    void SetColor(float, float, float, float) { ui_only(); }
};
class ButtonBase : public Widget {
   public:
    enum { CB_BTN_DECIDE = 0x10000008 };
    using Widget::Widget;
    void Enable(bool) { enabled = true; }
    void Disable(bool) { enabled = false; }
};
class CheckBox : public ButtonBase {
   public:
    using ButtonBase::ButtonBase;
    void SetCheck(bool v) { checked = v; }
    bool IsChecked() { return checked; }
};
}  // namespace ui

static ui::Widget *m_root;
static ui::Widget *m_get_root() { return m_no_root ? NULL : m_root; }
static unsigned char m_power[0x80];

class Plugin {
   public:
    struct TemplateOpenParam {};
    struct InitParam {
        string name, caller_name;
        uint8_t *resource_data = NULL;
        uint32_t resource_data_size = 0;
        void (*start_func)(Plugin *) = NULL;
    };
    InitParam init;
    static Plugin *slot(const char *n) {
        static Plugin power, impose;
        return strcmp(n, "power_manage_plugin") == 0 ? (m_no_power ? NULL : &power) : strcmp(n, "impose_plugin") == 0 ? &impose : NULL;
    }
    static Plugin *Find(const char *n) { ui_only(); return slot(n); }
    static void LoadSync(InitParam const &p) {
        static Plugin ui;
        ui_only();
        m_loads++;
        ui.init = p;
        if (m_load_mode == 0) p.start_func(&ui);
    }
    void *GetInterface(int32_t) {
        ui::Widget *(*fn)() = m_get_root;
        memcpy(m_power + 0x54, &fn, sizeof(fn));
        return m_power;
    }
    ui::Widget *CreateWidget(ui::Widget *parent, const char *, IDParam const &id, IDParam const &) {
        ui_only();
        return m_create_widget_fail ? NULL : new ui::Widget(parent, id);
    }
    int32_t TemplateOpen(ui::Widget *box, IDParam const &, TemplateOpenParam const &) {
        ui_only();
        if (m_omit == "all") return -1;
        auto want = [](const char *n) { return m_omit != n; };
        ui::Widget *row = want("vitawarm_row") ? new ui::Widget(box, "vitawarm_row") : NULL;
        ui::Widget *krow = want("vitawarm_kelvin_row") ? new ui::Widget(box, "vitawarm_kelvin_row") : NULL;
        if (row && want("vitawarm_title")) new ui::Widget(row, "vitawarm_title");
        if (row && want("vitawarm_toggle")) new ui::CheckBox(row, "vitawarm_toggle");
        if (krow && want("vitawarm_temp_label")) new ui::Widget(krow, "vitawarm_temp_label");
        if (krow && want("vitawarm_kelvin_down")) new ui::ButtonBase(krow, "vitawarm_kelvin_down");
        if (krow && want("vitawarm_kelvin_value")) new ui::Widget(krow, "vitawarm_kelvin_value");
        if (krow && want("vitawarm_kelvin_up")) new ui::ButtonBase(krow, "vitawarm_kelvin_up");
        return 0;
    }
};

namespace common {
namespace MainThreadCallList {
typedef void (*Function)(void *);
static pthread_mutex_t m_lock = PTHREAD_MUTEX_INITIALIZER;
static std::vector<std::pair<Function, void *>> m_calls;
static void Register(Function f, void *d) { pthread_mutex_lock(&m_lock); m_calls.push_back({f, d}); pthread_mutex_unlock(&m_lock); }
static void Unregister(Function f, void *d) {
    pthread_mutex_lock(&m_lock);
    for (size_t i = 0; i < m_calls.size(); i++) if (m_calls[i] == std::make_pair(f, d)) { m_calls.erase(m_calls.begin() + i); break; }
    pthread_mutex_unlock(&m_lock);
}
static bool m_has(Function f, void *d) {
    pthread_mutex_lock(&m_lock);
    bool r = false;
    for (auto &c : m_calls) r = r || (c.first == f && c.second == d);
    pthread_mutex_unlock(&m_lock);
    return r;
}
}  // namespace MainThreadCallList
}  // namespace common
}  // namespace paf

/* One SceShell frame: run the call list, then finish widget deletions that are due. */
static void frame() {
    using namespace paf::common::MainThreadCallList;
    pthread_mutex_lock(&m_lock);
    auto calls = m_calls;
    pthread_mutex_unlock(&m_lock);
    for (auto &c : calls) if (m_has(c.first, c.second)) c.first(c.second);
    auto dying = paf::ui::m_dying;
    paf::ui::m_dying.clear();
    for (auto &d : dying) {
        if (d.second <= 0) delete d.first;
        else paf::ui::m_dying.push_back({d.first, d.second - 1});
    }
}
static void frames(int n) { while (n-- > 0) frame(); }

/* ---- taiHEN: same chain order, and the same stale next pointer when a later hook is released ---- */
struct Hook { _tai_hook_user u; Hook *next; int id; };
struct Chain { Hook *head; void *orig; };
static Chain m_chain[2];
static int m_next_id = 1, m_hook_fail_at = -1, m_release_fail, m_hook_calls;
static std::vector<Hook *> m_all_hooks;
static int m_avconfig_orig(int, int) { return 0x1234; }
static bool m_ethernet_orig() { return true; }

static SceUID taiHookFunctionImport(tai_hook_ref_t *ref, const char *, uint32_t lib, uint32_t, const void *fn) {
    Chain &c = m_chain[lib == 0x79E0F03Fu ? 0 : 1];
    if (m_hook_calls++ == m_hook_fail_at) return -5;
    c.orig = lib == 0x79E0F03Fu ? (void *)m_avconfig_orig : (void *)m_ethernet_orig;
    Hook *h = (Hook *)calloc(1, sizeof(Hook));
    m_all_hooks.push_back(h);
    h->u.func = (void *)fn;
    h->u.old = c.orig;
    h->id = m_next_id++;
    if (c.head == NULL) c.head = h;
    else {
        h->next = c.head->next;
        h->u.next = c.head->u.next;
        c.head->next = h;
        c.head->u.next = (uintptr_t)h;
    }
    *ref = (uintptr_t)h;
    return h->id;
}
static int taiHookRelease(SceUID id, tai_hook_ref_t ref) {
    if (m_release_fail > 0 && --m_release_fail == 0) return -6;
    for (Chain &c : m_chain) {
        if (c.head && (uintptr_t)c.head == ref && c.head->id == id) { c.head = c.head->next; return 0; }
        for (Hook *p = c.head; p && p->next; p = p->next)
            if ((uintptr_t)p->next == ref && p->next->id == id) { p->next = p->next->next; return 0; } /* p->u.next is stale */
    }
    return -7;
}
/* True if a call that enters the chain can reach fn. */
static bool reaches(int chain, const void *fn) {
    _tai_hook_user *u = m_chain[chain].head ? &m_chain[chain].head->u : NULL;
    for (int i = 0; u && i < 16; i++) { if (u->func == fn) return true; u = (_tai_hook_user *)u->next; }
    return false;
}
static int call_avconfig() { return ((int (*)(int, int))(m_chain[0].head ? m_chain[0].head->u.func : (void *)m_avconfig_orig))(7, 8); }
static bool call_ethernet() { return ((bool (*)())(m_chain[1].head ? m_chain[1].head->u.func : (void *)m_ethernet_orig))(); }

/* ---- threads and semaphores, 20 times faster than real time ---- */
static int m_thread_fail, m_start_fail, m_sema_fail, m_wait_end_fail, m_delete_thread_fail, m_threads, m_semas;
static pthread_mutex_t m_kl = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t m_kc = PTHREAD_COND_INITIALIZER;
static int m_sema_count;
static struct { SceKernelThreadEntry fn; pthread_t t; bool started, done; } m_thr;
static void deadline(struct timespec *ts, unsigned us) {
    clock_gettime(CLOCK_REALTIME, ts);
    long long ns = ts->tv_nsec + (long long)us * 1000 / 20;
    ts->tv_sec += ns / 1000000000; ts->tv_nsec = ns % 1000000000;
}
static void *thread_main(void *) {
    m_thr.fn(0, NULL);
    pthread_mutex_lock(&m_kl); m_thr.done = true; pthread_cond_broadcast(&m_kc); pthread_mutex_unlock(&m_kl);
    return NULL;
}
static SceUID sceKernelCreateSema(const char *, SceUInt, int init, int, void *) { if (m_sema_fail) return -1; m_semas++; m_sema_count = init; return 50; }
static int sceKernelDeleteSema(SceUID) { m_semas--; return 0; }
static int sceKernelSignalSema(SceUID, int) {
    pthread_mutex_lock(&m_kl);
    int r = m_sema_count >= 1 ? -1 : 0;
    m_sema_count = 1;
    pthread_cond_broadcast(&m_kc); pthread_mutex_unlock(&m_kl);
    return r;
}
static int sceKernelWaitSema(SceUID, int, SceUInt *us) {
    struct timespec ts;
    int r = 0;
    if (on_ui()) __atomic_add_fetch(&m_ui_io, 1, __ATOMIC_RELAXED); /* the UI thread must never wait */
    if (us) deadline(&ts, *us);
    pthread_mutex_lock(&m_kl);
    while (m_sema_count == 0 && r == 0) r = us ? pthread_cond_timedwait(&m_kc, &m_kl, &ts) : pthread_cond_wait(&m_kc, &m_kl);
    if (m_sema_count) { m_sema_count = 0; r = 0; }
    pthread_mutex_unlock(&m_kl);
    return r ? -2 : 0;
}
static SceUID sceKernelCreateThread(const char *, SceKernelThreadEntry fn, int, SceSize, SceUInt, int, void *) {
    if (m_thread_fail) return -1;
    m_threads++; m_thr.fn = fn; m_thr.started = m_thr.done = false;
    return 60;
}
static int sceKernelStartThread(SceUID, SceSize, void *) { if (m_start_fail) return -1; m_thr.started = true; pthread_create(&m_thr.t, NULL, thread_main, NULL); return 0; }
static int sceKernelDeleteThread(SceUID) {
    if (m_delete_thread_fail) return -1;
    if (m_thr.started) pthread_join(m_thr.t, NULL);
    m_threads--;
    return 0;
}
static int sceKernelWaitThreadEnd(SceUID, int *, SceUInt *us) {
    struct timespec ts;
    int r = 0;
    if (m_wait_end_fail) return -3;
    deadline(&ts, *us);
    pthread_mutex_lock(&m_kl);
    while (!m_thr.done && r == 0) r = pthread_cond_timedwait(&m_kc, &m_kl, &ts);
    pthread_mutex_unlock(&m_kl);
    return r ? -3 : 0;
}
static int sceKernelDelayThread(SceUInt us) { usleep(us / 20 + 1); return 0; }

/* ---- files ---- */
static pthread_mutex_t m_io = PTHREAD_MUTEX_INITIALIZER;
static int m_dir, m_stats, m_opens, m_open_files, m_open_fail, m_block_open;
static std::string m_file, m_path;
#define IO(expr) (on_ui() ? (void)__atomic_add_fetch(&m_ui_io, 1, __ATOMIC_RELAXED) : (void)0, pthread_mutex_lock(&m_io), expr, pthread_mutex_unlock(&m_io))
static int sceIoGetstat(const char *p, SceIoStat *st) { int r = -1; IO((m_stats++, st->st_mode = m_dir, r = m_dir && strcmp(p, "ux0:data/VitaWarm") == 0 ? 0 : -1)); return r; }
static SceUID sceIoOpen(const char *p, int, int) {
    int r = 70;
    while (__atomic_load_n(&m_block_open, __ATOMIC_ACQUIRE)) usleep(200);
    IO((m_opens++, m_path = p, r = m_open_fail ? -1 : 70, m_open_files += !m_open_fail));
    return r;
}
static int sceIoWrite(SceUID, const void *d, SceSize n) { IO(m_file.append((const char *)d, n)); return (int)n; }
static int sceIoClose(SceUID) { IO(m_open_files--); return 0; }
static std::string log_text() { pthread_mutex_lock(&m_io); std::string s = m_file; pthread_mutex_unlock(&m_io); return s; }

/* ---- kernel plugin ---- */
static int m_enabled, m_kelvin = 2700, m_sets;
extern "C" {
int vitawarmGetEnabled(void) { return m_enabled; }
int vitawarmSetEnabled(int v) { m_enabled = v; m_sets++; return 0; }
int vitawarmGetKelvin(void) { return m_kelvin; }
int vitawarmSetKelvin(int v) { m_kelvin = v; m_sets++; return 0; }
extern const uint8_t vitawarm_rco_start[64];
extern const uint8_t vitawarm_rco_end[];
}
