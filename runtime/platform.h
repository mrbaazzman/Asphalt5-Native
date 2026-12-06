#ifndef ASPHALT6_PLATFORM_H
#define ASPHALT6_PLATFORM_H

#include <stdint.h>

void gl_on_pre_swap(int pw, int ph);

int   platform_init(int width, int height, const char *title);
void  platform_shutdown(void);
void  platform_poll(void);
void  platform_swap(void);
int   platform_should_quit(void);
int   platform_width(void);
int   platform_height(void);
void  platform_set_design_size(int width, int height);
void *platform_gl_proc(const char *name);

int   platform_take_key(void);
int   platform_take_game_key(int *code, int *down);
int   platform_held_key(int code);
void  platform_inject_key(int code, int down);
int   platform_take_pointer(int *x, int *y, int *down);

double platform_frame_dt(void);
void   platform_set_fullscreen(int fs);
int    platform_is_fullscreen(void);
void   platform_apply_video_settings(void);
void   platform_request_quit(void);

#endif /* ASPHALT6_PLATFORM_H */
