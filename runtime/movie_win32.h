#ifndef ASPHALT5_MOVIE_WIN32_H
#define ASPHALT5_MOVIE_WIN32_H

#include <stdint.h>

/* Starts asynchronous playback of a guest MP4 file (e.g. "Cop_Music_C102_H264.mp4").
 * Returns 1 if playback started cleanly, 0 if skipped or file failed to open. */
int  movie_win32_play(const char *guest_filename);

/* Stops any currently playing movie cleanly and joins the decode thread. */
void movie_win32_stop(void);

/* Releases GL/Media Foundation resources on application exit. */
void movie_win32_shutdown(void);

/* Returns 1 while a movie is actively playing. */
int  movie_win32_is_playing(void);

/* Advances video presentation clock and uploads due frames to GL.
 * If skip_requested != 0 (after debounce), stops playback early.
 * Returns 1 if still playing, 0 once playback has ended. */
int  movie_win32_tick(int skip_requested);

/* Draws the active video frame aspect-fitted over a black letterbox. */
void movie_win32_render(int pw, int ph);

/* Records a fresh user skip input (click / key / controller press) during playback. */
void movie_win32_notify_skip_input(void);

/* Returns 1 if at least one movie has finished and needs a guest nativeResume sync. */
int  movie_win32_consume_completed(void);

#endif /* ASPHALT5_MOVIE_WIN32_H */
