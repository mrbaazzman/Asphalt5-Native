#ifndef ASPHALT5_VIDEO_H
#define ASPHALT5_VIDEO_H

#include <stdint.h>

typedef enum {
    VIDEO_RES_1080P = 0,   /* 1920 x 1080 (default PC HD) */
    VIDEO_RES_NATIVE,      /* Monitor native resolution */
    VIDEO_RES_1440P,       /* 2560 x 1440 */
    VIDEO_RES_4K,          /* 3840 x 2160 */
    VIDEO_RES_900P,        /* 1600 x 900 */
    VIDEO_RES_720P,        /* 1280 x 720 */
    VIDEO_RES_COUNT
} VideoResPreset;

typedef enum {
    VIDEO_QUAL_STD = 0,    /* Android stock LODs */
    VIDEO_QUAL_HIGH,       /* High mobile/PC */
    VIDEO_QUAL_ULTRA,      /* Ultra PC: LOD 0 everywhere, max detail */
    VIDEO_QUAL_COUNT
} VideoQualityPreset;

typedef enum {
    VIDEO_DIST_STD = 0,    /* Stock 20k clip + stock PVS */
    VIDEO_DIST_FAR,        /* 2.5x (50k clip) */
    VIDEO_DIST_ULTRA,      /* 5.0x (100k clip + full map PVS bypass) */
    VIDEO_DIST_EXTREME,    /* 10.0x (200k clip + full map horizon) */
    VIDEO_DIST_COUNT
} VideoDistPreset;

typedef enum {
    VIDEO_FPS_VSYNC = 0,   /* Monitor refresh rate + VSync */
    VIDEO_FPS_30,
    VIDEO_FPS_60,
    VIDEO_FPS_120,
    VIDEO_FPS_144,
    VIDEO_FPS_UNCAPPED,
    VIDEO_FPS_COUNT
} VideoFpsPreset;

typedef enum {
    VIDEO_FOG_STOCK = 0,   /* Stock 14k..19k fog */
    VIDEO_FOG_EXTENDED,    /* Fog scaled proportionally with draw distance */
    VIDEO_FOG_OFF,         /* Crystal clear horizon (no distance fog) */
    VIDEO_FOG_COUNT
} VideoFogMode;

void video_init(void);
void video_load(void);
void video_save(void);
void video_reset_defaults(void);

int  video_get_res_preset(void);
void video_cycle_res_preset(void);
void video_get_render_size(int mon_w, int mon_h, int *out_w, int *out_h);
const char *video_res_label(void);

int  video_get_fullscreen(void);
void video_set_fullscreen(int fs);

int  video_get_fps_preset(void);
void video_cycle_fps_preset(void);
int  video_get_fps_cap(void); /* 0 = VSync/monitor, -1 = uncapped, >0 = target FPS */
const char *video_fps_label(void);

int  video_get_quality(void);
void video_cycle_quality(void);
const char *video_quality_label(void);

int  video_get_draw_dist(void);
void video_cycle_draw_dist(void);
const char *video_draw_dist_label(void);
float video_get_far_clip_mult(void);

int  video_get_fog_mode(void);
void video_cycle_fog_mode(void);
const char *video_fog_label(void);

int  video_get_msaa(void);
void video_cycle_msaa(void);

int  video_get_aniso(void);
void video_cycle_aniso(void);

int  video_consume_ui_dirty(void);
void video_mark_ui_dirty(void);

#endif /* ASPHALT5_VIDEO_H */
