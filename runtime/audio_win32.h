#ifndef ASPHALT5_AUDIO_WIN32_H
#define ASPHALT5_AUDIO_WIN32_H

void audio_win32_init(void);
void audio_win32_shutdown(void);

void audio_load_sound(int id);
void audio_load_sound_big(int id);
int  audio_is_sound_loaded(int id);
int  audio_is_sound_loaded_big(int id);

void audio_play_sound(int id, int inst, float vol);
void audio_play_sound_big(int id, float vol);
void audio_pause_sound(int id, int inst);
void audio_pause_sound_big(int id);
void audio_resume_sound(int id, int inst);
void audio_resume_sound_big(int id);
void audio_stop_sound(int id, int inst);
void audio_stop_sound_big(int id);
void audio_stop_all_sounds(void);
void audio_stop_all_big(void);
void audio_stop_all_big_except(int except_id);
void audio_stop_all_pool(int except_id);
void audio_unload_sound(int id);
void audio_unload_sound_big(int id);
void audio_reset_sound(int id);

int  audio_is_playing_big(int id);
int  audio_win32_poll_completed_big(void);

void audio_set_volume(int id, int inst, float vol);
void audio_set_volume_big(int id, float vol);
void audio_set_pitch(int id, int inst, float pitch);
void audio_set_loop_big(int id, int loop);

void audio_win32_stream_open(int sample_rate, int channels);
void audio_win32_stream_set_active(int active);
int  audio_win32_stream_write(const uint8_t *pcm, int bytes);

void audio_win32_movie_audio_begin(int sample_rate, int channels);
void audio_win32_movie_audio_set_format(int sample_rate, int channels);
void audio_win32_movie_audio_end(void);
int  audio_win32_movie_audio_push(const int16_t *pcm, int frames);
uint32_t audio_win32_movie_audio_queued_frames(void);
void audio_win32_set_movie_duck(int duck);

#endif
