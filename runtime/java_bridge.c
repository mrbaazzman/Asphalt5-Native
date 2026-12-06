/*
 * Fake JavaVM + JNIEnv bridge in guest memory for Asphalt 6 HD 3.7.0.
 *
 * Guest code invokes (*env)->Method(env, ...) via the JNIEnv vtable at JNI_VTABLE.
 * Each vtable slot points to a synthetic guest address in [JNI_STUB_BASE, JNI_STUB_END).
 * call_import/call_target routes those stub addresses here via java_bridge_dispatch().
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu.h"
#include "mem.h"
#include "edition.h"
#include "platform.h"
#include "audio_win32.h"
#include "movie_win32.h"

static inline float jni_f64_as_f32(const uint8_t *mem, uint32_t addr) {
    if (!guest_ok(addr, 8)) return 1.0f;
    double d = 0.0;
    memcpy(&d, mem + addr, sizeof(d));
    return (float)d;
}

#ifdef _WIN32
static CRITICAL_SECTION g_jni_cs;
static INIT_ONCE g_jni_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK init_jni_once(PINIT_ONCE o, PVOID p, PVOID *c) {
    (void)o; (void)p; (void)c;
    InitializeCriticalSection(&g_jni_cs);
    return TRUE;
}
static inline void jni_lock(void) {
    InitOnceExecuteOnce(&g_jni_once, init_jni_once, NULL, NULL);
    EnterCriticalSection(&g_jni_cs);
}
static inline void jni_unlock(void) { LeaveCriticalSection(&g_jni_cs); }
#else
static inline void jni_lock(void) {}
static inline void jni_unlock(void) {}
#endif

#define JNI_ENV_PTR      0x0B90000u
#define JNI_VTABLE       0x0B90100u
#define JNI_VM_PTR       0x0B91000u
#define JNI_VM_VTABLE    0x0B91100u
#define JNI_STUB_BASE    0x0B92000u
#define JNI_STUB_SLOTS   256u
#define JNI_VM_STUB_BASE 0x0B93000u
#define JNI_VM_SLOTS     16u
#define JNI_SCRATCH_BASE 0x0B94000u
#define JNI_SCRATCH_SIZE 0x0002000u

#define JNI_PIN_BASE     0x00C00000u
#define JNI_PIN_SIZE     0x00100000u /* 1 MiB isolated from transient resource ring */
#define JNI_BUF_BASE     0x00D00000u
#define JNI_BUF_SIZE     0x00900000u /* 9 MiB rolling buffer for transient getResourceFull */

static uint32_t g_scratch_off = 0;
static uint32_t g_pin_off = 0;
static uint32_t g_jbuf_off = 0;
static int g_jni_trace = -1;

typedef struct {
    uint32_t handle;
    uint32_t data_ptr;
    uint32_t len;
    uint32_t cap;
    uint8_t  pinned;
} JniByteArray;

#define MAX_JBYTE_ARRAYS 128u
static JniByteArray g_jarrays[MAX_JBYTE_ARRAYS];
static uint32_t g_jarray_count = 0;

static uint32_t alloc_jbyte_array(uint8_t *mem, const uint8_t *src, uint32_t len, uint8_t pinned) {
    jni_lock();
    uint32_t aligned = (len + 15u) & ~15u;
    if (aligned == 0u) aligned = 16u;
    uint32_t idx = 0;
    int found = 0;
    for (uint32_t probe = 0; probe < MAX_JBYTE_ARRAYS; probe++) {
        uint32_t cand = (g_jarray_count + probe) % MAX_JBYTE_ARRAYS;
        if (!g_jarrays[cand].pinned) {
            idx = cand;
            g_jarray_count = cand + 1u;
            found = 1;
            break;
        }
    }
    if (!found) {
        idx = g_jarray_count % MAX_JBYTE_ARRAYS;
        g_jarray_count++;
    }
    uint32_t ptr = 0;
    uint32_t cap = aligned;
    if (pinned) {
        /* Reuse an unpinned PIN slot if large enough so transient loads never touch it */
        for (uint32_t i = 0; i < MAX_JBYTE_ARRAYS; i++) {
            if (!g_jarrays[i].pinned &&
                g_jarrays[i].data_ptr >= JNI_PIN_BASE &&
                g_jarrays[i].data_ptr < JNI_PIN_BASE + JNI_PIN_SIZE &&
                g_jarrays[i].cap >= aligned) {
                idx = i;
                ptr = g_jarrays[i].data_ptr;
                cap = g_jarrays[i].cap;
                break;
            }
        }
        if (!ptr) {
            if (aligned > JNI_PIN_SIZE || g_pin_off + aligned > JNI_PIN_SIZE) {
                jni_unlock();
                return 0;
            }
            ptr = JNI_PIN_BASE + g_pin_off;
            g_pin_off += aligned;
        }
    } else {
        if (aligned > JNI_BUF_SIZE) { jni_unlock(); return 0; }
        if (g_jbuf_off + aligned > JNI_BUF_SIZE) g_jbuf_off = 0;
        ptr = JNI_BUF_BASE + g_jbuf_off;
        g_jbuf_off += aligned;
    }
    if (len > 0 && src) memcpy(mem + ptr, src, len);
    else if (len > 0) memset(mem + ptr, 0, len);
    uint32_t handle = 0x0B99000u + idx * 16u;
    g_jarrays[idx].handle = handle;
    g_jarrays[idx].data_ptr = ptr;
    g_jarrays[idx].len = len;
    g_jarrays[idx].cap = cap;
    g_jarrays[idx].pinned = pinned;
    jni_unlock();
    return handle;
}

static JniByteArray *find_jbyte_array(uint32_t handle) {
    for (uint32_t i = 0; i < MAX_JBYTE_ARRAYS; i++) {
        if (g_jarrays[i].handle == handle) return &g_jarrays[i];
    }
    return NULL;
}

static uint32_t load_resource_to_jbyte_array(uint8_t *mem, const char *raw_name) {
    if (!raw_name || !raw_name[0]) return 0;
    const char *s = raw_name;
    while (s[0] == '.' && s[1] == '/') s += 2;
    while (*s == '/') s++;
    char path[512];
    FILE *f = NULL;
    snprintf(path, sizeof(path), "%s/%s", EDITION_GAMEDATA_DIR, s);
    f = fopen(path, "rb");
#ifdef EDITION_324
    if (!f) {
        snprintf(path, sizeof(path), "gamedata_324/%s", s);
        f = fopen(path, "rb");
    }
#endif
    if (!f) {
        const char *base = strrchr(s, '/');
        base = base ? base + 1 : s;
        snprintf(path, sizeof(path), "%s/res/raw/%s", EDITION_EXTRACT_DIR, base);
        f = fopen(path, "rb");
    }
    if (!f) {
        if (g_jni_trace > 0) fprintf(stderr, "jni: getResourceFull(%s) -> NOT FOUND\n", raw_name);
        return 0;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0 || (uint64_t)sz > JNI_BUF_SIZE) { fclose(f); return 0; }
    uint8_t *tmp = (uint8_t *)malloc((size_t)(sz ? sz : 1));
    if (!tmp) { fclose(f); return 0; }
    size_t rd = sz > 0 ? fread(tmp, 1, (size_t)sz, f) : 0;
    fclose(f);
    uint32_t h = alloc_jbyte_array(mem, tmp, (uint32_t)rd, 0);
    free(tmp);
    if (g_jni_trace > 0) fprintf(stderr, "jni: getResourceFull(%s) -> %zu bytes (handle=0x%08x)\n", raw_name, rd, h);
    return h;
}

static uint32_t alloc_jni_buf(uint8_t *mem, uint32_t n) {
    jni_lock();
    n = (n + 7u) & ~7u;
    if (g_scratch_off + n > JNI_SCRATCH_SIZE) g_scratch_off = 0;
    uint32_t addr = JNI_SCRATCH_BASE + g_scratch_off;
    g_scratch_off += n;
    memset(mem + addr, 0, n);
    jni_unlock();
    return addr;
}

static uint32_t alloc_jni_str(uint8_t *mem, const char *s) {
    if (!s) return 0;
    size_t len = strlen(s) + 1u;
    uint32_t addr = alloc_jni_buf(mem, (uint32_t)len);
    memcpy(mem + addr, s, len);
    return addr;
}

typedef struct {
    uint32_t id;
    char name[96];
} JniId;

static JniId g_ids[256];
static uint32_t g_id_count = 1u;

static uint32_t intern_id(const char *name) {
    if (!name) name = "";
    jni_lock();
    for (uint32_t i = 1; i < g_id_count; i++) {
        if (strcmp(g_ids[i].name, name) == 0) {
            uint32_t id = g_ids[i].id;
            jni_unlock();
            return id;
        }
    }
    if (g_id_count < 256u) {
        uint32_t idx = g_id_count++;
        g_ids[idx].id = 0x0B98000u + idx * 16u;
        snprintf(g_ids[idx].name, sizeof(g_ids[idx].name), "%s", name);
        uint32_t id = g_ids[idx].id;
        jni_unlock();
        return id;
    }
    jni_unlock();
    return 0x0B98FF0u;
}

static const char *lookup_id(uint32_t id) {
    jni_lock();
    for (uint32_t i = 1; i < g_id_count; i++) {
        if (g_ids[i].id == id) {
            const char *name = g_ids[i].name;
            jni_unlock();
            return name;
        }
    }
    jni_unlock();
    return "";
}

uint32_t java_bridge_env(void) { return JNI_ENV_PTR; }
uint32_t java_bridge_vm(void)  { return JNI_VM_PTR; }

void java_bridge_init(uint8_t *mem, uint32_t mem_size) {
    if (!mem || mem_size < 0x0BA0000u) return;
    st4(mem, JNI_ENV_PTR, JNI_VTABLE);
    for (uint32_t i = 0; i < JNI_STUB_SLOTS; i++) {
        st4(mem, JNI_VTABLE + i * 4u, JNI_STUB_BASE + i * 4u);
    }
    st4(mem, JNI_VM_PTR, JNI_VM_VTABLE);
    for (uint32_t i = 0; i < JNI_VM_SLOTS; i++) {
        st4(mem, JNI_VM_VTABLE + i * 4u, JNI_VM_STUB_BASE + i * 4u);
    }
}

static const char *cstr(uint8_t *mem, uint32_t addr) {
    if (!addr || addr >= guest_mem_size) return "";
    return (const char *)(mem + addr);
}

int java_bridge_is_stub(uint32_t target) {
    uint32_t key = target & ~1u;
    return (key >= JNI_STUB_BASE && key < JNI_STUB_BASE + JNI_STUB_SLOTS * 4u) ||
           (key >= JNI_VM_STUB_BASE && key < JNI_VM_STUB_BASE + JNI_VM_SLOTS * 4u);
}

int java_bridge_dispatch(Cpu *c, uint8_t *mem, uint32_t target) {
    uint32_t key = target & ~1u;
    if (key >= JNI_VM_STUB_BASE && key < JNI_VM_STUB_BASE + JNI_VM_SLOTS * 4u) {
        uint32_t slot = (key - JNI_VM_STUB_BASE) / 4u;
        /* JavaVM slots: 3=DestroyJavaVM, 4=AttachCurrentThread, 5=DetachCurrentThread, 6=GetEnv */
        if (slot == 4u || slot == 6u) {
            if (c->r1 && guest_ok(c->r1, 4)) st4(mem, c->r1, JNI_ENV_PTR);
            c->r0 = 0; /* JNI_OK */
            return 1;
        }
        c->r0 = 0;
        return 1;
    }
    if (key < JNI_STUB_BASE || key >= JNI_STUB_BASE + JNI_STUB_SLOTS * 4u) return 0;

    uint32_t slot = (key - JNI_STUB_BASE) / 4u;
    switch (slot) {
    case 4:  /* GetVersion */
        c->r0 = 0x00010006u;
        return 1;
    case 6:  /* FindClass(env, name) */
        c->r0 = intern_id(cstr(mem, c->r1));
        return 1;
    case 15: /* ExceptionCheck */
    case 16: /* ExceptionOccurred */
    case 17: /* ExceptionDescribe */
    case 18: /* ExceptionClear */
        c->r0 = 0;
        return 1;
    case 21: /* NewGlobalRef(env, obj) */
    case 25: /* NewLocalRef(env, obj) */ {
        if (slot == 21u && c->r1) {
            jni_lock();
            JniByteArray *arr = find_jbyte_array(c->r1);
            if (arr) arr->pinned = 1;
            jni_unlock();
        }
        c->r0 = c->r1 ? c->r1 : 0x0B98FF0u;
        return 1;
    }
    case 22: /* DeleteGlobalRef */
        if (c->r1) {
            jni_lock();
            JniByteArray *arr = find_jbyte_array(c->r1);
            if (arr) arr->pinned = 0;
            jni_unlock();
        }
        c->r0 = 0;
        return 1;
    case 23: /* DeleteLocalRef */
    case 26: /* EnsureLocalCapacity */
        c->r0 = 0;
        return 1;
    case 28: /* NewObject */
    case 29: /* NewObjectV */
    case 30: /* NewObjectA */ {
        const char *cls = lookup_id(c->r1);
        const char *mid = lookup_id(c->r2);
        if (strcmp(cls, "android/media/AudioTrack") == 0 || strcmp(mid, "<init>") == 0) {
            uint32_t sr = 44100u, ch_cfg = 12u;
            if (slot == 29u && c->r3 && guest_ok(c->r3, 24u)) {
                sr = ld4(mem, c->r3 + 4u);
                ch_cfg = ld4(mem, c->r3 + 8u);
            } else if (slot == 28u && guest_ok(c->sp, 12u)) {
                sr = ld4(mem, c->sp + 0u);
                ch_cfg = ld4(mem, c->sp + 4u);
            }
            int ch = (ch_cfg == 12u || ch_cfg == 3u) ? 2 : 1;
#ifndef M2_BOOT_STUB
            audio_win32_stream_open((int)sr, ch);
#endif
            c->r0 = intern_id("AudioTrackInstance");
            return 1;
        }
        c->r0 = c->r1 ? c->r1 : 0x0B98FF0u;
        return 1;
    }
    case 31: /* GetObjectClass(env, obj) */
        c->r0 = c->r1 ? c->r1 : 0x0B98FF0u;
        return 1;
    case 33: /* GetMethodID(env, clazz, name, sig) */
    case 113: /* GetStaticMethodID(env, clazz, name, sig) */
        c->r0 = intern_id(cstr(mem, c->r2));
        return 1;
    case 94: /* GetFieldID */
    case 144: /* GetStaticFieldID */
        c->r0 = intern_id(cstr(mem, c->r2));
        return 1;
    case 114: /* CallStaticObjectMethod(env, clazz, mid, ...) */
    case 115: /* CallStaticObjectMethodV */
    case 116: /* CallStaticObjectMethodA */
    case 34:  /* CallObjectMethod */
    case 35:  /* CallObjectMethodV */
    case 36:  /* CallObjectMethodA */ {
        const char *m = lookup_id(c->r2);
        if (g_jni_trace < 0) g_jni_trace = getenv("ASPHALT5_JNI_TRACE") != NULL;
        if (g_jni_trace > 0) fprintf(stderr, "jni: CallObjectMethod(%s) r3=0x%08x\n", m, c->r3);
        if (strcmp(m, "getResourceFull") == 0) {
            c->r0 = load_resource_to_jbyte_array(mem, cstr(mem, c->r3));
            return 1;
        }
        if (strcmp(m, "getVersion") == 0) { c->r0 = alloc_jni_str(mem, EDITION_VERSION_STR); return 1; }
        if (strcmp(m, "getHostName") == 0) { c->r0 = alloc_jni_str(mem, "localhost"); return 1; }
        if (strcmp(m, "getWifiIP") == 0) { c->r0 = alloc_jni_str(mem, "127.0.0.1"); return 1; }
        if (strcmp(m, "getKeyboardText") == 0) { c->r0 = alloc_jni_str(mem, ""); return 1; }
        c->r0 = 0;
        return 1;
    }
    case 117: /* CallStaticBooleanMethod */
    case 118: case 119:
    case 37: case 38: case 39: {
        const char *m = lookup_id(c->r2);
        if (g_jni_trace > 0) fprintf(stderr, "jni: CallBooleanMethod(%s) r3=0x%08x\n", m, c->r3);
        if (strcmp(m, "isKeyboardVisible") == 0 || strcmp(m, "isMusicLoaded") == 0) {
            c->r0 = 0;
            return 1;
        }
#ifndef M2_BOOT_STUB
        if (strcmp(m, "isMediaPlaying") == 0) {
            c->r0 = (uint32_t)audio_is_playing_big((int)c->r3);
            return 1;
        }
#endif
        c->r0 = 0;
        return 1;
    }
    case 129: /* CallStaticIntMethod */
    case 130: case 131:
    case 49: case 50: case 51: {
        const char *m = lookup_id(c->r2);
        if (g_jni_trace > 0) fprintf(stderr, "jni: CallIntMethod(%s) r3=0x%08x\n", m, c->r3);
#ifndef M2_BOOT_STUB
        if (strcmp(m, "isSoundLoaded") == 0) {
            c->r0 = (uint32_t)audio_is_sound_loaded((int)c->r3);
            return 1;
        }
        if (strcmp(m, "isSoundLoadedBig") == 0) {
            c->r0 = (uint32_t)audio_is_sound_loaded_big((int)c->r3);
            return 1;
        }
#endif
        if (strcmp(m, "getResourceLength") == 0 || strcmp(m, "GetResourceLength") == 0) {
            uint32_t h = load_resource_to_jbyte_array(mem, cstr(mem, c->r3));
            JniByteArray *arr = h ? find_jbyte_array(h) : NULL;
            c->r0 = arr ? arr->len : 0u;
            return 1;
        }
        if (strcmp(m, "getMinBufferSize") == 0) {
            c->r0 = 8192u;
            return 1;
        }
        if (strcmp(m, "write") == 0) {
            uint32_t arr_h = 0, off = 0, sz = 0;
            if (slot == 50u && c->r3 && guest_ok(c->r3, 12u)) {
                arr_h = ld4(mem, c->r3 + 0u); off = ld4(mem, c->r3 + 4u); sz = ld4(mem, c->r3 + 8u);
            } else if (guest_ok(c->sp, 8u)) {
                arr_h = c->r3; off = ld4(mem, c->sp + 0u); sz = ld4(mem, c->sp + 4u);
            }
            JniByteArray *arr = arr_h ? find_jbyte_array(arr_h) : NULL;
            if (arr && sz > 0u && off <= arr->len && sz <= arr->len - off) {
                if (g_jni_trace > 0) {
                    static int wlog = 0;
                    if (wlog < 20) {
                        wlog++;
                        fprintf(stderr, "jni: AudioTrack.write #%d h=0x%08x ptr=0x%08x off=%u sz=%u\n",
                                wlog, arr_h, arr->data_ptr, off, sz);
                    }
                }
#ifndef M2_BOOT_STUB
                c->r0 = (uint32_t)audio_win32_stream_write(mem + arr->data_ptr + off, (int)sz);
#else
                c->r0 = sz;
#endif
                return 1;
            }
            c->r0 = 0;
            return 1;
        }
        c->r0 = 0;
        return 1;
    }
    case 79: case 80: case 81: /* CallNonvirtualIntMethod / V / A */ {
        const char *m = lookup_id(c->r3);
        if (g_jni_trace > 0) fprintf(stderr, "jni: CallNonvirtualIntMethod(%s)\n", m);
        if (strcmp(m, "write") == 0) {
            uint32_t va = (slot == 80u && guest_ok(c->sp, 4u)) ? ld4(mem, c->sp) : 0u;
            uint32_t arr_h = 0, off = 0, sz = 0;
            if (va && guest_ok(va, 12u)) {
                arr_h = ld4(mem, va + 0u); off = ld4(mem, va + 4u); sz = ld4(mem, va + 8u);
            }
            JniByteArray *arr = arr_h ? find_jbyte_array(arr_h) : NULL;
            if (arr && sz > 0u && off <= arr->len && sz <= arr->len - off) {
                if (g_jni_trace > 0) {
                    static int wlog = 0;
                    if (wlog < 20) {
                        wlog++;
                        fprintf(stderr, "jni: AudioTrack.write #%d h=0x%08x ptr=0x%08x off=%u sz=%u\n",
                                wlog, arr_h, arr->data_ptr, off, sz);
                    }
                }
#ifndef M2_BOOT_STUB
                c->r0 = (uint32_t)audio_win32_stream_write(mem + arr->data_ptr + off, (int)sz);
#else
                c->r0 = sz;
#endif
                return 1;
            }
        }
        c->r0 = 0;
        return 1;
    }
    case 91: case 92: case 93: /* CallNonvirtualVoidMethod / V / A */ {
        const char *m = lookup_id(c->r3);
        if (g_jni_trace > 0) fprintf(stderr, "jni: CallNonvirtualVoidMethod(%s)\n", m);
#ifndef M2_BOOT_STUB
        if (strcmp(m, "play") == 0) { audio_win32_stream_set_active(1); c->r0 = 0; return 1; }
        if (strcmp(m, "pause") == 0 || strcmp(m, "stop") == 0 || strcmp(m, "release") == 0) {
            audio_win32_stream_set_active(0);
            c->r0 = 0;
            return 1;
        }
#endif
        c->r0 = 0;
        return 1;
    }
    case 61:  /* CallVoidMethod */
    case 62:  /* CallVoidMethodV */
    case 63:  /* CallVoidMethodA */
    case 141: /* CallStaticVoidMethod */
    case 142: /* CallStaticVoidMethodV */
    case 143: /* CallStaticVoidMethodA */ {
        const char *m = lookup_id(c->r2);
        if (g_jni_trace > 0) fprintf(stderr, "jni: CallVoidMethod(%s) r3=0x%08x\n", m, c->r3);
#ifndef M2_BOOT_STUB
        uint32_t arg1 = guest_ok(c->sp, 4) ? ld4(mem, c->sp) : 0u;
        if (strcmp(m, "loadSound") == 0)          { audio_load_sound((int)c->r3); c->r0 = 0; return 1; }
        if (strcmp(m, "loadSoundBig") == 0)       { audio_load_sound_big((int)c->r3); c->r0 = 0; return 1; }
        if (strcmp(m, "playSound") == 0)          { audio_play_sound((int)c->r3, (int)arg1, jni_f64_as_f32(mem, c->sp + 8u)); c->r0 = 0; return 1; }
        if (strcmp(m, "playSoundBig") == 0)       { audio_play_sound_big((int)c->r3, jni_f64_as_f32(mem, c->sp)); c->r0 = 0; return 1; }
        if (strcmp(m, "pauseSound") == 0)         { audio_pause_sound((int)c->r3, (int)arg1); c->r0 = 0; return 1; }
        if (strcmp(m, "pauseSoundBig") == 0)      { audio_pause_sound_big((int)c->r3); c->r0 = 0; return 1; }
        if (strcmp(m, "resumeSound") == 0)        { audio_resume_sound((int)c->r3, (int)arg1); c->r0 = 0; return 1; }
        if (strcmp(m, "resumeSoundBig") == 0)     { audio_resume_sound_big((int)c->r3); c->r0 = 0; return 1; }
        if (strcmp(m, "stopSound") == 0)          { audio_stop_sound((int)c->r3, (int)arg1); c->r0 = 0; return 1; }
        if (strcmp(m, "stopSoundBig") == 0)       { audio_stop_sound_big((int)c->r3); c->r0 = 0; return 1; }
        if (strcmp(m, "loadMovie") == 0) {
            const char *fn = (c->r3 && guest_ok(c->r3, 1u)) ? (const char *)(mem + c->r3) : "";
            if (*fn) (void)movie_win32_play(fn);
            c->r0 = 0;
            return 1;
        }
        if (strcmp(m, "stopAllSounds") == 0)      { audio_stop_all_sounds(); c->r0 = 0; return 1; }
        if (strcmp(m, "stopAllBig") == 0)         { audio_stop_all_big_except((int)c->r3); c->r0 = 0; return 1; }
        if (strcmp(m, "stopAllPool") == 0)        { audio_stop_all_pool((int)c->r3); c->r0 = 0; return 1; }
        if (strcmp(m, "unloadSound") == 0)        { audio_unload_sound((int)c->r3); c->r0 = 0; return 1; }
        if (strcmp(m, "unloadSoundBig") == 0)     { audio_unload_sound_big((int)c->r3); c->r0 = 0; return 1; }
        if (strcmp(m, "resetSound") == 0)         { audio_reset_sound((int)c->r3); c->r0 = 0; return 1; }
        if (strcmp(m, "setVolume") == 0)          { audio_set_volume((int)c->r3, (int)arg1, jni_f64_as_f32(mem, c->sp + 8u)); c->r0 = 0; return 1; }
        if (strcmp(m, "setVolumeBig") == 0)       { audio_set_volume_big((int)c->r3, jni_f64_as_f32(mem, c->sp)); c->r0 = 0; return 1; }
        if (strcmp(m, "setPitch") == 0)           { audio_set_pitch((int)c->r3, (int)arg1, jni_f64_as_f32(mem, c->sp + 8u)); c->r0 = 0; return 1; }
        if (strcmp(m, "setLoopBig") == 0)         { audio_set_loop_big((int)c->r3, (int)arg1); c->r0 = 0; return 1; }
        if (strcmp(m, "play") == 0)               { audio_win32_stream_set_active(1); c->r0 = 0; return 1; }
        if (strcmp(m, "pause") == 0 || strcmp(m, "stop") == 0 || strcmp(m, "release") == 0) {
            audio_win32_stream_set_active(0); c->r0 = 0; return 1;
        }
        if (strcmp(m, "Exit") == 0 || strcmp(m, "finish") == 0 || strcmp(m, "exitApplication") == 0) {
            platform_request_quit();
        }
#endif
        c->r0 = 0;
        return 1;
    }
    case 167: /* NewStringUTF(env, bytes) */
        c->r0 = alloc_jni_str(mem, cstr(mem, c->r1));
        return 1;
    case 168: /* GetStringUTFLength(env, str) */
        c->r0 = (uint32_t)strlen(cstr(mem, c->r1));
        return 1;
    case 169: /* GetStringUTFChars(env, str, isCopy) */
        if (c->r2 && guest_ok(c->r2, 1)) mem[c->r2] = 0;
        c->r0 = c->r1 ? c->r1 : alloc_jni_str(mem, "");
        return 1;
    case 170: /* ReleaseStringUTFChars */
        c->r0 = 0;
        return 1;
    case 171: /* GetArrayLength */ {
        JniByteArray *arr = find_jbyte_array(c->r1);
        c->r0 = arr ? arr->len : 0u;
        return 1;
    }
    case 176: /* NewByteArray(env, len) */ {
        uint32_t h = alloc_jbyte_array(mem, NULL, c->r1, 1);
        if (g_jni_trace > 0) {
            JniByteArray *a = find_jbyte_array(h);
            fprintf(stderr, "jni: NewByteArray(len=%u) -> handle=0x%08x ptr=0x%08x\n",
                    c->r1, h, a ? a->data_ptr : 0u);
        }
        c->r0 = h;
        return 1;
    }
    case 184: /* GetByteArrayElements */
    case 222: /* GetPrimitiveArrayCritical */ {
        JniByteArray *arr = find_jbyte_array(c->r1);
        if (c->r2 && guest_ok(c->r2, 1)) mem[c->r2] = 0;
        c->r0 = arr ? arr->data_ptr : 0u;
        return 1;
    }
    case 192: /* ReleaseByteArrayElements */
    case 223: /* ReleasePrimitiveArrayCritical */
        c->r0 = 0;
        return 1;
    case 200: /* GetByteArrayRegion(env, arr, start, len, buf) */ {
        JniByteArray *arr = find_jbyte_array(c->r1);
        uint32_t start = c->r2;
        uint32_t len = c->r3;
        uint32_t dst = ld4(mem, c->sp);
        if (arr && dst && start <= arr->len && len <= arr->len - start && guest_ok(dst, len)) {
            memcpy(mem + dst, mem + arr->data_ptr + start, len);
        }
        c->r0 = 0;
        return 1;
    }
    case 215: /* RegisterNatives */
        c->r0 = 0;
        return 1;
    default:
        c->r0 = 0;
        return 1;
    }
}
