#include "vitawarm_log.h"

#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/threadmgr.h>
#include <stddef.h>
#include <stdint.h>

namespace {

const char* const kLogDir = "ux0:data/VitaWarm";
const char* const kLogPath = "ux0:data/VitaWarm/vitawarm_menu_v1_5_4.txt";
const char kLogFull[] = "LOG_CAP\n";
const char kLogDropped[] = "LOG_DROP\n";

const unsigned kSlots = 32;
const unsigned kLineSize = 48;
/** Most bytes logged after one start, the same as the kernel plugin. */
const unsigned kLogCap = 16384;
/** Seconds to wait for the log folder, because ux0 can be mounted late. */
const int kDirAttempts = 30;
const SceUInt kDirRetryUs = 1000000;
const SceUInt kStopTimeoutUs = 3000000;
/** Lowest priority for a user thread, so logging never competes with the menu. */
const int kThreadPriority = 191;
const SceSize kThreadStack = 0x2000;

enum { LOG_OFF, LOG_CHECKING, LOG_ON };

struct Slot {
    unsigned size;
    char text[kLineSize];
};

Slot g_ring[kSlots];
unsigned g_head; /* next slot to fill; changed only by producers */
unsigned g_tail; /* next slot to write; changed only by the writer */
bool g_ring_busy;
int g_dropped;
int g_state = LOG_OFF;
int g_stop;
unsigned g_bytes;
SceUID g_thread = -1;
SceUID g_sema = -1;

unsigned text_size(const char* text) {
    unsigned n = 0;
    while (text[n] != 0) {
        n++;
    }
    return n;
}

bool log_dir_exists() {
    SceIoStat st;
    return sceIoGetstat(kLogDir, &st) >= 0 && SCE_S_ISDIR(st.st_mode);
}

/** False once the cap is reached. The marker is the last line and fits inside the cap. */
bool write_text(SceUID fd, const char* text, unsigned size) {
    const unsigned marker = sizeof(kLogFull) - 1u;
    if (g_bytes + size + marker > kLogCap) {
        sceIoWrite(fd, kLogFull, marker);
        g_bytes += marker;
        return false;
    }
    sceIoWrite(fd, text, size);
    g_bytes += size;
    return true;
}

/** Writes everything queued. False once the cap is reached. */
bool flush_ring() {
    bool more = true;
    SceUID fd;

    if (g_tail == __atomic_load_n(&g_head, __ATOMIC_ACQUIRE)) {
        return true;
    }
    fd = sceIoOpen(kLogPath, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    while (g_tail != __atomic_load_n(&g_head, __ATOMIC_ACQUIRE)) {
        const Slot* slot = &g_ring[g_tail % kSlots];
        if (fd >= 0 && more) {
            more = write_text(fd, slot->text, slot->size);
        }
        __atomic_store_n(&g_tail, g_tail + 1u, __ATOMIC_RELEASE);
    }
    if (__atomic_exchange_n(&g_dropped, 0, __ATOMIC_RELAXED) != 0 && fd >= 0 && more) {
        more = write_text(fd, kLogDropped, sizeof(kLogDropped) - 1u);
    }
    if (fd >= 0) {
        sceIoClose(fd);
    }
    return more;
}

bool stopping() { return __atomic_load_n(&g_stop, __ATOMIC_ACQUIRE) != 0; }

/** Ends by itself when there is no log folder or the cap is reached. */
int log_thread(SceSize args, void* argp) {
    int expected = LOG_CHECKING;
    bool found = false;
    (void)args;
    (void)argp;

    for (int i = 0; i < kDirAttempts && !stopping(); i++) {
        SceUInt timeout = kDirRetryUs;
        found = log_dir_exists();
        if (found) {
            break;
        }
        sceKernelWaitSema(g_sema, 1, &timeout);
    }
    if (!found) {
        __atomic_store_n(&g_state, LOG_OFF, __ATOMIC_RELEASE);
        return 0;
    }
    /* Fails if a stop already turned the log off. The lines queued so far are still written. */
    __atomic_compare_exchange_n(&g_state, &expected, LOG_ON, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);

    while (flush_ring() && !stopping()) {
        if (sceKernelWaitSema(g_sema, 1, NULL) < 0) {
            break;
        }
    }
    __atomic_store_n(&g_state, LOG_OFF, __ATOMIC_RELEASE);
    return 0;
}

}  // namespace

void vitawarm_log_start() {
    g_head = 0;
    g_tail = 0;
    g_ring_busy = false;
    g_dropped = 0;
    g_bytes = 0;
    g_stop = 0;

    g_sema = sceKernelCreateSema("VitaWarmMenuLog", 0, 0, 1, NULL);
    if (g_sema < 0) {
        return;
    }
    g_thread = sceKernelCreateThread("VitaWarmMenuLog", log_thread, kThreadPriority, kThreadStack, 0, 0, NULL);
    if (g_thread >= 0) {
        __atomic_store_n(&g_state, LOG_CHECKING, __ATOMIC_RELEASE);
        if (sceKernelStartThread(g_thread, 0, NULL) >= 0) {
            return;
        }
        __atomic_store_n(&g_state, LOG_OFF, __ATOMIC_RELEASE);
        sceKernelDeleteThread(g_thread);
        g_thread = -1;
    }
    sceKernelDeleteSema(g_sema);
    g_sema = -1;
}

void vitawarm_log_line(const char* line) {
    unsigned size;
    unsigned head;
    Slot* slot;

    if (line == NULL || __atomic_load_n(&g_state, __ATOMIC_ACQUIRE) == LOG_OFF) {
        return;
    }
    size = text_size(line);
    if (size == 0 || size > kLineSize || __atomic_test_and_set(&g_ring_busy, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&g_dropped, 1, __ATOMIC_RELAXED);
        return;
    }
    head = g_head;
    if (head - __atomic_load_n(&g_tail, __ATOMIC_ACQUIRE) >= kSlots) {
        __atomic_store_n(&g_dropped, 1, __ATOMIC_RELAXED);
    } else {
        slot = &g_ring[head % kSlots];
        for (unsigned i = 0; i < size; i++) {
            slot->text[i] = line[i];
        }
        slot->size = size;
        __atomic_store_n(&g_head, head + 1u, __ATOMIC_RELEASE);
    }
    __atomic_clear(&g_ring_busy, __ATOMIC_RELEASE);

    if (__atomic_load_n(&g_state, __ATOMIC_ACQUIRE) == LOG_ON) {
        /* Never waits. It fails when a wake-up is already pending, which is enough. */
        sceKernelSignalSema(g_sema, 1);
    }
}

void vitawarm_log_value(const char* tag, int value) {
    static const char hex[] = "0123456789ABCDEF";
    char line[kLineSize];
    const unsigned v = (unsigned)value;
    unsigned p = 0;

    if (tag == NULL || text_size(tag) + 13u > sizeof(line)) {
        return;
    }
    while (tag[p] != 0) {
        line[p] = tag[p];
        p++;
    }
    line[p++] = ' ';
    line[p++] = '0';
    line[p++] = 'x';
    for (unsigned i = 0; i < 8u; i++) {
        line[p++] = hex[(v >> (28u - 4u * i)) & 0xFu];
    }
    line[p++] = '\n';
    line[p] = 0;
    vitawarm_log_line(line);
}

bool vitawarm_log_stop() {
    int stat = 0;
    SceUInt timeout = kStopTimeoutUs;

    __atomic_store_n(&g_stop, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&g_state, LOG_OFF, __ATOMIC_RELEASE);
    if (g_thread >= 0) {
        sceKernelSignalSema(g_sema, 1);
        if (sceKernelWaitThreadEnd(g_thread, &stat, &timeout) < 0 || sceKernelDeleteThread(g_thread) < 0) {
            return false;
        }
        g_thread = -1;
    }
    if (g_sema >= 0) {
        sceKernelDeleteSema(g_sema);
        g_sema = -1;
    }
    return true;
}
