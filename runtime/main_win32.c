/*
 * Native Win32 host entry point for Asphalt 5 HD 3.3.7.
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu.h"
#include "mem.h"
#include "edition.h"
#include "platform.h"
#include "controls.h"
#include "video.h"
#include "resolution.h"
#include "audio_win32.h"
#include "installer.h"
#include "movie_win32.h"

void call_target(Cpu *c, uint8_t *mem, uint32_t target);
void guest_dump_call_ring(void);
void guest_init_data(uint8_t *mem, uint32_t mem_size);
void java_bridge_init(uint8_t *mem, uint32_t mem_size);
uint32_t java_bridge_env(void);
uint32_t java_bridge_vm(void);
void gl_bridge_stats(uint32_t *draws, uint32_t *texs, uint32_t *comp_texs);
void gl_bridge_dump_ppm(const char *path, int w, int h);
void overrides_set_host_frame(uint32_t frame);
int  overrides_in_ctrl_menu(void);
void overrides_adjust_menu_touch(int *px, int *py);
void overrides_clear_movie_flag(uint8_t *mem);
void overrides_sync_frame_settings(uint8_t *mem);

#define MAIN_STACK_TOP      0x01800000u
#define CRASH_LOG_PATH      EDITION_CRASH_LOG
#define DUMMY_THIZ          0x0B98FF0u

uint32_t guest_mem_size = 0x20000000u; /* 512 MiB guest RAM */
static uint8_t *g_mem = NULL;
static uint32_t g_host_env = 0;

void controls_emit_guest_key(int guest_code, int is_down) {
    platform_inject_key(guest_code, is_down);
}

void controls_emit_action_flag(uint32_t act_obj, uint32_t flag, int is_down) {
    (void)act_obj;
    if (!g_host_env || !g_mem) return;
    int tx = -1, ty = -1, tid = 0;
    if (flag == 0x1u) {        /* PC_ACT_THROTTLE (when auto-accel is OFF) -> right-side touch */
        tx = (900 * EDITION_DESIGN_W) / 1024;
        ty = (350 * EDITION_DESIGN_H) / 600;
        tid = 3;
    } else if (flag == 0x2u) { /* PC_ACT_BRAKE -> lower-left brake pedal */
        tx = (100 * EDITION_DESIGN_W) / 1024;
        ty = (500 * EDITION_DESIGN_H) / 600;
        tid = 1;
    } else if (flag == 0x200u) { /* PC_ACT_NITRO -> lower-right nitro button */
        tx = (940 * EDITION_DESIGN_W) / 1024;
        ty = (500 * EDITION_DESIGN_H) / 600;
        tid = 2;
    } else {
        return;
    }
    Cpu c;
    memset(&c, 0, sizeof(c));
    c.r0 = g_host_env; c.r1 = DUMMY_THIZ; c.r2 = (uint32_t)tx; c.r3 = (uint32_t)ty;
    c.sp = MAIN_STACK_TOP - 8u;
    st4(g_mem, c.sp, (uint32_t)tid);
    c.lr = 0xDEADBEE0u;
    call_target(&c, g_mem, is_down ? FN_TOUCH_PRESSED : FN_TOUCH_RELEASED);
}

void controls_emit_steer_tilt(float steer_norm, int sens_0_100) {
    if (!g_host_env || !g_mem) return;
    float abs_s = steer_norm < 0.0f ? -steer_norm : steer_norm;
    float sens_scale = 0.55f + ((float)sens_0_100 / 100.0f) * 0.90f;
    float ax = -7.0f + abs_s * 1.2f;
    float ay = steer_norm * 6.0f * sens_scale;
    float az = -9.81f;
    uint32_t uax, uay, uaz;
    memcpy(&uax, &ax, 4);
    memcpy(&uay, &ay, 4);
    memcpy(&uaz, &az, 4);
    Cpu c;
    memset(&c, 0, sizeof(c));
    c.r0 = g_host_env;
    c.r1 = DUMMY_THIZ;
    c.r2 = uax;
    c.r3 = uay;
    c.sp = MAIN_STACK_TOP - 8u;
    st4(g_mem, c.sp, uaz);
    c.lr = 0xDEADBEE0u;
    call_target(&c, g_mem, FN_NATIVE_ACCEL);
}

static jmp_buf g_fault_jmp;
static int g_fault_armed = 0;
static DWORD g_fault_tid = 0;
static uint32_t g_fault_addr = 0;
static int g_fault_kind = 0;
static volatile int g_crash_frame = -1;

static void crash_log_append_hdr(const char *tag, uint32_t a, int b) {
    DWORD tid = GetCurrentThreadId();
    fprintf(stderr, "%s addr=0x%08x kind=%d tid=%lu frame=%d\n",
            tag, a, b, (unsigned long)tid, g_crash_frame);
    guest_dump_call_ring();
    if (GetFileAttributesA("build") != INVALID_FILE_ATTRIBUTES &&
        freopen(CRASH_LOG_PATH, "a", stderr)) {
        fprintf(stderr, "=== %s addr=0x%08x kind=%d tid=%lu frame=%d ===\n",
                tag, a, b, (unsigned long)tid, g_crash_frame);
        guest_dump_call_ring();
        fflush(stderr);
    }
}

static LONG WINAPI unhandled_seh_filter(EXCEPTION_POINTERS *ep) {
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    void *addr = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : NULL;
    DWORD tid = GetCurrentThreadId();
    uint64_t rip = (ep && ep->ContextRecord) ? (uint64_t)ep->ContextRecord->Rip : 0;
    uint64_t rsp = (ep && ep->ContextRecord) ? (uint64_t)ep->ContextRecord->Rsp : 0;
    fprintf(stderr, "FATAL SEH code=0x%08lx excAddr=%p rip=0x%llx rsp=0x%llx tid=%lu frame=%d\n",
            (unsigned long)code, addr, (unsigned long long)rip, (unsigned long long)rsp,
            (unsigned long)tid, g_crash_frame);
    return EXCEPTION_EXECUTE_HANDLER;
}

void guest_fault(uint32_t addr, int write) {
    if (g_fault_armed && GetCurrentThreadId() == g_fault_tid) {
        g_fault_addr = addr;
        g_fault_kind = write;
        longjmp(g_fault_jmp, 1);
    }
    crash_log_append_hdr("FATAL guest_fault", addr, write);
    exit(2);
}

static uint32_t load_init_array(uint32_t *out, uint32_t max_n) {
    uint32_t n = INIT_ARRAY_COUNT;
    if (n > max_n) n = max_n;
    for (uint32_t i = 0; i < n; i++) {
        out[i] = ld4(g_mem, INIT_ARRAY_ADDR + i * 4u);
    }
    return n;
}

static void run_guest(Cpu *c, uint32_t addr) {
    c->lr = 0xDEADBEE0u;
    c->sp = MAIN_STACK_TOP;
    c->TB = addr & 1u;
    call_target(c, g_mem, addr);
}

static void ensure_install_cwd(void) {
#ifdef _WIN32
    if (GetFileAttributesA(EDITION_GUEST_BIN) != INVALID_FILE_ATTRIBUTES) {
        return;
    }
    if (GetFileAttributesA(EDITION_GUEST_FALLBACK) != INVALID_FILE_ATTRIBUTES) {
        if (GetFileAttributesA(EDITION_GAMEDATA_PARENT) != INVALID_FILE_ATTRIBUTES ||
            GetFileAttributesA(EDITION_APK_PARENT) != INVALID_FILE_ATTRIBUTES) {
            SetCurrentDirectoryA("..");
        }
        return;
    }
    char exe[MAX_PATH];
    DWORD len = GetModuleFileNameA(NULL, exe, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return;
    char *slash = strrchr(exe, '\\');
    if (!slash) slash = strrchr(exe, '/');
    if (slash) *slash = '\0';
    char probe[MAX_PATH + 64];
    snprintf(probe, sizeof(probe), "%s\\%s", exe, EDITION_GUEST_FALLBACK);
    if (GetFileAttributesA(probe) != INVALID_FILE_ATTRIBUTES) {
        SetCurrentDirectoryA(exe);
        return;
    }
    char *parent = strrchr(exe, '\\');
    if (!parent) parent = strrchr(exe, '/');
    if (parent) {
        *parent = '\0';
        snprintf(probe, sizeof(probe), "%s\\%s", exe, EDITION_GUEST_BIN);
        if (GetFileAttributesA(probe) != INVALID_FILE_ATTRIBUTES) {
            SetCurrentDirectoryA(exe);
        }
    }
#endif
}

static void enable_debug_logging(void) {
#ifdef _WIN32
    char path[MAX_PATH + 64];
    snprintf(path, sizeof(path), "asphalt5_%s_debug.log", EDITION_NAME);
    if (freopen(path, "w", stderr) != NULL) {
        setvbuf(stderr, NULL, _IONBF, 0);
        freopen(path, "a", stdout);
        setvbuf(stdout, NULL, _IONBF, 0);
        fprintf(stderr, "debug: Asphalt 5 %s debug log started\n", EDITION_NAME);
    }
#endif
}

int main(int argc, char **argv) {
    SetUnhandledExceptionFilter(unhandled_seh_filter);
    ensure_install_cwd();

    int want_debug_log = 0;
    const char *env_dbg = getenv("ASPHALT5_DEBUG_LOG");
    if (env_dbg && *env_dbg && strcmp(env_dbg, "0") != 0) want_debug_log = 1;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--debug-log") == 0 || strcmp(argv[i], "-debug-log") == 0) {
            want_debug_log = 1;
        }
    }
    if (want_debug_log) {
        enable_debug_logging();
    }
    video_init();
    if (!platform_init(1280, 720, EDITION_WIN_TITLE)) {
        fprintf(stderr, "host: platform_init failed\n");
        return 1;
    }
    resolution_init(EDITION_DESIGN_W, EDITION_DESIGN_H);
    platform_set_design_size(resolution_width(), resolution_height());

    if (!installer_ensure_gamedata_gl()) {
        fprintf(stderr, "host: game data unavailable or installation canceled\n");
        platform_shutdown();
        return 1;
    }

    g_mem = (uint8_t *)calloc(1, guest_mem_size);
    if (!g_mem) {
        fprintf(stderr, "host: out of memory allocating 512 MiB guest RAM\n");
        return 1;
    }
    FILE *f = fopen(EDITION_GUEST_BIN, "rb");
    if (!f) f = fopen(EDITION_GUEST_FALLBACK, "rb");
    if (!f) { perror(EDITION_GUEST_FALLBACK); return 1; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || (uint32_t)sz > guest_mem_size ||
        fread(g_mem, 1, (size_t)sz, f) != (size_t)sz) {
        fprintf(stderr, "host: failed to read %s\n", EDITION_GUEST_BIN);
        fclose(f);
        return 1;
    }
    fclose(f);

    guest_init_data(g_mem, guest_mem_size);
    java_bridge_init(g_mem, guest_mem_size);

    uint32_t ctors[256];
    uint32_t nctors = load_init_array(ctors, 256);
    g_fault_tid = GetCurrentThreadId();
    for (uint32_t i = 0; i < nctors; i++) {
        Cpu c;
        memset(&c, 0, sizeof(c));
        g_fault_armed = 1;
        if (setjmp(g_fault_jmp) == 0) {
            run_guest(&c, ctors[i]);
        } else {
            g_fault_armed = 0;
            fprintf(stderr, "CTOR[%u]=0x%08x faulted at 0x%08x (write=%d)\n",
                    i, ctors[i], g_fault_addr, g_fault_kind);
            return 1;
        }
        g_fault_armed = 0;
    }
    fprintf(stderr, "boot: %u static constructors OK\n", nctors);

    Cpu c;
    uint32_t env = java_bridge_env();
    g_host_env = env;
    controls_init();
    audio_win32_init();

#ifdef EDITION_324
    /* Call JNI_OnLoad(JavaVM*, NULL) so VoxEngine initializes its JavaVM pointer */
    memset(&c, 0, sizeof(c)); c.r0 = java_bridge_vm(); c.r1 = 0u;
    run_guest(&c, FN_JNI_ONLOAD);
#endif

    /* Matches Asphalt5Renderer.onSurfaceCreated */
    memset(&c, 0, sizeof(c)); c.r0 = env; c.r1 = DUMMY_THIZ;
    run_guest(&c, FN_GET_JNI_ENV);
    memset(&c, 0, sizeof(c)); c.r0 = env; c.r1 = DUMMY_THIZ; c.r2 = 0;
    run_guest(&c, FN_RESLOADER_INIT);
    memset(&c, 0, sizeof(c)); c.r0 = env; c.r1 = DUMMY_THIZ; c.r2 = 0;
    run_guest(&c, FN_MEDIAPLAYER_INIT);
    memset(&c, 0, sizeof(c)); c.r0 = env; c.r1 = DUMMY_THIZ; c.r2 = 0; c.r3 = 1;
    run_guest(&c, FN_ASPHALT5_INIT);

    /* Asphalt5Renderer.nativeInit(env, obj, IH=0, 1, width, height, lang=0) */
    int w = resolution_width(), h = resolution_height();
    memset(&c, 0, sizeof(c));
    c.r0 = env;
    c.r1 = DUMMY_THIZ;
    c.r2 = 0u; /* IH */
    c.r3 = 1u; /* flag */
    c.sp = MAIN_STACK_TOP - 16u;
    st4(g_mem, c.sp + 0u, (uint32_t)w);
    st4(g_mem, c.sp + 4u, (uint32_t)h);
    st4(g_mem, c.sp + 8u, 0u); /* eS = language */
#ifdef EDITION_324
    st4(g_mem, c.sp + 12u, 0u); /* bIsHTC / device quirk flag */
#endif
    c.lr = 0xDEADBEE0u;
    fprintf(stderr, "boot: calling Asphalt5Renderer_nativeInit(%d, %d)...\n", w, h);
    call_target(&c, g_mem, FN_RENDERER_INIT);
    fprintf(stderr, "boot: Asphalt5Renderer_nativeInit returned\n");

    memset(&c, 0, sizeof(c));
    c.r0 = env; c.r1 = DUMMY_THIZ; c.r2 = (uint32_t)w; c.r3 = (uint32_t)h;
    run_guest(&c, FN_RENDERER_RESIZE);

    memset(&c, 0, sizeof(c));
    c.r0 = env; c.r1 = DUMMY_THIZ;
    run_guest(&c, FN_NATIVE_RESUME);

    const char *max_frames_s = getenv("ASPHALT5_MAX_FRAMES");
    int max_frames = max_frames_s ? atoi(max_frames_s) : 0;
    int dump_frames = getenv("ASPHALT5_DUMP_FRAME") != NULL;
    const char *dump_every_s = getenv("ASPHALT5_DUMP_EVERY");
    int dump_every = dump_every_s ? atoi(dump_every_s) : 0;
    const char *auto_taps = getenv("ASPHALT5_AUTO_TAPS");
    const char *test_movie = getenv("ASPHALT5_TEST_MOVIE");
    int test_movie_fired = 0;
    int frame = 0;

    while (!platform_should_quit()) {
        g_crash_frame = frame;
        platform_poll();

        if (movie_win32_is_playing()) {
            int dx = 0, dy = 0, dd = 0;
            while (platform_take_pointer(&dx, &dy, &dd)) {}
            while (platform_take_game_key(&dx, &dy)) {}
            (void)platform_take_key();

            int skip_req = controls_poll_movie_skip();
            if (movie_win32_tick(skip_req)) {
                movie_win32_render(platform_width(), platform_height());
                platform_swap();
                frame++;
                if (max_frames > 0 && frame >= max_frames) break;
                continue;
            }
            (void)movie_win32_consume_completed();
            controls_clear_pressed_states();
            while (platform_take_pointer(&dx, &dy, &dd)) {}
            while (platform_take_game_key(&dx, &dy)) {}
            (void)platform_take_key();
            overrides_clear_movie_flag(g_mem);
            memset(&c, 0, sizeof(c));
            c.r0 = env; c.r1 = DUMMY_THIZ;
            run_guest(&c, FN_NATIVE_RESUME);
        }

        if (auto_taps) {
            const char *p = auto_taps;
            while (*p) {
                int tf = 0, tx = 0, ty = 0;
                if (sscanf(p, "%d:%d:%d", &tf, &tx, &ty) == 3) {
                    if (frame == tf) {
                        overrides_adjust_menu_touch(&tx, &ty);
                        memset(&c, 0, sizeof(c));
                        c.r0 = env; c.r1 = DUMMY_THIZ; c.r2 = (uint32_t)tx; c.r3 = (uint32_t)ty;
                        c.sp = MAIN_STACK_TOP - 8u; st4(g_mem, c.sp, 0u); c.lr = 0xDEADBEE0u;
                        call_target(&c, g_mem, FN_TOUCH_PRESSED);
                    } else if (frame == tf + 3) {
                        overrides_adjust_menu_touch(&tx, &ty);
                        memset(&c, 0, sizeof(c));
                        c.r0 = env; c.r1 = DUMMY_THIZ; c.r2 = (uint32_t)tx; c.r3 = (uint32_t)ty;
                        c.sp = MAIN_STACK_TOP - 8u; st4(g_mem, c.sp, 0u); c.lr = 0xDEADBEE0u;
                        call_target(&c, g_mem, FN_TOUCH_RELEASED);
                    }
                }
                const char *comma = strchr(p, ',');
                if (!comma) break;
                p = comma + 1;
            }
        }

        int x = 0, y = 0, down = 0;
        while (platform_take_pointer(&x, &y, &down)) {
            overrides_adjust_menu_touch(&x, &y);
            memset(&c, 0, sizeof(c));
            c.r0 = env; c.r1 = DUMMY_THIZ; c.r2 = (uint32_t)x; c.r3 = (uint32_t)y;
            c.sp = MAIN_STACK_TOP - 8u;
            st4(g_mem, c.sp, 0u);
            c.lr = 0xDEADBEE0u;
            if (down == 1)      call_target(&c, g_mem, FN_TOUCH_PRESSED);
            else if (down == 2) call_target(&c, g_mem, FN_TOUCH_MOVED);
            else                call_target(&c, g_mem, FN_TOUCH_RELEASED);
        }

        int code = 0, kdown = 0;
        while (platform_take_game_key(&code, &kdown)) {
            memset(&c, 0, sizeof(c));
            c.r0 = env; c.r1 = DUMMY_THIZ; c.r2 = (uint32_t)code;
            run_guest(&c, kdown ? FN_KEY_DOWN : FN_KEY_UP);
        }

        overrides_set_host_frame((uint32_t)frame);
        overrides_sync_frame_settings(g_mem);
        int in_ctrl_menu = overrides_in_ctrl_menu();
        controls_poll((!in_ctrl_menu && !controls_is_capturing()) ? 1 : 0, 1, 1u, in_ctrl_menu);

        memset(&c, 0, sizeof(c));
        c.r0 = env; c.r1 = DUMMY_THIZ;
        run_guest(&c, FN_RENDERER_RENDER);

        if (movie_win32_is_playing()) {
            (void)movie_win32_tick(0);
            movie_win32_render(platform_width(), platform_height());
        } else if (movie_win32_consume_completed()) {
            overrides_clear_movie_flag(g_mem);
            memset(&c, 0, sizeof(c));
            c.r0 = env; c.r1 = DUMMY_THIZ;
            run_guest(&c, FN_NATIVE_RESUME);
        }

#if FN_SET_STOP_ON_MUSIC != 0u
        {
            int done_id;
            while ((done_id = audio_win32_poll_completed_big()) >= 0) {
                Cpu dc;
                memset(&dc, 0, sizeof(dc));
                dc.r0 = (uint32_t)done_id;
                run_guest(&dc, FN_SET_STOP_ON_MUSIC);
            }
        }
#endif

        if (frame == 4) {
            memset(&c, 0, sizeof(c));
            c.r0 = env; c.r1 = DUMMY_THIZ;
            run_guest(&c, FN_NATIVE_RESUME);
        }

        if (dump_frames && ((dump_every > 0 && frame % dump_every == 0) ||
            frame == 5 || frame == 30 || frame == 100 || (max_frames > 0 && frame + 1 == max_frames))) {
            char ppm[128];
            snprintf(ppm, sizeof(ppm), "build/frame_%04d.ppm", frame);
            gl_bridge_dump_ppm(ppm, platform_width(), platform_height());
        }

        platform_swap();
        if (!test_movie_fired && test_movie && *test_movie && frame == 180) {
            test_movie_fired = 1;
            (void)movie_win32_play(test_movie);
        }
        frame++;
        if (max_frames > 0 && frame >= max_frames) break;
    }

    uint32_t draws = 0, texs = 0, comp = 0;
    gl_bridge_stats(&draws, &texs, &comp);
    fprintf(stderr, "stats: frames=%d glDraws=%u glTexImage2D=%u glCompressedTexImage2D=%u\n",
            frame, draws, texs, comp);

    movie_win32_shutdown();
    audio_win32_shutdown();
    platform_shutdown();
    return 0;
}
