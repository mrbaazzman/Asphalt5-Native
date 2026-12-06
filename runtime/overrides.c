/*
 * Targeted native hooks for Asphalt 5 HD 3.3.7:
 *   - Skip Android MyVideoView intro trailer (GS_TrailerMovie::Create)
 *   - Exact 4x4 VFP vector-mode matrix ops (CMatrix::Mult / PreMult / SetMult)
 *   - PC Draw Distance, Fog Scaling/Toggle, & Car LOD 0 Ultra quality hooks
 *   - Native Win32 PC Controls menu (GS_CarOptionsControlMenu)
 *   - Native Win32 PC Video menu (GS_VisualOptionsMenu)
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu.h"
#include "mem.h"
#include "edition.h"
#include "controls.h"
#include "video.h"
#include "platform.h"
#include "movie_win32.h"

void call_target(Cpu *c, uint8_t *mem, uint32_t target);
void call_original_target(Cpu *c, uint8_t *mem, uint32_t target);
void gl_reapply_aniso(void);

/* Scratch block in 512 MiB guest RAM above JNI bridge (0x0B90000..0x0B9A000) */
#define PC_CTRL_ITEMS_ADDR       0x00B9A000u  /* up to 16 MenuItem structs * 24B */
#define PC_CTRL_STRS_ADDR        0x00B9A200u  /* 10 UTF-16LE strings * 256B */
#define PC_MENU_STATUS_ADDR      0x00B9AC00u  /* UTF-16LE footer status string */
#define PC_VID_ITEMS_ADDR        0x00B9AE00u  /* up to 16 MenuItem structs * 24B */
#define PC_VID_STRS_ADDR         0x00B9B000u  /* 10 UTF-16LE strings * 256B */

#define PC_BTN_COUNT             10u
#define PC_CTRL_STR_BASE         0x9000u
#define PC_VID_STR_BASE          0x9100u
#define STR_ID_BACK              0x04bdu

static uint32_t g_host_frame_tick = 0u;
static uint32_t g_ctrl_active_tick = 0u;
static int      g_ctrl_ever_seen = 0;
static uint32_t g_vid_active_tick = 0u;
static int      g_vid_ever_seen = 0;
static int      g_pc_grid_ingame = 0;
#ifdef EDITION_WVGA_854
static int      g_pc_menu_item_pass = 0;
static int      g_pc_btn_scale_bg   = 0;
static int32_t  g_pc_btn_anchor_x   = 0;
#endif

void overrides_set_host_frame(uint32_t frame) {
    g_host_frame_tick = frame;
}

int overrides_in_ctrl_menu(void) {
    if (!g_ctrl_ever_seen) return 0;
    return (g_host_frame_tick - g_ctrl_active_tick) <= 2u ? 1 : 0;
}

void overrides_adjust_menu_touch(int *px, int *py) {
#ifdef EDITION_324
    int in_ctrl = g_ctrl_ever_seen && ((g_host_frame_tick - g_ctrl_active_tick) <= 2u);
    int in_vid  = g_vid_ever_seen  && ((g_host_frame_tick - g_vid_active_tick) <= 2u);
    if ((!in_ctrl && !in_vid) || !px || !py) return;
    int x = *px, y = *py;
    int ingame = g_pc_grid_ingame;
    int cx0 = ingame ? (140 + 93) : (97 + 93);
    int cx1 = ingame ? (528 + 93) : (447 + 93);
    static const int k_y_rows[5] = { 92, 162, 232, 302, 372 };
    for (int r = 0; r < 5; r++) {
        int by = (k_y_rows[r] * EDITION_DESIGN_H) / 600;
        if (y >= by - 1 && y <= by + 54) {
            if (x >= cx0 - 155 && x <= cx0 + 155) { *px = cx0; return; }
            if (x >= cx1 - 155 && x <= cx1 + 155) { *px = cx1; return; }
        }
    }
    if (ingame) {
        int by = (455 * EDITION_DESIGN_H) / 600;
        if (y >= by - 1 && y <= by + 54 && x >= 427 - 155 && x <= 427 + 155) {
            *px = 427;
        }
    }
#else
    (void)px; (void)py;
#endif
}

static uint32_t call_guest_sub(Cpu *parent, uint8_t *mem, uint32_t target,
                               uint32_t r0, uint32_t r1, uint32_t r2, uint32_t r3,
                               const uint32_t *stack_args, uint32_t n_stack) {
    Cpu sub;
    memset(&sub, 0, sizeof(sub));
    uint32_t sp = (parent->sp - n_stack * 4u) & ~7u;
    for (uint32_t i = 0; i < n_stack; i++) {
        st4(mem, sp + i * 4u, stack_args[i]);
    }
    sub.sp = sp;
    sub.r0 = r0;
    sub.r1 = r1;
    sub.r2 = r2;
    sub.r3 = r3;
    sub.lr = 0xDEADBEE0u;
    call_target(&sub, mem, target);
    return sub.r0;
}

static inline float u32_as_f32(uint32_t bits) {
    float f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

static inline uint32_t f32_as_u32(float f) {
    uint32_t bits;
    memcpy(&bits, &f, sizeof(bits));
    return bits;
}

static void mat4_mul(uint8_t *mem, uint32_t dst_addr, uint32_t lhs_addr, uint32_t rhs_addr) {
    float L[16], R[16], O[16];
    memcpy(L, mem + lhs_addr, sizeof(L));
    memcpy(R, mem + rhs_addr, sizeof(R));
    for (int col = 0; col < 4; col++) {
        for (int row = 0; row < 4; row++) {
            O[col * 4 + row] = L[0 + row] * R[col * 4 + 0]
                             + L[4 + row] * R[col * 4 + 1]
                             + L[8 + row] * R[col * 4 + 2]
                             + L[12 + row] * R[col * 4 + 3];
        }
    }
    memcpy(mem + dst_addr, O, sizeof(O));
}

static int s_in_scene_update_camera = 0;

static void sync_cgamesettings(uint8_t *mem) {
    if ((ld4(mem, ADDR_CGS_GUARD) & 1u) != 0u) {
        if (!s_in_scene_update_camera) {
            mem[ADDR_CGS_INSTANCE + 0x04u] = 1u; /* Accelerometer tilt mode for PC steering */
        }
        mem[ADDR_CGS_INSTANCE + 0x0cu] = controls_get_auto_accel() ? 1u : 0u;
    }
}

void overrides_sync_frame_settings(uint8_t *mem) {
    if (!mem) return;
    sync_cgamesettings(mem);
}

static const PcAction k_btn_actions[6] = {
    PC_ACT_THROTTLE,
    PC_ACT_BRAKE,
    PC_ACT_STEER_LEFT,
    PC_ACT_STEER_RIGHT,
    PC_ACT_NITRO,
    PC_ACT_PAUSE
};

static void format_pc_ctrl_text(uint32_t idx, char *out, int cap) {
    if (idx < 6u) {
        controls_format_button_label(k_btn_actions[idx], out, cap);
        return;
    }
    switch (idx) {
    case 6u:
        snprintf(out, (size_t)cap, "AUTO ACCEL: %s", controls_get_auto_accel() ? "ON" : "OFF");
        break;
    case 7u:
        snprintf(out, (size_t)cap, "DEADZONE: %d%%", controls_get_deadzone());
        break;
    case 8u:
        snprintf(out, (size_t)cap, "SENSITIVITY: %d%%", controls_get_sensitivity());
        break;
    case 9u:
    default:
        snprintf(out, (size_t)cap, "RESET DEFAULTS");
        break;
    }
}

static void format_pc_vid_text(uint8_t *mem, uint32_t idx, char *out, int cap) {
    switch (idx) {
    case 0u:
        snprintf(out, (size_t)cap, "RES: %s", video_res_label());
        break;
    case 1u:
        snprintf(out, (size_t)cap, "DISPLAY: %s", video_get_fullscreen() ? "FULLSCREEN" : "WINDOWED");
        break;
    case 2u:
        snprintf(out, (size_t)cap, "FPS LIMIT: %s", video_fps_label());
        break;
    case 3u:
        snprintf(out, (size_t)cap, "DRAW DIST: %s", video_draw_dist_label());
        break;
    case 4u:
        snprintf(out, (size_t)cap, "QUALITY: %s", video_quality_label());
        break;
    case 5u:
        snprintf(out, (size_t)cap, "FOG: %s", video_fog_label());
        break;
    case 6u:
        if (video_get_aniso() > 1) {
            snprintf(out, (size_t)cap, "ANISO: %dX", video_get_aniso());
        } else {
            snprintf(out, (size_t)cap, "ANISO: OFF");
        }
        break;
    case 7u:
        if (video_get_msaa() > 0) {
            snprintf(out, (size_t)cap, "MSAA: %dX", video_get_msaa());
        } else {
            snprintf(out, (size_t)cap, "MSAA: OFF");
        }
        break;
    case 8u: {
        uint32_t mph = ((ld4(mem, ADDR_CGS_GUARD) & 1u) != 0u)
                       ? ld4(mem, ADDR_CGS_INSTANCE + 0x34u) : 0u;
        snprintf(out, (size_t)cap, "UNITS: %s", mph ? "MPH" : "KMH");
        break;
    }
    case 9u:
    default:
        snprintf(out, (size_t)cap, "RESET DEFAULTS");
        break;
    }
}

static uint32_t write_utf16_ascii(uint8_t *mem, uint32_t addr, const char *s, int max_chars) {
    int i = 0;
    for (; s[i] && i + 1 < max_chars; i++) {
        uint16_t ch = (uint8_t)s[i];
        mem[addr + (uint32_t)i * 2u + 0u] = (uint8_t)(ch & 0xFFu);
        mem[addr + (uint32_t)i * 2u + 1u] = (uint8_t)((ch >> 8) & 0xFFu);
    }
    mem[addr + (uint32_t)i * 2u + 0u] = 0u;
    mem[addr + (uint32_t)i * 2u + 1u] = 0u;
    return addr;
}

static int menu_is_ingame(uint8_t *mem, uint32_t this_ptr) {
    uint32_t game = ld4(mem, this_ptr + 0x0cu);
    return game ? (mem[game + 0x1c0cu] != 0u) : 0;
}

static void clear_pc_menu_focus(uint8_t *mem, uint32_t this_ptr) {
    st4(mem, this_ptr + (MENU_OFF_HOVER_ITEM - 4u), 0xFFFFFFFFu);
    st4(mem, this_ptr + MENU_OFF_HOVER_ITEM, 0xFFFFFFFFu);
    st4(mem, this_ptr + MENU_OFF_SEL_ITEM, 0xFFFFFFFFu);
}

static void setup_pc_menu_grid(Cpu *c, uint8_t *mem, uint32_t this_ptr,
                               uint32_t items_addr, uint32_t str_base, int ingame) {
    uint32_t slot_base = ingame ? 0u : ld4(mem, this_ptr + MENU_OFF_N_BAR);
#ifdef EDITION_324
    int32_t x_left  = ingame ? 140 :  97;
    int32_t x_right = ingame ? 528 : 447;
#elif defined(EDITION_341)
    int32_t x_left  = ingame ?  70 :   2;
    int32_t x_right = ingame ? 426 : 338;
#else
    int32_t x_left  = ingame ?  95 :  30;
    int32_t x_right = ingame ? 525 : 460;
#endif
    static const int32_t k_y_rows[5] = { 92, 162, 232, 302, 372 };

    for (uint32_t i = 0; i < PC_BTN_COUNT; i++) {
        uint32_t item = items_addr + i * 24u;
        int32_t bx = (i & 1u) ? x_right : x_left;
        int32_t by = (k_y_rows[i / 2u] * EDITION_DESIGN_H) / 600;
        st4(mem, item + 0x00u, slot_base + i);
        st4(mem, item + 0x04u, str_base + i);
        st4(mem, item + 0x08u, 0xc00021c2u);
        st4(mem, item + 0x0cu, (uint32_t)bx);
        st4(mem, item + 0x10u, (uint32_t)by);
        st4(mem, item + 0x14u, 0x00000201u);
    }

    uint32_t total = PC_BTN_COUNT;
    if (ingame) {
        uint32_t back = items_addr + PC_BTN_COUNT * 24u;
#ifdef EDITION_324
        int32_t back_x = 334; /* 427 - 93: dead-centered at 854/2 */
#else
        int32_t back_x = (310 * EDITION_DESIGN_W) / 1024;
#endif
        st4(mem, back + 0x00u, slot_base + PC_BTN_COUNT);
        st4(mem, back + 0x04u, STR_ID_BACK);
        st4(mem, back + 0x08u, 0xc00021c2u);
        st4(mem, back + 0x0cu, (uint32_t)back_x);
        st4(mem, back + 0x10u, (uint32_t)((455 * EDITION_DESIGN_H) / 600));
        st4(mem, back + 0x14u, 0x00000201u);
        total++;
    }

    st4(mem, this_ptr + MENU_OFF_N_ITEMS, total);
    st4(mem, this_ptr + MENU_OFF_ITEMS, items_addr);
    st4(mem, this_ptr + MENU_OFF_BAR_MODE, 0u);
    clear_pc_menu_focus(mem, this_ptr);
    mem[this_ptr + MENU_OFF_RENDER_FLAG1] = 0u;
    call_guest_sub(c, mem, FN_MAINMENU_UPD_LIST_POS,
                   this_ptr, items_addr, total, 0u, NULL, 0u);
}

static void render_pc_menu_grid(Cpu *c, uint8_t *mem, uint32_t this_ptr,
                                 int ingame, const char *status_line) {
    uint32_t vis = call_guest_sub(c, mem, FN_MAINMENU_RENDER_BG,
                                  this_ptr, 0u, 0u, 0u, NULL, 0u);
    if (!vis) return;

    st4(mem, this_ptr + MENU_OFF_RENDER_FLAG0, 0u);
    uint32_t count = ld4(mem, this_ptr + MENU_OFF_N_ITEMS);
#ifdef EDITION_WVGA_854
    g_pc_menu_item_pass = 1;
#endif
    for (uint32_t i = 0; i < count; i++) {
        call_guest_sub(c, mem, FN_MAINMENU_RENDER_ITEM,
                       this_ptr, i, 0u, 0u, NULL, 0u);
    }
#ifdef EDITION_WVGA_854
    g_pc_menu_item_pass = 0;
#endif

    uint32_t font_spr = ld4(mem, this_ptr + 0xa8u);
    if (font_spr && status_line && *status_line) {
        write_utf16_ascii(mem, PC_MENU_STATUS_ADDR, status_line, 158);
        uint32_t sargs[2] = { 0x11u, 0u };
        uint32_t sx = (uint32_t)(((ingame ? 512 : 447) * EDITION_DESIGN_W) / 1024);
        uint32_t sy = (uint32_t)(((ingame ? 535 : 475) * EDITION_DESIGN_H) / 600);
        call_guest_sub(c, mem, FN_SPRITE_DRAW_STR_W,
                       font_spr, PC_MENU_STATUS_ADDR, sx, sy, sargs, 2u);
    }

    if (!ingame) {
        call_guest_sub(c, mem, FN_MAINMENU_RENDER_BAR,
                       this_ptr, 0u, 0u, 0u, NULL, 0u);
    }
    call_guest_sub(c, mem, FN_MAINMENU_RENDER_TITLE,
                   this_ptr, 0u, 0u, 0u, NULL, 0u);
}

static int lookup_pc_btn_index(uint8_t *mem, uint32_t this_ptr, uint32_t slot_id,
                               uint32_t str_base, uint32_t *out_btn) {
    if (ld4(mem, this_ptr + MENU_OFF_ACTIVE) != 1u) return 0;
    uint32_t n_bar  = ld4(mem, this_ptr + MENU_OFF_N_BAR);
    uint32_t n_menu = ld4(mem, this_ptr + MENU_OFF_N_ITEMS);
    if (slot_id < n_bar || slot_id >= n_bar + n_menu) return 0;
    uint32_t idx = slot_id - n_bar;
    uint32_t items = ld4(mem, this_ptr + MENU_OFF_ITEMS);
    uint32_t str_id = ld4(mem, items + idx * 24u + 4u);
    if (str_id >= str_base && str_id < str_base + PC_BTN_COUNT) {
        *out_btn = str_id - str_base;
        return 1;
    }
    return 0;
}

static uint32_t g_movie_game_ptr = 0;

void overrides_clear_movie_flag(uint8_t *mem) {
    if (!mem) return;
    uint32_t gp = g_movie_game_ptr ? g_movie_game_ptr : 0x02000008u;
    if (guest_ok(gp + 0x1d72u, 1u)) {
        mem[gp + 0x1d72u] = 0u;
    }
}

int call_override(Cpu *c, uint8_t *mem, uint32_t target) {
    if (target == FN_TRAILER_CREATE) {
        call_original_target(c, mem, target);
#ifdef EDITION_324
        uint32_t cand = c->r2;
#else
        uint32_t cand = c->r1;
#endif
        if (cand >= 0x01000000u && guest_ok(cand + 0x1d72u, 1u) && mem[cand + 0x1d72u] == 1u) {
            g_movie_game_ptr = cand;
        } else {
            g_movie_game_ptr = 0x02000008u;
        }
        if (!movie_win32_is_playing()) {
            overrides_clear_movie_flag(mem);
        }
        return 1;
    }
    if (target == FN_CMATRIX_MULT) {
        mat4_mul(mem, c->r0, c->r1, c->r0);
        return 1;
    }
    if (target == FN_CMATRIX_PREMULT) {
        mat4_mul(mem, c->r0, c->r0, c->r1);
        return 1;
    }
    if (target == FN_CMATRIX_SETMULT) {
        mat4_mul(mem, c->r0, c->r2, c->r1);
        return 1;
    }

    /* ---------------- PC Draw Distance, Fog & Car LOD Ultra Hooks ---------------- */
    if (target == FN_CMATRIX_SET_PERSP) {
        float far_clip = u32_as_f32(ld4(mem, c->sp));
        float mult = video_get_far_clip_mult();
        if (far_clip >= 5000.0f && mult > 1.01f) {
            st4(mem, c->sp, f32_as_u32(far_clip * mult));
        }
        call_original_target(c, mem, FN_CMATRIX_SET_PERSP);
        return 1;
    }
    if (target == FN_LIB3D_ENABLE_FOG) {
        if (video_get_fog_mode() == VIDEO_FOG_OFF) {
            call_original_target(c, mem, FN_LIB3D_DISABLE_FOG);
            return 1;
        }
        call_original_target(c, mem, FN_LIB3D_ENABLE_FOG);
        return 1;
    }
    if (target == FN_LIB3D_SET_FOG_INT) {
        if (video_get_fog_mode() == VIDEO_FOG_EXTENDED) {
            float mult = video_get_far_clip_mult();
            if (mult > 1.01f) {
                float s = u32_as_f32(c->r1) * mult;
                float e = u32_as_f32(c->r2) * mult;
                c->r1 = f32_as_u32(s);
                c->r2 = f32_as_u32(e);
            }
        }
        call_original_target(c, mem, FN_LIB3D_SET_FOG_INT);
        return 1;
    }
    if (target == FN_SCENE_SORT_OBJECTS) {
        uint32_t scene = c->r0;
        int dist = video_get_draw_dist();
        if (dist >= VIDEO_DIST_ULTRA && scene) {
            uint8_t saved_pvs = mem[scene + 0x18c44u];
            mem[scene + 0x18c44u] = 0u; /* Bypass Android PVS radius culling for full horizon */
            call_original_target(c, mem, FN_SCENE_SORT_OBJECTS);
            mem[scene + 0x18c44u] = saved_pvs;
        } else {
            call_original_target(c, mem, FN_SCENE_SORT_OBJECTS);
        }
        return 1;
    }
    if (target == FN_STATIC_IS_VISIBLE2) {
        float mult = video_get_far_clip_mult();
        if (mult > 1.01f) {
            uint32_t lib3d = ld4(mem, ADDR_LIB3D_PTR);
            if (lib3d) {
                st4(mem, lib3d + 0x1310u, f32_as_u32(20000.0f * mult));
            }
        }
        call_original_target(c, mem, FN_STATIC_IS_VISIBLE2);
        return 1;
    }
    if (target == FN_CAR_UPDATE_LOD) {
        uint32_t car = c->r0;
        call_original_target(c, mem, FN_CAR_UPDATE_LOD);
        if (video_get_quality() == VIDEO_QUAL_ULTRA && car) {
            st4(mem, car + 0xb60u, 0u); /* Force LOD 0 (highest detail) on all cars */
        }
        return 1;
    }

    /* ---------------- GS_CarOptionsControlMenu (PC Controls) ---------------- */
    if (target == FN_CTRL_APPLY_SETTINGS) {
        uint32_t this_ptr = c->r0;
        sync_cgamesettings(mem);
        call_original_target(c, mem, FN_CTRL_APPLY_SETTINGS);
        setup_pc_menu_grid(c, mem, this_ptr, PC_CTRL_ITEMS_ADDR, PC_CTRL_STR_BASE,
                           menu_is_ingame(mem, this_ptr));
        return 1;
    }
    if (target == FN_CTRL_GET_MENU_STR) {
        uint32_t str_id = c->r1;
        if (str_id >= PC_CTRL_STR_BASE && str_id < PC_CTRL_STR_BASE + PC_BTN_COUNT) {
            uint32_t idx = str_id - PC_CTRL_STR_BASE;
            char label[120];
            format_pc_ctrl_text(idx, label, (int)sizeof(label));
            c->r0 = write_utf16_ascii(mem, PC_CTRL_STRS_ADDR + idx * 256u, label, 124);
            return 1;
        }
        call_original_target(c, mem, FN_CTRL_GET_MENU_STR);
        return 1;
    }
    if (target == FN_CTRL_RENDER) {
        uint32_t this_ptr = c->r0;
        int ingame = menu_is_ingame(mem, this_ptr);
        g_ctrl_active_tick = g_host_frame_tick;
        g_ctrl_ever_seen = 1;
        g_pc_grid_ingame = ingame;
        char status[160];
        if (controls_capturing_action() >= 0) {
            snprintf(status, sizeof(status),
                     "PRESS ANY KEY, GAMEPAD BUTTON OR AXIS  (ESC TO CANCEL)");
        } else {
            char dev[64];
            controls_format_device_status(dev, (int)sizeof(dev));
            snprintf(status, sizeof(status), "%s  -  TAP A BUTTON TO REBIND", dev);
        }
        render_pc_menu_grid(c, mem, this_ptr, ingame, status);
        return 1;
    }
    if (target == FN_CTRL_DO_ACTION) {
        uint32_t this_ptr = c->r0;
        uint32_t btn = 0u;
        if (lookup_pc_btn_index(mem, this_ptr, c->r1, PC_CTRL_STR_BASE, &btn)) {
            if (btn < 6u) {
                controls_begin_capture(k_btn_actions[btn]);
            } else if (btn == 6u) {
                controls_set_auto_accel(!controls_get_auto_accel());
                sync_cgamesettings(mem);
            } else if (btn == 7u) {
                controls_cycle_deadzone();
            } else if (btn == 8u) {
                int s = controls_get_sensitivity();
                static const int k_sens[] = { 25, 40, 50, 65, 80, 100 };
                int next = k_sens[0];
                for (size_t k = 0; k < sizeof(k_sens) / sizeof(k_sens[0]); k++) {
                    if (s < k_sens[k]) { next = k_sens[k]; break; }
                }
                controls_set_sensitivity(next);
            } else if (btn == 9u) {
                controls_reset_defaults();
                controls_save();
                sync_cgamesettings(mem);
            }
            mem[this_ptr + MENU_OFF_CTRL_DIRTY] = 0u;
            if (btn >= 6u) {
                clear_pc_menu_focus(mem, this_ptr);
            } else {
                st4(mem, this_ptr + MENU_OFF_SEL_ITEM, 0xFFFFFFFFu);
            }
            return 1;
        }
        call_original_target(c, mem, FN_CTRL_DO_ACTION);
        return 1;
    }
    if (target == FN_CTRL_UPDATE) {
        uint32_t this_ptr = c->r0;
        g_ctrl_active_tick = g_host_frame_tick;
        g_ctrl_ever_seen = 1;
        static int was_capturing = 0;
        int now_capturing = (controls_capturing_action() >= 0) ? 1 : 0;
        if (was_capturing && !now_capturing) {
            clear_pc_menu_focus(mem, this_ptr);
        }
        was_capturing = now_capturing;
        sync_cgamesettings(mem);

        if (ld4(mem, this_ptr + MENU_OFF_ACTIVE) == 1u && controls_capturing_action() >= 0) {
            return 1;
        }
        call_original_target(c, mem, FN_CTRL_UPDATE);
        call_guest_sub(c, mem, FN_MAINMENU_ENABLE_RECT, this_ptr, 0u, 0u, 0u, NULL, 0u);
        call_guest_sub(c, mem, FN_MAINMENU_ENABLE_RECT, this_ptr, 5u, 0u, 0u, NULL, 0u);
        return 1;
    }

    /* ---------------- GS_VisualOptionsMenu (PC Video Settings) ---------------- */
    if (target == FN_VID_APPLY_SETTINGS) {
        uint32_t this_ptr = c->r0;
        call_original_target(c, mem, FN_VID_APPLY_SETTINGS);
        setup_pc_menu_grid(c, mem, this_ptr, PC_VID_ITEMS_ADDR, PC_VID_STR_BASE,
                           menu_is_ingame(mem, this_ptr));
        return 1;
    }
    if (target == FN_VID_GET_MENU_STR) {
        uint32_t str_id = c->r1;
        if (str_id >= PC_VID_STR_BASE && str_id < PC_VID_STR_BASE + PC_BTN_COUNT) {
            uint32_t idx = str_id - PC_VID_STR_BASE;
            char label[120];
            format_pc_vid_text(mem, idx, label, (int)sizeof(label));
            c->r0 = write_utf16_ascii(mem, PC_VID_STRS_ADDR + idx * 256u, label, 124);
            return 1;
        }
        call_original_target(c, mem, FN_VID_GET_MENU_STR);
        return 1;
    }
    if (target == FN_VID_RENDER) {
        uint32_t this_ptr = c->r0;
        int ingame = menu_is_ingame(mem, this_ptr);
        g_vid_active_tick = g_host_frame_tick;
        g_vid_ever_seen = 1;
        g_pc_grid_ingame = ingame;
        char status[160];
        snprintf(status, sizeof(status),
                 "ACTIVE: %dx%d %s  -  MSAA RESTART TO APPLY",
                 platform_width(), platform_height(),
                 platform_is_fullscreen() ? "FULLSCREEN" : "WINDOWED");
        render_pc_menu_grid(c, mem, this_ptr, ingame, status);
        return 1;
    }
    if (target == FN_VID_DO_ACTION) {
        uint32_t this_ptr = c->r0;
        uint32_t btn = 0u;
        if (lookup_pc_btn_index(mem, this_ptr, c->r1, PC_VID_STR_BASE, &btn)) {
            if (btn == 0u) {
                video_cycle_res_preset();
                platform_apply_video_settings();
            } else if (btn == 1u) {
                video_set_fullscreen(!video_get_fullscreen());
                platform_apply_video_settings();
            } else if (btn == 2u) {
                video_cycle_fps_preset();
                platform_apply_video_settings();
            } else if (btn == 3u) {
                video_cycle_draw_dist();
            } else if (btn == 4u) {
                video_cycle_quality();
            } else if (btn == 5u) {
                video_cycle_fog_mode();
            } else if (btn == 6u) {
                video_cycle_aniso();
                gl_reapply_aniso();
            } else if (btn == 7u) {
                video_cycle_msaa();
            } else if (btn == 8u) {
                if ((ld4(mem, ADDR_CGS_GUARD) & 1u) != 0u) {
                    uint32_t cur = ld4(mem, ADDR_CGS_INSTANCE + 0x34u);
                    st4(mem, ADDR_CGS_INSTANCE + 0x34u, cur ? 0u : 1u);
                }
            } else if (btn == 9u) {
                video_reset_defaults();
                video_save();
                platform_apply_video_settings();
                gl_reapply_aniso();
            }
            clear_pc_menu_focus(mem, this_ptr);
            return 1;
        }
        call_original_target(c, mem, FN_VID_DO_ACTION);
        return 1;
    }

#ifdef EDITION_WVGA_854
    if (target == FN_SPRITE_PAINT_FRAME) {
        if (!g_pc_menu_item_pass) return 0;
        int prev_scale = g_pc_btn_scale_bg;
        int32_t prev_ax = g_pc_btn_anchor_x;
#ifdef EDITION_324
        if (c->r1 <= 2u) {
            /* Native sleek chamfered bar: teal/cyan (2) when unpressed, purple (3) only when pressed (r1==2) */
            g_pc_btn_scale_bg = 1;
            g_pc_btn_anchor_x = (int32_t)c->r2 + 93;
            c->r1 = (c->r1 == 2u) ? 3u : 2u;
            c->r2 = (uint32_t)((int32_t)c->r2 + 93 - 202);
            c->r3 = (uint32_t)((int32_t)c->r3 + 4);
        } else {
            g_pc_btn_scale_bg = 0;
        }
#else
        g_pc_btn_scale_bg = 1;
        g_pc_btn_anchor_x = (int32_t)c->r2;
#endif
        call_original_target(c, mem, FN_SPRITE_PAINT_FRAME);
        g_pc_btn_scale_bg = prev_scale;
        g_pc_btn_anchor_x = prev_ax;
        return 1;
    }
    if (target == FN_LIB3D_PAINT_2D_MOD) {
        if (!g_pc_btn_scale_bg) return 0;
        int32_t x0 = (int32_t)c->r1;
        int32_t x1 = x0 + (int32_t)c->r3;
#ifdef EDITION_324
        const float sx = 0.77f;
        const int32_t center_x = g_pc_btn_anchor_x;
#else
        const float sx = 0.84f;
        const int32_t center_x = g_pc_btn_anchor_x + 182;
#endif
        int32_t sx0 = center_x + (int32_t)lroundf((float)(x0 - center_x) * sx);
        int32_t sx1 = center_x + (int32_t)lroundf((float)(x1 - center_x) * sx);
        c->r1 = (uint32_t)sx0;
        c->r3 = (uint32_t)(sx1 - sx0);
        call_original_target(c, mem, FN_LIB3D_PAINT_2D_MOD);
        return 1;
    }
#endif

    if (target == FN_SCENE_UPDATE_CAMERA && !s_in_scene_update_camera) {
        uint8_t saved_mode = mem[ADDR_CGS_INSTANCE + 0x04u];
        mem[ADDR_CGS_INSTANCE + 0x04u] = 0u;
        s_in_scene_update_camera = 1;
        call_original_target(c, mem, FN_SCENE_UPDATE_CAMERA);
        s_in_scene_update_camera = 0;
        mem[ADDR_CGS_INSTANCE + 0x04u] = saved_mode;
        return 1;
    }

#ifdef EDITION_324
    if (target == FN_VOX_EMITTER_IS_DONE) {
        int32_t cur_state = (int32_t)ld4(mem, c->r0 + 0x90u);
        int32_t next_state = (int32_t)ld4(mem, c->r0 + 0x94u);
        if (cur_state == 3) {
            c->r0 = (next_state == 3) ? 1u : 0u;
        } else if (cur_state == 0) {
            c->r0 = (next_state == 0) ? 1u : 0u;
        } else if (cur_state == -1 && next_state == -1) {
            /* End-of-stream marker from ProcessNonNativeData/ProcessNativeData */
            c->r0 = 1u;
        } else {
            c->r0 = 0u;
        }
        return 1;
    }
    if (target == 0x001f78e8u) {
        uint32_t a = ld4(mem, c->r0);
        uint32_t b = ld4(mem, c->r1);
        c->r0 = (a < b) ? 0xFFFFFFFFu : (a > b ? 1u : 0u);
        return 1;
    }
#endif
    return 0;
}
