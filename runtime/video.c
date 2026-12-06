/*
 * PC Video Settings & Persistence (userdata/video.cfg) for Asphalt 5 HD 3.3.7.
 */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "video.h"
#include "edition.h"

static int g_res_preset = VIDEO_RES_1080P;
static int g_fullscreen = 1;
static int g_fps_preset = VIDEO_FPS_VSYNC;
static int g_quality    = VIDEO_QUAL_ULTRA;
static int g_draw_dist  = VIDEO_DIST_ULTRA;
static int g_fog_mode   = VIDEO_FOG_EXTENDED;
static int g_msaa       = 4;
static int g_aniso      = 16;
static int g_ui_dirty   = 0;

static int video_file_exists(const char *p) {
    struct stat st;
    return stat(p, &st) == 0;
}

static void video_cfg_path(char *out, size_t cap) {
    const char *ud = (video_file_exists(EDITION_GUEST_BIN) || video_file_exists(EDITION_USERDATA_REL))
                         ? EDITION_USERDATA_REL
                         : EDITION_USERDATA_LOCAL;
#ifdef _WIN32
    CreateDirectoryA(ud, NULL);
#endif
    snprintf(out, cap, "%s/video.cfg", ud);
}

void video_reset_defaults(void) {
    g_res_preset = VIDEO_RES_1080P;
    g_fullscreen = 1;
    g_fps_preset = VIDEO_FPS_VSYNC;
    g_quality    = VIDEO_QUAL_ULTRA;
    g_draw_dist  = VIDEO_DIST_ULTRA;
    g_fog_mode   = VIDEO_FOG_EXTENDED;
    g_msaa       = 4;
    g_aniso      = 16;
    g_ui_dirty   = 1;
}

void video_save(void) {
    char path[256];
    video_cfg_path(path, sizeof(path));
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "# Asphalt 5 PC Video Configuration\n");
    fprintf(f, "res_preset=%d\n", g_res_preset);
    fprintf(f, "fullscreen=%d\n", g_fullscreen ? 1 : 0);
    fprintf(f, "fps_preset=%d\n", g_fps_preset);
    fprintf(f, "quality=%d\n",    g_quality);
    fprintf(f, "draw_dist=%d\n",  g_draw_dist);
    fprintf(f, "fog_mode=%d\n",   g_fog_mode);
    fprintf(f, "msaa=%d\n",       g_msaa);
    fprintf(f, "aniso=%d\n",      g_aniso);
    fclose(f);
}

void video_load(void) {
    char path[256];
    video_cfg_path(path, sizeof(path));
    FILE *f = fopen(path, "rb");
    if (!f) {
        video_save();
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        if (!eq || line[0] == '#') continue;
        *eq = '\0';
        const char *key = line;
        int val = atoi(eq + 1);
        if (strcmp(key, "res_preset") == 0) {
            if (val >= 0 && val < VIDEO_RES_COUNT) g_res_preset = val;
        } else if (strcmp(key, "fullscreen") == 0) {
            g_fullscreen = val ? 1 : 0;
        } else if (strcmp(key, "fps_preset") == 0) {
            if (val >= 0 && val < VIDEO_FPS_COUNT) g_fps_preset = val;
        } else if (strcmp(key, "quality") == 0) {
            if (val >= 0 && val < VIDEO_QUAL_COUNT) g_quality = val;
        } else if (strcmp(key, "draw_dist") == 0) {
            if (val >= 0 && val < VIDEO_DIST_COUNT) g_draw_dist = val;
        } else if (strcmp(key, "fog_mode") == 0) {
            if (val >= 0 && val < VIDEO_FOG_COUNT) g_fog_mode = val;
        } else if (strcmp(key, "msaa") == 0) {
            if (val == 0 || val == 2 || val == 4) g_msaa = val;
        } else if (strcmp(key, "aniso") == 0) {
            if (val == 0 || val == 4 || val == 8 || val == 16) g_aniso = val;
        }
    }
    fclose(f);
}

void video_init(void) {
    video_reset_defaults();
    video_load();
    g_ui_dirty = 0;
}

int video_get_res_preset(void) { return g_res_preset; }
void video_cycle_res_preset(void) {
    g_res_preset = (g_res_preset + 1) % VIDEO_RES_COUNT;
    g_ui_dirty = 1;
    video_save();
}

void video_get_render_size(int mon_w, int mon_h, int *out_w, int *out_h) {
    int w = 1920, h = 1080;
    switch (g_res_preset) {
    case VIDEO_RES_NATIVE:
        w = (mon_w >= 640) ? mon_w : 1920;
        h = (mon_h >= 480) ? mon_h : 1080;
        break;
    case VIDEO_RES_1440P: w = 2560; h = 1440; break;
    case VIDEO_RES_4K:    w = 3840; h = 2160; break;
    case VIDEO_RES_900P:  w = 1600; h = 900;  break;
    case VIDEO_RES_720P:  w = 1280; h = 720;  break;
    case VIDEO_RES_1080P:
    default:              w = 1920; h = 1080; break;
    }
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
}

const char *video_res_label(void) {
    switch (g_res_preset) {
    case VIDEO_RES_NATIVE: return "NATIVE";
    case VIDEO_RES_1440P:  return "1440P QHD";
    case VIDEO_RES_4K:     return "4K UHD";
    case VIDEO_RES_900P:   return "900P";
    case VIDEO_RES_720P:   return "720P HD";
    case VIDEO_RES_1080P:
    default:               return "1080P FHD";
    }
}

int video_get_fullscreen(void) { return g_fullscreen; }
void video_set_fullscreen(int fs) {
    g_fullscreen = fs ? 1 : 0;
    g_ui_dirty = 1;
    video_save();
}

int video_get_fps_preset(void) { return g_fps_preset; }
void video_cycle_fps_preset(void) {
    g_fps_preset = (g_fps_preset + 1) % VIDEO_FPS_COUNT;
    g_ui_dirty = 1;
    video_save();
}

int video_get_fps_cap(void) {
    switch (g_fps_preset) {
    case VIDEO_FPS_30:       return 30;
    case VIDEO_FPS_60:       return 60;
    case VIDEO_FPS_120:      return 120;
    case VIDEO_FPS_144:      return 144;
    case VIDEO_FPS_UNCAPPED: return -1;
    case VIDEO_FPS_VSYNC:
    default:                 return 0;
    }
}

const char *video_fps_label(void) {
    switch (g_fps_preset) {
    case VIDEO_FPS_30:       return "30 FPS";
    case VIDEO_FPS_60:       return "60 FPS";
    case VIDEO_FPS_120:      return "120 FPS";
    case VIDEO_FPS_144:      return "144 FPS";
    case VIDEO_FPS_UNCAPPED: return "UNCAPPED";
    case VIDEO_FPS_VSYNC:
    default:                 return "VSYNC";
    }
}

int video_get_quality(void) { return g_quality; }
void video_cycle_quality(void) {
    g_quality = (g_quality + 1) % VIDEO_QUAL_COUNT;
    g_ui_dirty = 1;
    video_save();
}

const char *video_quality_label(void) {
    switch (g_quality) {
    case VIDEO_QUAL_STD:   return "STANDARD";
    case VIDEO_QUAL_HIGH:  return "HIGH";
    case VIDEO_QUAL_ULTRA:
    default:               return "ULTRA";
    }
}

int video_get_draw_dist(void) { return g_draw_dist; }
void video_cycle_draw_dist(void) {
    g_draw_dist = (g_draw_dist + 1) % VIDEO_DIST_COUNT;
    g_ui_dirty = 1;
    video_save();
}

const char *video_draw_dist_label(void) {
    switch (g_draw_dist) {
    case VIDEO_DIST_STD:     return "STOCK";
    case VIDEO_DIST_FAR:     return "FAR";
    case VIDEO_DIST_EXTREME: return "EXTREME";
    case VIDEO_DIST_ULTRA:
    default:                 return "ULTRA";
    }
}

float video_get_far_clip_mult(void) {
    switch (g_draw_dist) {
    case VIDEO_DIST_STD:     return 1.0f;
    case VIDEO_DIST_FAR:     return 2.5f;
    case VIDEO_DIST_EXTREME: return 10.0f;
    case VIDEO_DIST_ULTRA:
    default:                 return 5.0f;
    }
}

int video_get_fog_mode(void) { return g_fog_mode; }
void video_cycle_fog_mode(void) {
    g_fog_mode = (g_fog_mode + 1) % VIDEO_FOG_COUNT;
    g_ui_dirty = 1;
    video_save();
}

const char *video_fog_label(void) {
    switch (g_fog_mode) {
    case VIDEO_FOG_STOCK:    return "STOCK";
    case VIDEO_FOG_OFF:      return "OFF";
    case VIDEO_FOG_EXTENDED:
    default:                 return "EXTENDED";
    }
}

int video_get_msaa(void) { return g_msaa; }
void video_cycle_msaa(void) {
    if (g_msaa == 4) g_msaa = 2;
    else if (g_msaa == 2) g_msaa = 0;
    else g_msaa = 4;
    g_ui_dirty = 1;
    video_save();
}

int video_get_aniso(void) { return g_aniso; }
void video_cycle_aniso(void) {
    if (g_aniso == 16) g_aniso = 8;
    else if (g_aniso == 8) g_aniso = 4;
    else if (g_aniso == 4) g_aniso = 0;
    else g_aniso = 16;
    g_ui_dirty = 1;
    video_save();
}

int video_consume_ui_dirty(void) { int d = g_ui_dirty; g_ui_dirty = 0; return d; }
void video_mark_ui_dirty(void) { g_ui_dirty = 1; }
