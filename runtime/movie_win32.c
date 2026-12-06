/*
 * In-window MP4 Video Player using Windows Media Foundation (IMFSourceReader)
 * and ANGLE OpenGL ES 1.1 for Asphalt 5 PC Native (all editions).
 */
#ifdef _WIN32
#define COBJMACROS
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "movie_win32.h"
#include "audio_win32.h"
#include "platform.h"

int  vfs_resolve_read_path(const char *guest_path, char *out, size_t cap);
void gl_bridge_dump_ppm(const char *path, int w, int h);

#define MOVIE_FRAME_SLOTS 8

typedef struct {
    uint8_t *rgba;
    size_t   cap;
    int      w;
    int      h;
    LONGLONG pts_100ns;
    int      valid;
} MovieFrameSlot;

static CRITICAL_SECTION g_mv_cs;
static INIT_ONCE        g_mv_once = INIT_ONCE_STATIC_INIT;
static HANDLE           g_mv_thread = NULL;

static volatile LONG    g_mv_playing = 0;
static volatile LONG    g_mv_stop_req = 0;
static volatile LONG    g_mv_eof = 0;
static volatile LONG    g_mv_failed = 0;
static volatile LONG    g_mv_completed_pending = 0;
static volatile LONG    g_mv_skip_latched = 0;

static char             g_mv_path[512];
static wchar_t          g_mv_wpath[512];
static DWORD            g_mv_start_ms = 0;
static int              g_mv_mf_ready = 0;

/* Video frame queue (producer: decode thread, consumer: main GL thread) */
static MovieFrameSlot   g_vq[MOVIE_FRAME_SLOTS];
static uint32_t         g_vq_wr = 0;
static uint32_t         g_vq_rd = 0;
static int              g_first_frame_ready = 0;
static int              g_has_audio = 0;

/* Main-thread presentation state */
static uint8_t         *g_disp_rgba = NULL;
static size_t           g_disp_cap = 0;
static int              g_disp_w = 0;
static int              g_disp_h = 0;
static int              g_disp_has_frame = 0;
static int              g_disp_tex_dirty = 0;
static int              g_disp_dumped = 0;
static int              g_disp_frame_cnt = 0;

static LARGE_INTEGER    g_qpc_freq;
static int              g_qpc_init = 0;
static int              g_clock_started = 0;
static LARGE_INTEGER    g_play_start_qpc;
static LONGLONG         g_first_pts_100ns = 0;
static LONGLONG         g_last_pts_100ns = 0;
static DWORD            g_eof_seen_ms = 0;

/* Minimal GLES 1.1 procs loaded dynamically via platform_gl_proc() */
typedef unsigned int  GLenum_m;
typedef unsigned int  GLuint_m;
typedef int           GLint_m;
typedef int           GLsizei_m;
typedef unsigned char GLboolean_m;
typedef float         GLfloat_m;
typedef unsigned int  GLbitfield_m;

typedef void        (__stdcall *PFN_glGenTextures)(GLsizei_m, GLuint_m *);
typedef void        (__stdcall *PFN_glDeleteTextures)(GLsizei_m, const GLuint_m *);
typedef void        (__stdcall *PFN_glBindTexture)(GLenum_m, GLuint_m);
typedef void        (__stdcall *PFN_glTexImage2D)(GLenum_m, GLint_m, GLint_m, GLsizei_m, GLsizei_m, GLint_m, GLenum_m, GLenum_m, const void *);
typedef void        (__stdcall *PFN_glTexSubImage2D)(GLenum_m, GLint_m, GLint_m, GLint_m, GLsizei_m, GLsizei_m, GLenum_m, GLenum_m, const void *);
typedef void        (__stdcall *PFN_glTexParameteri)(GLenum_m, GLenum_m, GLint_m);
typedef void        (__stdcall *PFN_glTexEnvi)(GLenum_m, GLenum_m, GLint_m);
typedef void        (__stdcall *PFN_glGetTexEnviv)(GLenum_m, GLenum_m, GLint_m *);
typedef void        (__stdcall *PFN_glViewport)(GLint_m, GLint_m, GLsizei_m, GLsizei_m);
typedef void        (__stdcall *PFN_glEnable)(GLenum_m);
typedef void        (__stdcall *PFN_glDisable)(GLenum_m);
typedef void        (__stdcall *PFN_glEnableClientState)(GLenum_m);
typedef void        (__stdcall *PFN_glDisableClientState)(GLenum_m);
typedef void        (__stdcall *PFN_glMatrixMode)(GLenum_m);
typedef void        (__stdcall *PFN_glLoadIdentity)(void);
typedef void        (__stdcall *PFN_glLoadMatrixf)(const GLfloat_m *);
typedef void        (__stdcall *PFN_glOrthof)(GLfloat_m, GLfloat_m, GLfloat_m, GLfloat_m, GLfloat_m, GLfloat_m);
typedef void        (__stdcall *PFN_glColor4f)(GLfloat_m, GLfloat_m, GLfloat_m, GLfloat_m);
typedef void        (__stdcall *PFN_glVertexPointer)(GLint_m, GLenum_m, GLsizei_m, const void *);
typedef void        (__stdcall *PFN_glTexCoordPointer)(GLint_m, GLenum_m, GLsizei_m, const void *);
typedef void        (__stdcall *PFN_glDrawArrays)(GLenum_m, GLint_m, GLsizei_m);
typedef void        (__stdcall *PFN_glClearColor)(GLfloat_m, GLfloat_m, GLfloat_m, GLfloat_m);
typedef void        (__stdcall *PFN_glClear)(GLbitfield_m);
typedef void        (__stdcall *PFN_glActiveTexture)(GLenum_m);
typedef void        (__stdcall *PFN_glClientActiveTexture)(GLenum_m);
typedef void        (__stdcall *PFN_glBindBuffer)(GLenum_m, GLuint_m);
typedef void        (__stdcall *PFN_glColorMask)(GLboolean_m, GLboolean_m, GLboolean_m, GLboolean_m);
typedef void        (__stdcall *PFN_glPixelStorei)(GLenum_m, GLint_m);
typedef void        (__stdcall *PFN_glGetIntegerv)(GLenum_m, GLint_m *);
typedef void        (__stdcall *PFN_glGetFloatv)(GLenum_m, GLfloat_m *);
typedef GLboolean_m (__stdcall *PFN_glIsEnabled)(GLenum_m);

static PFN_glGenTextures         m_glGenTextures = NULL;
static PFN_glDeleteTextures      m_glDeleteTextures = NULL;
static PFN_glBindTexture         m_glBindTexture = NULL;
static PFN_glTexImage2D          m_glTexImage2D = NULL;
static PFN_glTexSubImage2D       m_glTexSubImage2D = NULL;
static PFN_glTexParameteri       m_glTexParameteri = NULL;
static PFN_glTexEnvi             m_glTexEnvi = NULL;
static PFN_glGetTexEnviv         m_glGetTexEnviv = NULL;
static PFN_glViewport            m_glViewport = NULL;
static PFN_glEnable              m_glEnable = NULL;
static PFN_glDisable             m_glDisable = NULL;
static PFN_glEnableClientState   m_glEnableClientState = NULL;
static PFN_glDisableClientState  m_glDisableClientState = NULL;
static PFN_glMatrixMode          m_glMatrixMode = NULL;
static PFN_glLoadIdentity        m_glLoadIdentity = NULL;
static PFN_glLoadMatrixf         m_glLoadMatrixf = NULL;
static PFN_glOrthof              m_glOrthof = NULL;
static PFN_glColor4f             m_glColor4f = NULL;
static PFN_glVertexPointer       m_glVertexPointer = NULL;
static PFN_glTexCoordPointer     m_glTexCoordPointer = NULL;
static PFN_glDrawArrays          m_glDrawArrays = NULL;
static PFN_glClearColor          m_glClearColor = NULL;
static PFN_glClear               m_glClear = NULL;
static PFN_glActiveTexture       m_glActiveTexture = NULL;
static PFN_glClientActiveTexture m_glClientActiveTexture = NULL;
static PFN_glBindBuffer          m_glBindBuffer = NULL;
static PFN_glColorMask           m_glColorMask = NULL;
static PFN_glPixelStorei         m_glPixelStorei = NULL;
static PFN_glGetIntegerv         m_glGetIntegerv = NULL;
static PFN_glGetFloatv           m_glGetFloatv = NULL;
static PFN_glIsEnabled           m_glIsEnabled = NULL;

static int      g_gl_ready = 0;
static int      g_gl_ok = 0;
static GLuint_m g_gl_tex = 0;
static int      g_gl_tex_w = 0;
static int      g_gl_tex_h = 0;

static BOOL CALLBACK init_mv_once(PINIT_ONCE o, PVOID p, PVOID *c) {
    (void)o; (void)p; (void)c;
    InitializeCriticalSection(&g_mv_cs);
    return TRUE;
}

static void mv_lock(void) {
    InitOnceExecuteOnce(&g_mv_once, init_mv_once, NULL, NULL);
    EnterCriticalSection(&g_mv_cs);
}

static void mv_unlock(void) {
    LeaveCriticalSection(&g_mv_cs);
}

static void *resolve_gl(const char *name) {
    void *p = platform_gl_proc(name);
    if (!p) {
        HMODULE gles = GetModuleHandleA("libGLESv2.dll");
        if (!gles) gles = GetModuleHandleA("libGLES_CM.dll");
        if (gles) p = (void *)GetProcAddress(gles, name);
    }
    return p;
}

static int ensure_gl_ready(void) {
    if (g_gl_ready) return g_gl_ok;

#define LOAD_GP(fn) do { void *_p = resolve_gl(#fn); memcpy(&m_##fn, &_p, sizeof(_p)); } while (0)
    LOAD_GP(glGenTextures);
    LOAD_GP(glDeleteTextures);
    LOAD_GP(glBindTexture);
    LOAD_GP(glTexImage2D);
    LOAD_GP(glTexSubImage2D);
    LOAD_GP(glTexParameteri);
    LOAD_GP(glTexEnvi);
    LOAD_GP(glGetTexEnviv);
    LOAD_GP(glViewport);
    LOAD_GP(glEnable);
    LOAD_GP(glDisable);
    LOAD_GP(glEnableClientState);
    LOAD_GP(glDisableClientState);
    LOAD_GP(glMatrixMode);
    LOAD_GP(glLoadIdentity);
    LOAD_GP(glLoadMatrixf);
    LOAD_GP(glOrthof);
    LOAD_GP(glColor4f);
    LOAD_GP(glVertexPointer);
    LOAD_GP(glTexCoordPointer);
    LOAD_GP(glDrawArrays);
    LOAD_GP(glClearColor);
    LOAD_GP(glClear);
    LOAD_GP(glActiveTexture);
    LOAD_GP(glClientActiveTexture);
    LOAD_GP(glBindBuffer);
    LOAD_GP(glColorMask);
    LOAD_GP(glPixelStorei);
    LOAD_GP(glGetIntegerv);
    LOAD_GP(glGetFloatv);
    LOAD_GP(glIsEnabled);
#undef LOAD_GP

    g_gl_ready = 1;
    if (!m_glGenTextures || !m_glTexImage2D || !m_glDrawArrays ||
        !m_glVertexPointer || !m_glTexCoordPointer || !m_glOrthof) {
        fprintf(stderr, "movie: missing GLES1 procs\n");
        g_gl_ok = 0;
        return 0;
    }

    GLint_m prev_tex = 0;
    if (m_glGetIntegerv) m_glGetIntegerv(0x8069u, &prev_tex);
    m_glGenTextures(1, &g_gl_tex);
    m_glBindTexture(0x0DE1u, g_gl_tex);
    m_glTexParameteri(0x0DE1u, 0x2801u, 0x2601); /* GL_LINEAR */
    m_glTexParameteri(0x0DE1u, 0x2800u, 0x2601); /* GL_LINEAR */
    m_glTexParameteri(0x0DE1u, 0x2802u, 0x812F); /* GL_CLAMP_TO_EDGE */
    m_glTexParameteri(0x0DE1u, 0x2803u, 0x812F);
    m_glBindTexture(0x0DE1u, (GLuint_m)prev_tex);
    g_gl_ok = (g_gl_tex != 0);
    return g_gl_ok;
}

static void query_video_format(IMFSourceReader *sr, UINT32 v_idx,
                               int *out_raw_w, int *out_raw_h,
                               int *out_off_x, int *out_off_y,
                               int *out_disp_w, int *out_disp_h,
                               INT32 *out_stride) {
    IMFMediaType *cur = NULL;
    if (SUCCEEDED(IMFSourceReader_GetCurrentMediaType(sr, v_idx, &cur)) && cur) {
        UINT64 sz = 0;
        UINT32 st = 0;
        if (SUCCEEDED(IMFMediaType_GetUINT64(cur, &MF_MT_FRAME_SIZE, &sz))) {
            *out_raw_w = (int)(sz >> 32);
            *out_raw_h = (int)(sz & 0xffffffffu);
        }
        if (SUCCEEDED(IMFMediaType_GetUINT32(cur, &MF_MT_DEFAULT_STRIDE, &st))) {
            *out_stride = (INT32)st;
        } else {
            *out_stride = (*out_raw_w) * 4;
        }
        *out_off_x = 0;
        *out_off_y = 0;
        *out_disp_w = *out_raw_w;
        *out_disp_h = *out_raw_h;

        MFVideoArea area;
        UINT32 got = 0;
        memset(&area, 0, sizeof(area));
        if (SUCCEEDED(IMFMediaType_GetBlob(cur, &MF_MT_MINIMUM_DISPLAY_APERTURE,
                                           (UINT8 *)&area, sizeof(area), &got)) &&
            area.Area.cx > 0 && area.Area.cy > 0) {
            int ox = (int)area.OffsetX.value;
            int oy = (int)area.OffsetY.value;
            int dw = (int)area.Area.cx;
            int dh = (int)area.Area.cy;
            if (ox >= 0 && oy >= 0 && ox + dw <= *out_raw_w && oy + dh <= *out_raw_h) {
                *out_off_x = ox;
                *out_off_y = oy;
                *out_disp_w = dw;
                *out_disp_h = dh;
            }
        }
        IMFMediaType_Release(cur);
    }
}

static inline void copy_bgra_row_to_rgba(uint8_t *dst, const uint8_t *src, int w) {
    const uint32_t *s = (const uint32_t *)src;
    uint32_t *d = (uint32_t *)dst;
    for (int x = 0; x < w; x++) {
        uint32_t p = s[x]; /* little-endian BGRA: B=0..7, G=8..15, R=16..23 */
        d[x] = 0xff000000u | (p & 0x0000ff00u) | ((p >> 16) & 0x000000ffu) | ((p & 0x000000ffu) << 16);
    }
}

static DWORD WINAPI decode_thread_proc(LPVOID param) {
    (void)param;
    HRESULT co_hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);

    IMFSourceReader *sr = NULL;
    IMFAttributes *attr = NULL;
    MFCreateAttributes(&attr, 2);
    if (attr) IMFAttributes_SetUINT32(attr, &MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    HRESULT hr = MFCreateSourceReaderFromURL(g_mv_wpath, attr, &sr);
    if (attr) IMFAttributes_Release(attr);

    if (FAILED(hr) || !sr) {
        fprintf(stderr, "movie: MFCreateSourceReaderFromURL failed hr=0x%08lx path=%s\n",
                (unsigned long)hr, g_mv_path);
        InterlockedExchange(&g_mv_failed, 1);
        InterlockedExchange(&g_mv_eof, 1);
        if (SUCCEEDED(co_hr)) CoUninitialize();
        return 0;
    }

    int raw_w = 0, raw_h = 0, off_x = 0, off_y = 0, vid_w = 0, vid_h = 0;
    INT32 vid_stride = 0;
    {
        IMFMediaType *vt = NULL;
        MFCreateMediaType(&vt);
        if (vt) {
            IMFMediaType_SetGUID(vt, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
            IMFMediaType_SetGUID(vt, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
            hr = IMFSourceReader_SetCurrentMediaType(sr, MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, vt);
            IMFMediaType_Release(vt);
        }
        if (FAILED(hr)) {
            fprintf(stderr, "movie: SetCurrentMediaType(RGB32) failed hr=0x%08lx\n", (unsigned long)hr);
            IMFSourceReader_Release(sr);
            InterlockedExchange(&g_mv_failed, 1);
            InterlockedExchange(&g_mv_eof, 1);
            if (SUCCEEDED(co_hr)) CoUninitialize();
            return 0;
        }
        query_video_format(sr, MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                           &raw_w, &raw_h, &off_x, &off_y, &vid_w, &vid_h, &vid_stride);
    }

    DWORD vid_stream_idx = 0;
    DWORD aud_stream_idx = 0xFFFFFFFFu;
    int audio_ok = 0;
    UINT32 a_rate = 44100, a_ch = 2, a_bps = 16;

    IMFSourceReader_SetStreamSelection(sr, MF_SOURCE_READER_ALL_STREAMS, FALSE);
    IMFSourceReader_SetStreamSelection(sr, MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
    {
        IMFMediaType *at = NULL;
        MFCreateMediaType(&at);
        if (at) {
            IMFMediaType_SetGUID(at, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
            IMFMediaType_SetGUID(at, &MF_MT_SUBTYPE, &MFAudioFormat_PCM);
            IMFMediaType_SetUINT32(at, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            HRESULT ahr = IMFSourceReader_SetCurrentMediaType(sr, MF_SOURCE_READER_FIRST_AUDIO_STREAM, NULL, at);
            IMFMediaType_Release(at);
            if (SUCCEEDED(ahr)) {
                IMFMediaType *acur = NULL;
                if (SUCCEEDED(IMFSourceReader_GetCurrentMediaType(sr, MF_SOURCE_READER_FIRST_AUDIO_STREAM, &acur)) && acur) {
                    IMFMediaType_GetUINT32(acur, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &a_rate);
                    IMFMediaType_GetUINT32(acur, &MF_MT_AUDIO_NUM_CHANNELS, &a_ch);
                    IMFMediaType_GetUINT32(acur, &MF_MT_AUDIO_BITS_PER_SAMPLE, &a_bps);
                    IMFMediaType_Release(acur);
                    if (a_bps == 16 && (a_ch == 1 || a_ch == 2)) {
                        IMFSourceReader_SetStreamSelection(sr, MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
                        audio_ok = 1;
                    }
                }
            }
        }
    }

    for (DWORD s = 0; s < 4u; s++) {
        BOOL sel = FALSE;
        if (FAILED(IMFSourceReader_GetStreamSelection(sr, s, &sel)) || !sel) continue;
        IMFMediaType *mt = NULL;
        if (SUCCEEDED(IMFSourceReader_GetCurrentMediaType(sr, s, &mt)) && mt) {
            GUID maj;
            if (SUCCEEDED(IMFMediaType_GetMajorType(mt, &maj))) {
                if (IsEqualGUID(&maj, &MFMediaType_Video)) vid_stream_idx = s;
                else if (IsEqualGUID(&maj, &MFMediaType_Audio)) aud_stream_idx = s;
            }
            IMFMediaType_Release(mt);
        }
    }

    if (audio_ok && aud_stream_idx != 0xFFFFFFFFu) {
        audio_win32_movie_audio_begin((int)a_rate, (int)a_ch);
        g_has_audio = 1;
    } else {
        audio_win32_set_movie_duck(1);
        g_has_audio = 0;
    }

    fprintf(stderr, "movie: playing %s (%dx%d stride=%d audio=%d %uHz %uch)\n",
            g_mv_path, vid_w, vid_h, (int)vid_stride, g_has_audio, a_rate, a_ch);

    while (!InterlockedCompareExchange(&g_mv_stop_req, 0, 0)) {
        mv_lock();
        uint32_t vused = g_vq_wr - g_vq_rd;
        mv_unlock();
        if (vused >= MOVIE_FRAME_SLOTS) {
            Sleep(3);
            continue;
        }
        if (g_has_audio && vused >= 2u && audio_win32_movie_audio_queued_frames() > 24576u) {
            Sleep(3);
            continue;
        }

        DWORD stream_idx = 0, flags = 0;
        LONGLONG ts = 0;
        IMFSample *samp = NULL;
        hr = IMFSourceReader_ReadSample(sr, MF_SOURCE_READER_ANY_STREAM, 0, &stream_idx, &flags, &ts, &samp);
        if (FAILED(hr)) {
            fprintf(stderr, "movie: ReadSample error 0x%08lx\n", (unsigned long)hr);
            break;
        }
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            if (stream_idx == vid_stream_idx) {
                query_video_format(sr, vid_stream_idx,
                                   &raw_w, &raw_h, &off_x, &off_y, &vid_w, &vid_h, &vid_stride);
                fprintf(stderr, "movie: video format changed -> %dx%d stride=%d\n",
                        vid_w, vid_h, (int)vid_stride);
            } else if (stream_idx == aud_stream_idx) {
                IMFMediaType *acur = NULL;
                if (SUCCEEDED(IMFSourceReader_GetCurrentMediaType(sr, aud_stream_idx, &acur)) && acur) {
                    IMFMediaType_GetUINT32(acur, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &a_rate);
                    IMFMediaType_GetUINT32(acur, &MF_MT_AUDIO_NUM_CHANNELS, &a_ch);
                    IMFMediaType_GetUINT32(acur, &MF_MT_AUDIO_BITS_PER_SAMPLE, &a_bps);
                    IMFMediaType_Release(acur);
                    audio_win32_movie_audio_set_format((int)a_rate, (int)a_ch);
                    fprintf(stderr, "movie: audio format changed -> %uHz %uch %ubps\n",
                            a_rate, a_ch, a_bps);
                }
            }
        }
        if (samp) {
            IMFMediaBuffer *mb = NULL;
            if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(samp, &mb)) && mb) {
                BYTE *ptr = NULL;
                DWORD cur_len = 0;
                if (SUCCEEDED(IMFMediaBuffer_Lock(mb, &ptr, NULL, &cur_len)) && ptr && cur_len > 0) {
                    if (stream_idx == vid_stream_idx && vid_w > 0 && vid_h > 0 && raw_h > 0) {
                        size_t row_bytes = (size_t)vid_w * 4u;
                        size_t need = row_bytes * (size_t)vid_h;
                        INT32 abs_stride = vid_stride >= 0 ? vid_stride : -vid_stride;
                        if (abs_stride == 0) abs_stride = (INT32)((size_t)raw_w * 4u);

                        mv_lock();
                        if ((g_vq_wr - g_vq_rd) < MOVIE_FRAME_SLOTS) {
                            uint32_t slot_idx = g_vq_wr % MOVIE_FRAME_SLOTS;
                            MovieFrameSlot *sl = &g_vq[slot_idx];
                            if (sl->cap < need) {
                                uint8_t *nb = (uint8_t *)realloc(sl->rgba, need);
                                if (nb) { sl->rgba = nb; sl->cap = need; }
                            }
                            if (sl->rgba && sl->cap >= need) {
                                size_t x_byte_off = (size_t)off_x * 4u;
                                for (int y = 0; y < vid_h; y++) {
                                    int src_y_top = off_y + y;
                                    int src_y = (vid_stride >= 0) ? src_y_top : (raw_h - 1 - src_y_top);
                                    size_t off = (size_t)src_y * (size_t)abs_stride + x_byte_off;
                                    if (off + row_bytes <= (size_t)cur_len) {
                                        copy_bgra_row_to_rgba(sl->rgba + (size_t)y * row_bytes, ptr + off, vid_w);
                                    }
                                }
                                sl->w = vid_w;
                                sl->h = vid_h;
                                sl->pts_100ns = ts;
                                sl->valid = 1;
                                g_vq_wr++;
                                g_first_frame_ready = 1;
                            }
                        }
                        mv_unlock();
                    } else if (stream_idx == aud_stream_idx && g_has_audio) {
                        int bpf = (int)a_ch * 2;
                        int frames = (int)cur_len / bpf;
                        int off_frames = 0;
                        while (frames > off_frames && !InterlockedCompareExchange(&g_mv_stop_req, 0, 0)) {
                            int pushed = audio_win32_movie_audio_push(
                                (const int16_t *)(ptr + (size_t)off_frames * (size_t)bpf),
                                frames - off_frames);
                            if (pushed > 0) {
                                off_frames += pushed;
                            } else {
                                Sleep(3);
                            }
                        }
                    }
                    IMFMediaBuffer_Unlock(mb);
                }
                IMFMediaBuffer_Release(mb);
            }
            IMFSample_Release(samp);
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            break;
        }
    }

    IMFSourceReader_Release(sr);
    InterlockedExchange(&g_mv_eof, 1);
    if (SUCCEEDED(co_hr)) CoUninitialize();
    return 0;
}

int movie_win32_play(const char *guest_filename) {
    if (!guest_filename || !*guest_filename) return 0;

    const char *skip_env = getenv("ASPHALT5_SKIP_MOVIES");
    if (skip_env && *skip_env && strcmp(skip_env, "0") != 0) {
        fprintf(stderr, "movie: skipped via ASPHALT5_SKIP_MOVIES (%s)\n", guest_filename);
        InterlockedExchange(&g_mv_completed_pending, 1);
        return 0;
    }

    movie_win32_stop();

    char host[512];
    if (!vfs_resolve_read_path(guest_filename, host, sizeof(host))) {
        fprintf(stderr, "movie: file not found: %s\n", guest_filename);
        InterlockedExchange(&g_mv_completed_pending, 1);
        return 0;
    }

    wchar_t wrel[512];
    if (MultiByteToWideChar(CP_UTF8, 0, host, -1, wrel, 512) == 0) {
        if (MultiByteToWideChar(CP_ACP, 0, host, -1, wrel, 512) == 0) {
            InterlockedExchange(&g_mv_completed_pending, 1);
            return 0;
        }
    }
    if (GetFullPathNameW(wrel, 512, g_mv_wpath, NULL) == 0) {
        wcsncpy(g_mv_wpath, wrel, 511);
        g_mv_wpath[511] = L'\0';
    }
    snprintf(g_mv_path, sizeof(g_mv_path), "%s", host);

    if (!g_mv_mf_ready) {
        HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
        if (FAILED(hr)) {
            fprintf(stderr, "movie: MFStartup failed 0x%08lx\n", (unsigned long)hr);
            InterlockedExchange(&g_mv_completed_pending, 1);
            return 0;
        }
        g_mv_mf_ready = 1;
    }
    if (!g_qpc_init) {
        QueryPerformanceFrequency(&g_qpc_freq);
        g_qpc_init = 1;
    }

    mv_lock();
    g_vq_wr = 0;
    g_vq_rd = 0;
    g_first_frame_ready = 0;
    mv_unlock();

    g_disp_has_frame = 0;
    g_disp_tex_dirty = 0;
    g_disp_dumped = 0;
    g_disp_frame_cnt = 0;
    g_clock_started = 0;
    g_first_pts_100ns = 0;
    g_last_pts_100ns = 0;
    g_eof_seen_ms = 0;
    g_has_audio = 0;

    InterlockedExchange(&g_mv_stop_req, 0);
    InterlockedExchange(&g_mv_eof, 0);
    InterlockedExchange(&g_mv_failed, 0);
    InterlockedExchange(&g_mv_completed_pending, 0);
    InterlockedExchange(&g_mv_skip_latched, 0);
    InterlockedExchange(&g_mv_playing, 1);
    g_mv_start_ms = GetTickCount();

    g_mv_thread = CreateThread(NULL, 0, decode_thread_proc, NULL, 0, NULL);
    if (!g_mv_thread) {
        InterlockedExchange(&g_mv_playing, 0);
        InterlockedExchange(&g_mv_completed_pending, 1);
        return 0;
    }
    return 1;
}

void movie_win32_stop(void) {
    int was_playing = (int)InterlockedExchange(&g_mv_playing, 0);
    InterlockedExchange(&g_mv_stop_req, 1);
    if (g_mv_thread) {
        WaitForSingleObject(g_mv_thread, 3000);
        CloseHandle(g_mv_thread);
        g_mv_thread = NULL;
    }
    audio_win32_movie_audio_end();
    mv_lock();
    g_vq_wr = 0;
    g_vq_rd = 0;
    g_first_frame_ready = 0;
    mv_unlock();
    if (was_playing) {
        InterlockedExchange(&g_mv_completed_pending, 1);
    }
}

void movie_win32_shutdown(void) {
    movie_win32_stop();
    if (g_disp_rgba) {
        free(g_disp_rgba);
        g_disp_rgba = NULL;
        g_disp_cap = 0;
    }
    for (int i = 0; i < MOVIE_FRAME_SLOTS; i++) {
        free(g_vq[i].rgba);
        g_vq[i].rgba = NULL;
        g_vq[i].cap = 0;
    }
    if (g_gl_ready) {
        if (g_gl_tex && m_glDeleteTextures) { m_glDeleteTextures(1, &g_gl_tex); g_gl_tex = 0; }
        g_gl_ready = 0;
        g_gl_ok = 0;
    }
    if (g_mv_mf_ready) {
        MFShutdown();
        g_mv_mf_ready = 0;
    }
}

int movie_win32_is_playing(void) {
    return InterlockedCompareExchange(&g_mv_playing, 0, 0) != 0;
}

void movie_win32_notify_skip_input(void) {
    if (!movie_win32_is_playing()) return;
    if ((GetTickCount() - g_mv_start_ms) >= 300u) {
        InterlockedExchange(&g_mv_skip_latched, 1);
    }
}

int movie_win32_consume_completed(void) {
    return InterlockedExchange(&g_mv_completed_pending, 0) != 0;
}

int movie_win32_tick(int skip_requested) {
    if (!movie_win32_is_playing()) return 0;

    if ((skip_requested || InterlockedExchange(&g_mv_skip_latched, 0)) &&
        (GetTickCount() - g_mv_start_ms) >= 300u) {
        fprintf(stderr, "movie: user skipped %s\n", g_mv_path);
        movie_win32_stop();
        return 0;
    }

    if (InterlockedCompareExchange(&g_mv_failed, 0, 0)) {
        movie_win32_stop();
        return 0;
    }

    for (int w = 0; w < 20; w++) {
        if (g_first_frame_ready || InterlockedCompareExchange(&g_mv_eof, 0, 0)) break;
        Sleep(4);
    }

    LARGE_INTEGER now_qpc;
    QueryPerformanceCounter(&now_qpc);

    mv_lock();
    while (g_vq_rd < g_vq_wr) {
        MovieFrameSlot *sl = &g_vq[g_vq_rd % MOVIE_FRAME_SLOTS];
        if (!g_clock_started) {
            g_clock_started = 1;
            g_play_start_qpc = now_qpc;
            g_first_pts_100ns = sl->pts_100ns;
        }
        double elapsed_sec = (double)(now_qpc.QuadPart - g_play_start_qpc.QuadPart) / (double)g_qpc_freq.QuadPart;
        LONGLONG elapsed_100ns = g_first_pts_100ns + (LONGLONG)(elapsed_sec * 10000000.0);
        if (sl->pts_100ns > elapsed_100ns) {
            break;
        }

        size_t need = (size_t)sl->w * (size_t)sl->h * 4u;
        if (g_disp_cap < need) {
            uint8_t *nb = (uint8_t *)realloc(g_disp_rgba, need);
            if (nb) { g_disp_rgba = nb; g_disp_cap = need; }
        }
        if (g_disp_rgba && g_disp_cap >= need) {
            memcpy(g_disp_rgba, sl->rgba, need);
            g_disp_w = sl->w;
            g_disp_h = sl->h;
            g_disp_has_frame = 1;
            g_disp_tex_dirty = 1;
            g_disp_frame_cnt++;
        }
        g_last_pts_100ns = sl->pts_100ns;
        g_vq_rd++;
    }
    int vq_empty = (g_vq_rd == g_vq_wr);
    mv_unlock();

    if (InterlockedCompareExchange(&g_mv_eof, 0, 0) && vq_empty) {
        DWORD now_ms = GetTickCount();
        if (g_eof_seen_ms == 0) g_eof_seen_ms = now_ms;
        uint32_t aq = audio_win32_movie_audio_queued_frames();
        if ((aq <= 256u && (now_ms - g_eof_seen_ms) >= 60u) ||
            (now_ms - g_eof_seen_ms) >= 600u) {
            fprintf(stderr, "movie: finished %s\n", g_mv_path);
            movie_win32_stop();
            return 0;
        }
    }

    return 1;
}

void movie_win32_render(int pw, int ph) {
    if (pw <= 0 || ph <= 0) return;
    if (!ensure_gl_ready()) return;

    /* Save guest GLES 1.1 state cleanly */
    GLint_m prev_act_tex = 0x84C0, prev_cli_tex = 0x84C0, prev_tex = 0, prev_buf = 0, prev_align = 4;
    GLint_m prev_mm = 0x1700, prev_tex_env = 0x2100;
    GLint_m prev_vp[4] = {0, 0, pw, ph};
    GLfloat_m prev_proj[16], prev_mv[16], prev_col[4] = {1, 1, 1, 1};
    memset(prev_proj, 0, sizeof(prev_proj));
    memset(prev_mv, 0, sizeof(prev_mv));

    if (m_glGetIntegerv) {
        m_glGetIntegerv(0x84E0u, &prev_act_tex); /* GL_ACTIVE_TEXTURE */
        m_glGetIntegerv(0x84E1u, &prev_cli_tex); /* GL_CLIENT_ACTIVE_TEXTURE */
        m_glGetIntegerv(0x0CF5u, &prev_align);   /* GL_UNPACK_ALIGNMENT */
        m_glGetIntegerv(0x0BA2u, prev_vp);       /* GL_VIEWPORT */
        m_glGetIntegerv(0x0BA0u, &prev_mm);      /* GL_MATRIX_MODE */
        m_glGetIntegerv(0x8894u, &prev_buf);     /* GL_ARRAY_BUFFER_BINDING */
    }
    if (m_glActiveTexture) m_glActiveTexture(0x84C0u);
    if (m_glClientActiveTexture) m_glClientActiveTexture(0x84C0u);
    if (m_glGetIntegerv) m_glGetIntegerv(0x8069u, &prev_tex);
    if (m_glGetTexEnviv) m_glGetTexEnviv(0x2300u, 0x2200u, &prev_tex_env);
    if (m_glGetFloatv) {
        m_glGetFloatv(0x0BA7u, prev_proj); /* GL_PROJECTION_MATRIX */
        m_glGetFloatv(0x0BA6u, prev_mv);   /* GL_MODELVIEW_MATRIX */
        m_glGetFloatv(0x0B00u, prev_col);  /* GL_CURRENT_COLOR */
    }

    GLboolean_m was_scissor = m_glIsEnabled ? m_glIsEnabled(0x0C11u) : 0;
    GLboolean_m was_depth   = m_glIsEnabled ? m_glIsEnabled(0x0B71u) : 0;
    GLboolean_m was_cull    = m_glIsEnabled ? m_glIsEnabled(0x0B44u) : 0;
    GLboolean_m was_blend   = m_glIsEnabled ? m_glIsEnabled(0x0BE2u) : 0;
    GLboolean_m was_light   = m_glIsEnabled ? m_glIsEnabled(0x0B50u) : 0;
    GLboolean_m was_fog     = m_glIsEnabled ? m_glIsEnabled(0x0B60u) : 0;
    GLboolean_m was_alpha   = m_glIsEnabled ? m_glIsEnabled(0x0BC0u) : 0;
    GLboolean_m was_stencil = m_glIsEnabled ? m_glIsEnabled(0x0B90u) : 0;
    GLboolean_m was_tex2d   = m_glIsEnabled ? m_glIsEnabled(0x0DE1u) : 0;
    GLboolean_m was_va      = m_glIsEnabled ? m_glIsEnabled(0x8074u) : 0;
    GLboolean_m was_na      = m_glIsEnabled ? m_glIsEnabled(0x8075u) : 0;
    GLboolean_m was_ca      = m_glIsEnabled ? m_glIsEnabled(0x8076u) : 0;
    GLboolean_m was_ta      = m_glIsEnabled ? m_glIsEnabled(0x8078u) : 0;

    if (m_glViewport) m_glViewport(0, 0, pw, ph);
    if (m_glDisable) {
        m_glDisable(0x0C11u);
        m_glDisable(0x0B71u);
        m_glDisable(0x0B44u);
        m_glDisable(0x0BE2u);
        m_glDisable(0x0B50u);
        m_glDisable(0x0B60u);
        m_glDisable(0x0BC0u);
        m_glDisable(0x0B90u);
    }
    if (m_glColorMask) m_glColorMask(1, 1, 1, 1);

    if (m_glClearColor && m_glClear) {
        m_glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        m_glClear(0x4000u);
    }

    if (g_disp_has_frame && g_disp_w > 0 && g_disp_h > 0 && g_disp_rgba) {
        if (m_glEnable) m_glEnable(0x0DE1u);
        m_glBindTexture(0x0DE1u, g_gl_tex);
        if (g_disp_tex_dirty) {
            if (m_glPixelStorei) m_glPixelStorei(0x0CF5u, 4);
            if (g_gl_tex_w != g_disp_w || g_gl_tex_h != g_disp_h || !m_glTexSubImage2D) {
                m_glTexImage2D(0x0DE1u, 0, 0x1908, g_disp_w, g_disp_h, 0, 0x1908u, 0x1401u, g_disp_rgba);
                g_gl_tex_w = g_disp_w;
                g_gl_tex_h = g_disp_h;
            } else {
                m_glTexSubImage2D(0x0DE1u, 0, 0, 0, g_disp_w, g_disp_h, 0x1908u, 0x1401u, g_disp_rgba);
            }
            g_disp_tex_dirty = 0;
        }

        double win_ar = (double)pw / (double)ph;
        double vid_ar = (double)g_disp_w / (double)g_disp_h;
        float sx = 1.0f, sy = 1.0f;
        if (vid_ar > win_ar) {
            sy = (float)(win_ar / vid_ar);
        } else if (vid_ar < win_ar) {
            sx = (float)(vid_ar / win_ar);
        }

        const float pos[8] = {
            -sx,  sy,
            -sx, -sy,
             sx,  sy,
             sx, -sy,
        };
        const float uv[8] = {
            0.0f, 0.0f,
            0.0f, 1.0f,
            1.0f, 0.0f,
            1.0f, 1.0f,
        };

        if (m_glMatrixMode && m_glLoadIdentity && m_glOrthof) {
            m_glMatrixMode(0x1701u); /* GL_PROJECTION */
            m_glLoadIdentity();
            m_glOrthof(-1.0f, 1.0f, -1.0f, 1.0f, -1.0f, 1.0f);
            m_glMatrixMode(0x1700u); /* GL_MODELVIEW */
            m_glLoadIdentity();
        }
        if (m_glColor4f) m_glColor4f(1.0f, 1.0f, 1.0f, 1.0f);
        if (m_glTexEnvi) m_glTexEnvi(0x2300u, 0x2200u, 0x1E01); /* GL_REPLACE */
        if (m_glBindBuffer) m_glBindBuffer(0x8892u, 0);

        if (m_glDisableClientState) {
            m_glDisableClientState(0x8075u);
            m_glDisableClientState(0x8076u);
        }
        if (m_glEnableClientState) {
            m_glEnableClientState(0x8074u);
            m_glEnableClientState(0x8078u);
        }
        m_glVertexPointer(2, 0x1406u, 0, pos);
        m_glTexCoordPointer(2, 0x1406u, 0, uv);
        m_glDrawArrays(0x0005u, 0, 4); /* GL_TRIANGLE_STRIP */

        if (!g_disp_dumped) {
            const char *dump_p = getenv("ASPHALT5_DUMP_MOVIE_PPM");
            const char *dump_at_s = getenv("ASPHALT5_DUMP_MOVIE_FRAME_NUM");
            int dump_at = dump_at_s ? atoi(dump_at_s) : 1;
            if (dump_at < 1) dump_at = 1;
            if (dump_p && *dump_p && g_disp_frame_cnt >= dump_at) {
                fprintf(stderr, "movie: dumping frame #%d %dx%d to %s (win=%dx%d)\n",
                        g_disp_frame_cnt, g_disp_w, g_disp_h, dump_p, pw, ph);
                gl_bridge_dump_ppm(dump_p, pw, ph);
                g_disp_dumped = 1;
            }
        }
    }

    /* Restore guest GLES 1.1 state */
    if (m_glTexEnvi) m_glTexEnvi(0x2300u, 0x2200u, prev_tex_env);
    m_glBindTexture(0x0DE1u, (GLuint_m)prev_tex);
    if (m_glBindBuffer) m_glBindBuffer(0x8892u, (GLuint_m)prev_buf);
    if (m_glPixelStorei) m_glPixelStorei(0x0CF5u, prev_align);
    if (m_glViewport) m_glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
    if (m_glColor4f) m_glColor4f(prev_col[0], prev_col[1], prev_col[2], prev_col[3]);
    if (m_glMatrixMode && m_glLoadMatrixf) {
        m_glMatrixMode(0x1701u);
        m_glLoadMatrixf(prev_proj);
        m_glMatrixMode(0x1700u);
        m_glLoadMatrixf(prev_mv);
        m_glMatrixMode((GLenum_m)prev_mm);
    }
    if (m_glEnableClientState && m_glDisableClientState) {
        if (was_va) m_glEnableClientState(0x8074u); else m_glDisableClientState(0x8074u);
        if (was_na) m_glEnableClientState(0x8075u); else m_glDisableClientState(0x8075u);
        if (was_ca) m_glEnableClientState(0x8076u); else m_glDisableClientState(0x8076u);
        if (was_ta) m_glEnableClientState(0x8078u); else m_glDisableClientState(0x8078u);
    }
    if (m_glEnable && m_glDisable) {
        if (was_tex2d) m_glEnable(0x0DE1u); else m_glDisable(0x0DE1u);
        if (was_scissor) m_glEnable(0x0C11u); else m_glDisable(0x0C11u);
        if (was_depth)   m_glEnable(0x0B71u); else m_glDisable(0x0B71u);
        if (was_cull)    m_glEnable(0x0B44u); else m_glDisable(0x0B44u);
        if (was_blend)   m_glEnable(0x0BE2u); else m_glDisable(0x0BE2u);
        if (was_light)   m_glEnable(0x0B50u); else m_glDisable(0x0B50u);
        if (was_fog)     m_glEnable(0x0B60u); else m_glDisable(0x0B60u);
        if (was_alpha)   m_glEnable(0x0BC0u); else m_glDisable(0x0BC0u);
        if (was_stencil) m_glEnable(0x0B90u); else m_glDisable(0x0B90u);
    }
    if (m_glActiveTexture) m_glActiveTexture((GLenum_m)prev_act_tex);
    if (m_glClientActiveTexture) m_glClientActiveTexture((GLenum_m)prev_cli_tex);
}

#endif /* _WIN32 */
