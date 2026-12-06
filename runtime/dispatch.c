/*
 * O(1) two-level call dispatch table for translated ARMv7/Thumb-2 functions.
 *
 * Replaces the -O0 binary search, per-call override scan, and per-call MinGW
 * emutls ring buffer with a flat 2-level page directory compiled at -O3.
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "cpu.h"
#include "mem.h"
#include "edition.h"

typedef void (*FnPtr)(Cpu *c, uint8_t *mem);
typedef struct { uint32_t addr; FnPtr fn; } FnEntry;

extern const uint32_t k_plt_start;
extern const uint32_t k_plt_end;
extern const uint32_t k_func_count;
extern const FnEntry k_funcs[];

void call_import(Cpu *c, uint8_t *mem, uint32_t plt);
int  java_bridge_is_stub(uint32_t target);
int  java_bridge_dispatch(Cpu *c, uint8_t *mem, uint32_t target);

#ifndef M2_BOOT_STUB
int call_override(Cpu *c, uint8_t *mem, uint32_t target);
#endif

/*
 * Each page covers 16 KiB of guest code address space (8192 halfword slots).
 * 4096 directory entries cover 0x00000000 .. 0x03FFFFFF (64 MiB).
 */
#define DISPATCH_DIR_SHIFT 14u
#define DISPATCH_PAGE_SLOTS 8192u
#define DISPATCH_SLOT_MASK (DISPATCH_PAGE_SLOTS - 1u)
#define DISPATCH_DIR_SIZE  4096u

static FnPtr *g_fn_dir[DISPATCH_DIR_SIZE];
static volatile LONG g_dispatch_init_state = 0; /* 0 = uninit, 1 = building, 2 = ready */

static FnPtr lookup_fn_bsearch(uint32_t addr) {
    size_t lo = 0, hi = (size_t)k_func_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint32_t a = k_funcs[mid].addr;
        if (addr < a) hi = mid;
        else if (addr > a) lo = mid + 1;
        else return k_funcs[mid].fn;
    }
    return NULL;
}

static void dir_set(uint32_t key, FnPtr fn) {
    uint32_t dir_idx = key >> DISPATCH_DIR_SHIFT;
    if (dir_idx >= DISPATCH_DIR_SIZE) return;
    FnPtr *page = g_fn_dir[dir_idx];
    if (!page) {
        page = (FnPtr *)calloc(DISPATCH_PAGE_SLOTS, sizeof(FnPtr));
        if (!page) return;
        g_fn_dir[dir_idx] = page;
    }
    page[(key >> 1) & DISPATCH_SLOT_MASK] = fn;
}

#ifndef M2_BOOT_STUB
#define DEF_OV_WRAP(name, addr) \
    static FnPtr g_orig_##name = NULL; \
    static void ov_##name(Cpu *c, uint8_t *mem) { \
        if (call_override(c, mem, (addr))) return; \
        if (g_orig_##name) { g_orig_##name(c, mem); return; } \
        guest_fault((addr), 2); \
    }

DEF_OV_WRAP(trailer_create,    FN_TRAILER_CREATE)
DEF_OV_WRAP(cmatrix_mult,      FN_CMATRIX_MULT)
DEF_OV_WRAP(cmatrix_premult,   FN_CMATRIX_PREMULT)
DEF_OV_WRAP(cmatrix_setmult,   FN_CMATRIX_SETMULT)
DEF_OV_WRAP(car_update_lod,    FN_CAR_UPDATE_LOD)
DEF_OV_WRAP(scene_sort_obj,    FN_SCENE_SORT_OBJECTS)
DEF_OV_WRAP(static_is_vis2,    FN_STATIC_IS_VISIBLE2)
DEF_OV_WRAP(lib3d_enable_fog,  FN_LIB3D_ENABLE_FOG)
DEF_OV_WRAP(lib3d_set_fog_int, FN_LIB3D_SET_FOG_INT)
DEF_OV_WRAP(cmatrix_set_persp, FN_CMATRIX_SET_PERSP)
DEF_OV_WRAP(ctrl_apply,        FN_CTRL_APPLY_SETTINGS)
DEF_OV_WRAP(ctrl_do_action,    FN_CTRL_DO_ACTION)
DEF_OV_WRAP(ctrl_get_menu_str, FN_CTRL_GET_MENU_STR)
DEF_OV_WRAP(ctrl_render,       FN_CTRL_RENDER)
DEF_OV_WRAP(ctrl_update,       FN_CTRL_UPDATE)
DEF_OV_WRAP(vid_apply,         FN_VID_APPLY_SETTINGS)
DEF_OV_WRAP(vid_do_action,     FN_VID_DO_ACTION)
DEF_OV_WRAP(vid_render,        FN_VID_RENDER)
DEF_OV_WRAP(vid_get_menu_str,  FN_VID_GET_MENU_STR)
DEF_OV_WRAP(scene_update_cam,  FN_SCENE_UPDATE_CAMERA)
#ifdef EDITION_324
DEF_OV_WRAP(vox_is_done,       FN_VOX_EMITTER_IS_DONE)
#endif
#ifdef EDITION_WVGA_854
DEF_OV_WRAP(sprite_paint_frm,  FN_SPRITE_PAINT_FRAME)
DEF_OV_WRAP(lib3d_paint_2d,    FN_LIB3D_PAINT_2D_MOD)
#endif

void call_original_target(Cpu *c, uint8_t *mem, uint32_t target) {
    FnPtr fn = lookup_fn_bsearch(target & ~1u);
    if (fn) {
        c->TB = target & 1u;
        fn(c, mem);
        return;
    }
    if (target == 0u) {
        fprintf(stderr, "CALL ZERO: r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x r5=%08x sp=%08x lr=%08x\n",
                c->r0, c->r1, c->r2, c->r3, c->r4, c->r5, c->sp, c->lr);
    }
    guest_fault(target, 2);
}

static void install_overrides(void) {
#define INSTALL_OV(name, addr) do { \
    g_orig_##name = lookup_fn_bsearch(addr); \
    dir_set((addr), ov_##name); \
} while (0)
    INSTALL_OV(trailer_create,    FN_TRAILER_CREATE);
    INSTALL_OV(cmatrix_mult,      FN_CMATRIX_MULT);
    INSTALL_OV(cmatrix_premult,   FN_CMATRIX_PREMULT);
    INSTALL_OV(cmatrix_setmult,   FN_CMATRIX_SETMULT);
    INSTALL_OV(car_update_lod,    FN_CAR_UPDATE_LOD);
    INSTALL_OV(scene_sort_obj,    FN_SCENE_SORT_OBJECTS);
    INSTALL_OV(static_is_vis2,    FN_STATIC_IS_VISIBLE2);
    INSTALL_OV(lib3d_enable_fog,  FN_LIB3D_ENABLE_FOG);
    INSTALL_OV(lib3d_set_fog_int, FN_LIB3D_SET_FOG_INT);
    INSTALL_OV(cmatrix_set_persp, FN_CMATRIX_SET_PERSP);
    INSTALL_OV(ctrl_apply,        FN_CTRL_APPLY_SETTINGS);
    INSTALL_OV(ctrl_do_action,    FN_CTRL_DO_ACTION);
    INSTALL_OV(ctrl_get_menu_str, FN_CTRL_GET_MENU_STR);
    INSTALL_OV(ctrl_render,       FN_CTRL_RENDER);
    INSTALL_OV(ctrl_update,       FN_CTRL_UPDATE);
    INSTALL_OV(vid_apply,         FN_VID_APPLY_SETTINGS);
    INSTALL_OV(vid_do_action,     FN_VID_DO_ACTION);
    INSTALL_OV(vid_render,        FN_VID_RENDER);
    INSTALL_OV(vid_get_menu_str,  FN_VID_GET_MENU_STR);
    INSTALL_OV(scene_update_cam,  FN_SCENE_UPDATE_CAMERA);
#ifdef EDITION_324
    INSTALL_OV(vox_is_done,       FN_VOX_EMITTER_IS_DONE);
#endif
#ifdef EDITION_WVGA_854
    INSTALL_OV(sprite_paint_frm,  FN_SPRITE_PAINT_FRAME);
    INSTALL_OV(lib3d_paint_2d,    FN_LIB3D_PAINT_2D_MOD);
#endif
#undef INSTALL_OV
}
#endif

static void dispatch_ensure_init(void) {
#ifdef _WIN32
    if (g_dispatch_init_state == 2) return;
    if (InterlockedCompareExchange(&g_dispatch_init_state, 1, 0) == 0) {
        for (uint32_t i = 0; i < k_func_count; i++) {
            dir_set(k_funcs[i].addr & ~1u, k_funcs[i].fn);
        }
#ifndef M2_BOOT_STUB
        install_overrides();
#endif
        InterlockedExchange(&g_dispatch_init_state, 2);
    } else {
        while (g_dispatch_init_state != 2) {
            SwitchToThread();
        }
    }
#else
    if (g_dispatch_init_state != 2) {
        for (uint32_t i = 0; i < k_func_count; i++) {
            dir_set(k_funcs[i].addr & ~1u, k_funcs[i].fn);
        }
#ifndef M2_BOOT_STUB
        install_overrides();
#endif
        g_dispatch_init_state = 2;
    }
#endif
}

static uint32_t g_call_ring[16];
static uint32_t g_call_ring_idx = 0;

void guest_dump_call_ring(void) {
    fprintf(stderr, "last 16 calls:");
    for (uint32_t i = 0; i < 16u; i++) {
        uint32_t idx = (g_call_ring_idx - 16u + i) & 15u;
        if (g_call_ring[idx]) fprintf(stderr, " 0x%06x", g_call_ring[idx]);
    }
    fprintf(stderr, "\n");
}

static __attribute__((noinline)) void call_target_slow(Cpu *c, uint8_t *mem, uint32_t target, uint32_t key) {
    if (key == 0xDEADBEE0u) return;
    if (g_dispatch_init_state != 2) {
        dispatch_ensure_init();
        uint32_t dir_idx = key >> DISPATCH_DIR_SHIFT;
        if (dir_idx < DISPATCH_DIR_SIZE) {
            FnPtr *page = g_fn_dir[dir_idx];
            if (page) {
                FnPtr fn = page[(key >> 1) & DISPATCH_SLOT_MASK];
                if (fn) {
                    c->TB = target & 1u;
                    fn(c, mem);
                    return;
                }
            }
        }
    }
    if (java_bridge_is_stub(key)) {
        java_bridge_dispatch(c, mem, key);
        return;
    }
#ifndef M2_BOOT_STUB
    if (call_override(c, mem, key)) return;
#endif
    FnPtr fn = lookup_fn_bsearch(key);
    if (fn) {
        c->TB = target & 1u;
        fn(c, mem);
        return;
    }
    if (key == 0u) {
        fprintf(stderr, "CALL ZERO: r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x r5=%08x sp=%08x lr=%08x mem0=%08x\n",
                c->r0, c->r1, c->r2, c->r3, c->r4, c->r5, c->sp, c->lr, ld4(mem, 0));
    }
    guest_fault(target, 2);
}

void call_target(Cpu *c, uint8_t *mem, uint32_t target) {
    uint32_t key = target & ~1u;
    g_call_ring[g_call_ring_idx++ & 15u] = key;
#ifndef EDITION_WVGA_854
    if (key == 0x07e810u || key == 0x085100u || key == 0x0df138u) {
        fprintf(stderr, "TRACE call 0x%06x (r0=0x%08x r1=0x%08x)\n", key, c->r0, c->r1);
    }
#endif
    if ((uint32_t)(key - k_plt_start) < (k_plt_end - k_plt_start)) {
        call_import(c, mem, key);
        return;
    }
    if (__builtin_expect(g_dispatch_init_state == 2, 1)) {
        uint32_t dir_idx = key >> DISPATCH_DIR_SHIFT;
        if (__builtin_expect(dir_idx < DISPATCH_DIR_SIZE, 1)) {
            FnPtr *page = g_fn_dir[dir_idx];
            if (__builtin_expect(page != NULL, 1)) {
                FnPtr fn = page[(key >> 1) & DISPATCH_SLOT_MASK];
                if (__builtin_expect(fn != NULL, 1)) {
                    c->TB = target & 1u;
                    fn(c, mem);
                    return;
                }
            }
        }
    }
    call_target_slow(c, mem, target, key);
}

void call_indirect(Cpu *c, uint8_t *mem, uint32_t target) {
    call_target(c, mem, target);
}
