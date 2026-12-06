/*
 * Low-latency WASAPI shared-mode (+ WinMM waveOut fallback) + stb_vorbis mixer
 * for Asphalt 5 HD 3.3.7. Decodes gamedata/raw_%03d.ogg on demand and mixes SFX + BGM.
 */
#define INITGUID
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <ksmedia.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_win32.h"
#include "edition.h"

#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"

#define MAX_SOUNDS        256
#define MAX_VOICES        32
#define MIX_CHUNK         512
#define WAVEOUT_RATE      44100
#define WAVEOUT_FRAMES    1024
#define WAVEOUT_BUFFERS   4

typedef struct {
    int16_t *pcm;
    uint32_t frames;
    int      channels;
    int      sample_rate;
    int      loaded;
    int      is_big;
    int      loop_big;
} SoundAsset;

typedef struct {
    int    active;
    int    paused;
    int    id;
    int    inst;
    int    is_big;
    int    loop;
    float  vol;
    float  pitch;
    double pos;
} Voice;

static SoundAsset       g_sounds[MAX_SOUNDS];
static Voice            g_voices[MAX_VOICES];
static CRITICAL_SECTION g_cs;
static int              g_cs_init = 0;
static HANDLE           g_thread = NULL;
static HANDLE           g_event = NULL;
static volatile LONG    g_running = 0;
static int              g_aud_trace = -1;
static DWORD            g_t0_ms = 0;

#define COMPLETED_BIG_CAP 32
static int              g_completed_big[COMPLETED_BIG_CAP];
static int              g_completed_head = 0;
static int              g_completed_tail = 0;

static void completed_big_push_locked(int id) {
    for (int i = g_completed_head; i != g_completed_tail; i = (i + 1) % COMPLETED_BIG_CAP) {
        if (g_completed_big[i] == id) return;
    }
    int next = (g_completed_tail + 1) % COMPLETED_BIG_CAP;
    if (next == g_completed_head) return;
    g_completed_big[g_completed_tail] = id;
    g_completed_tail = next;
}

static void completed_big_remove_locked(int id) {
    int out = g_completed_head;
    int new_q[COMPLETED_BIG_CAP];
    int count = 0;
    for (int i = g_completed_head; i != g_completed_tail; i = (i + 1) % COMPLETED_BIG_CAP) {
        if (id >= 0 && g_completed_big[i] != id) {
            new_q[count++] = g_completed_big[i];
        }
    }
    g_completed_head = 0;
    g_completed_tail = count;
    for (int i = 0; i < count; i++) g_completed_big[i] = new_q[i];
    (void)out;
}

/* WASAPI state */
static int              g_use_wasapi = 0;
static int              g_wasapi_event_mode = 0;
static HANDLE           g_wasapi_ready_ev = NULL;
static int              g_wasapi_ok = 0;
static UINT32           g_wasapi_rate = 48000;
static UINT32           g_wasapi_ch = 2;
static int              g_wasapi_is_float = 1;
static int              g_wasapi_bits = 32;
static UINT32           g_wasapi_buf_frames = 0;

/* WinMM fallback state */
static HWAVEOUT         g_wo = NULL;
static WAVEHDR          g_hdrs[WAVEOUT_BUFFERS];
static int16_t          g_bufs[WAVEOUT_BUFFERS][WAVEOUT_FRAMES * 2];

/* PCM streaming ring buffer (for Android AudioTrack / native VoxEngine output) */
#define STREAM_RING_FRAMES 65536u
static int16_t          g_stream_ring[STREAM_RING_FRAMES * 2u];
static uint32_t         g_stream_wr = 0u;
static uint32_t         g_stream_rd = 0u;
static int              g_stream_rate = 44100;
static int              g_stream_ch = 2;
static volatile LONG    g_stream_active = 0;
static int              g_stream_primed = 0;
static double           g_stream_pos = 0.0;
static float            g_stream_last_l = 0.0f;
static float            g_stream_last_r = 0.0f;
static uint64_t         g_stream_underruns = 0;
static uint64_t         g_stream_mix_calls = 0;
static uint64_t         g_stream_waits = 0;
static uint64_t         g_stream_writes = 0;

/* Dedicated movie MP4 PCM ring buffer + BGM/SFX ducking flag */
#define MOVIE_RING_FRAMES 65536u
static int16_t          g_movie_ring[MOVIE_RING_FRAMES * 2u];
static uint32_t         g_movie_wr = 0u;
static uint32_t         g_movie_rd = 0u;
static int              g_movie_rate = 44100;
static int              g_movie_ch = 2;
static volatile LONG    g_movie_active = 0;
static volatile LONG    g_movie_duck = 0;
static int              g_movie_primed = 0;
static double           g_movie_pos = 0.0;
static float            g_movie_last_l = 0.0f;
static float            g_movie_last_r = 0.0f;

static DWORD aud_ms(void) {
    DWORD now = GetTickCount();
    if (g_t0_ms == 0) g_t0_ms = now;
    return now - g_t0_ms;
}

static void mix_into_stereo_float(float *lr, int nframes, int out_rate) {
    memset(lr, 0, (size_t)nframes * 2u * sizeof(float));

    EnterCriticalSection(&g_cs);
    if (g_movie_duck) goto mix_streams;
    for (int v = 0; v < MAX_VOICES; v++) {
        Voice *vc = &g_voices[v];
        if (!vc->active || vc->paused) continue;
        if (vc->id < 0 || vc->id >= MAX_SOUNDS) { vc->active = 0; continue; }
        const SoundAsset *sa = &g_sounds[vc->id];
        if (!sa->loaded || !sa->pcm || sa->frames == 0) { vc->active = 0; continue; }

        double step = (double)vc->pitch * ((double)sa->sample_rate / (double)out_rate);
        if (step <= 0.01) step = 0.01;
        if (step > 8.0) step = 8.0;
        float gain = vc->vol;
        if (gain < 0.0f) gain = 0.0f;
        if (gain > 1.0f) gain = 1.0f;
        gain *= (1.0f / 32768.0f);

        for (int i = 0; i < nframes; i++) {
            uint32_t idx0 = (uint32_t)vc->pos;
            if (idx0 >= sa->frames) {
                if (vc->loop) {
                    vc->pos = fmod(vc->pos, (double)sa->frames);
                    idx0 = (uint32_t)vc->pos;
                } else {
                    vc->active = 0;
                    if (vc->is_big) completed_big_push_locked(vc->id);
                    break;
                }
            }
            uint32_t idx1 = idx0 + 1u;
            if (idx1 >= sa->frames) idx1 = vc->loop ? 0u : idx0;
            double frac = vc->pos - (double)idx0;

            float sL, sR;
            if (sa->channels >= 2) {
                float l0 = (float)sa->pcm[idx0 * 2 + 0];
                float r0 = (float)sa->pcm[idx0 * 2 + 1];
                float l1 = (float)sa->pcm[idx1 * 2 + 0];
                float r1 = (float)sa->pcm[idx1 * 2 + 1];
                sL = l0 + (l1 - l0) * (float)frac;
                sR = r0 + (r1 - r0) * (float)frac;
            } else {
                float m0 = (float)sa->pcm[idx0];
                float m1 = (float)sa->pcm[idx1];
                sL = sR = m0 + (m1 - m0) * (float)frac;
            }
            lr[i * 2 + 0] += sL * gain;
            lr[i * 2 + 1] += sR * gain;
            vc->pos += step;
        }
    }

mix_streams:
    if (g_movie_active) {
        uint32_t m_avail = g_movie_wr - g_movie_rd;
        if (!g_movie_primed && m_avail >= 1024u) {
            g_movie_primed = 1;
        }
        if (!g_movie_primed) {
            /* Wait for initial audio prebuffer before mixing to avoid start clicks */
        } else if (m_avail == 0u) {
            g_movie_primed = 0;
            if (g_movie_last_l != 0.0f || g_movie_last_r != 0.0f) {
                int fade = nframes < 64 ? nframes : 64;
                for (int i = 0; i < fade; i++) {
                    float t = (float)(fade - i) / (float)fade;
                    lr[i * 2 + 0] += g_movie_last_l * t;
                    lr[i * 2 + 1] += g_movie_last_r * t;
                }
                g_movie_last_l = 0.0f;
                g_movie_last_r = 0.0f;
            }
        } else if (out_rate > 0) {
            double step = (double)g_movie_rate / (double)out_rate;
            if (step < 0.05) step = 0.05;
            if (step > 4.0) step = 4.0;
            const float mgain = 1.0f / 32768.0f;
            int partial_underrun = 0;
            int fade_idx = 0;
            for (int i = 0; i < nframes; i++) {
                uint32_t idx0 = (uint32_t)g_movie_pos;
                if (idx0 >= m_avail) {
                    if (partial_underrun == 0) fade_idx = i;
                    partial_underrun = nframes - fade_idx;
                    break;
                }
                uint32_t idx1 = (idx0 + 1u < m_avail) ? (idx0 + 1u) : idx0;
                double frac = g_movie_pos - (double)idx0;
                uint32_t s0 = (g_movie_rd + idx0) & (MOVIE_RING_FRAMES - 1u);
                uint32_t s1 = (g_movie_rd + idx1) & (MOVIE_RING_FRAMES - 1u);
                float l0 = (float)g_movie_ring[s0 * 2u + 0u];
                float r0 = (float)g_movie_ring[s0 * 2u + 1u];
                float l1 = (float)g_movie_ring[s1 * 2u + 0u];
                float r1 = (float)g_movie_ring[s1 * 2u + 1u];
                g_movie_last_l = (l0 + (l1 - l0) * (float)frac) * mgain;
                g_movie_last_r = (r0 + (r1 - r0) * (float)frac) * mgain;
                lr[i * 2 + 0] += g_movie_last_l;
                lr[i * 2 + 1] += g_movie_last_r;
                g_movie_pos += step;
            }
            if (partial_underrun > 0 && (g_movie_last_l != 0.0f || g_movie_last_r != 0.0f)) {
                int fade = partial_underrun < 64 ? partial_underrun : 64;
                for (int j = 0; j < fade; j++) {
                    float t = (float)(fade - j) / (float)fade;
                    lr[(fade_idx + j) * 2 + 0] += g_movie_last_l * t;
                    lr[(fade_idx + j) * 2 + 1] += g_movie_last_r * t;
                }
                g_movie_last_l = 0.0f;
                g_movie_last_r = 0.0f;
                g_movie_primed = 0;
            }
            uint32_t consumed = (uint32_t)g_movie_pos;
            if (consumed > m_avail) consumed = m_avail;
            g_movie_rd += consumed;
            g_movie_pos -= (double)consumed;
            if (g_movie_rd == g_movie_wr) g_movie_pos = 0.0;
        }
    }

    if (g_stream_active) {
        uint32_t avail = g_stream_wr - g_stream_rd;
        g_stream_mix_calls++;
        if (!g_stream_primed) {
            if (avail >= 2048u) g_stream_primed = 1;
        }
        if (!g_stream_primed) {
            /* Waiting for initial ~46ms prebuffer before starting playback */
        } else if (avail == 0u) {
            g_stream_underruns++;
            g_stream_primed = 0;
            if (g_stream_last_l != 0.0f || g_stream_last_r != 0.0f) {
                int fade = nframes < 64 ? nframes : 64;
                for (int i = 0; i < fade; i++) {
                    float t = (float)(fade - i) / (float)fade;
                    lr[i * 2 + 0] += g_stream_last_l * t;
                    lr[i * 2 + 1] += g_stream_last_r * t;
                }
                g_stream_last_l = 0.0f;
                g_stream_last_r = 0.0f;
            }
            if (g_aud_trace > 0 && g_stream_underruns <= 20) {
                fprintf(stderr, "audio_win32: stream EMPTY underrun #%llu (mix #%llu, nframes=%d)\n",
                        (unsigned long long)g_stream_underruns,
                        (unsigned long long)g_stream_mix_calls, nframes);
            }
        } else {
            double step = (double)g_stream_rate / (double)out_rate;
            if (step < 0.05) step = 0.05;
            if (step > 4.0) step = 4.0;
            const float sgain = 1.0f / 32768.0f;
            int partial_underrun = 0;
            int fade_idx = 0;
            for (int i = 0; i < nframes; i++) {
                uint32_t idx0 = (uint32_t)g_stream_pos;
                if (idx0 >= avail) {
                    if (partial_underrun == 0) fade_idx = i;
                    partial_underrun = nframes - fade_idx;
                    break;
                }
                uint32_t idx1 = (idx0 + 1u < avail) ? (idx0 + 1u) : idx0;
                double frac = g_stream_pos - (double)idx0;
                uint32_t s0 = (g_stream_rd + idx0) & (STREAM_RING_FRAMES - 1u);
                uint32_t s1 = (g_stream_rd + idx1) & (STREAM_RING_FRAMES - 1u);
                float l0 = (float)g_stream_ring[s0 * 2u + 0u];
                float r0 = (float)g_stream_ring[s0 * 2u + 1u];
                float l1 = (float)g_stream_ring[s1 * 2u + 0u];
                float r1 = (float)g_stream_ring[s1 * 2u + 1u];
                g_stream_last_l = (l0 + (l1 - l0) * (float)frac) * sgain;
                g_stream_last_r = (r0 + (r1 - r0) * (float)frac) * sgain;
                lr[i * 2 + 0] += g_stream_last_l;
                lr[i * 2 + 1] += g_stream_last_r;
                g_stream_pos += step;
            }
            uint32_t adv = (uint32_t)g_stream_pos;
            if (adv > avail) adv = avail;
            g_stream_rd += adv;
            g_stream_pos -= (double)adv;
            if (partial_underrun > 0) {
                g_stream_underruns++;
                g_stream_primed = 0;
                int fade = partial_underrun < 64 ? partial_underrun : 64;
                for (int k = 0; k < fade; k++) {
                    float t = (float)(fade - k) / (float)fade;
                    lr[(fade_idx + k) * 2 + 0] += g_stream_last_l * t;
                    lr[(fade_idx + k) * 2 + 1] += g_stream_last_r * t;
                }
                g_stream_last_l = 0.0f;
                g_stream_last_r = 0.0f;
                if (g_aud_trace > 0 && g_stream_underruns <= 25) {
                    fprintf(stderr, "audio_win32: stream PARTIAL underrun #%llu: avail=%u needed~%.1f short=%d out_rate=%d srate=%d\n",
                            (unsigned long long)g_stream_underruns, (unsigned)avail,
                            nframes * step, partial_underrun, out_rate, g_stream_rate);
                }
            }
        }
    }

    LeaveCriticalSection(&g_cs);
}

static void mix_render(void *dst, int total_frames, int out_ch, int out_rate, int is_float, int bits) {
    float lr[MIX_CHUNK * 2];
    int done = 0;
    while (done < total_frames) {
        int chunk = total_frames - done;
        if (chunk > MIX_CHUNK) chunk = MIX_CHUNK;
        mix_into_stereo_float(lr, chunk, out_rate);

        if (is_float && bits == 32) {
            float *out = (float *)dst + (size_t)done * (size_t)out_ch;
            for (int i = 0; i < chunk; i++) {
                float l = lr[i * 2 + 0];
                float r = lr[i * 2 + 1];
                if (l > 1.0f) l = 1.0f; else if (l < -1.0f) l = -1.0f;
                if (r > 1.0f) r = 1.0f; else if (r < -1.0f) r = -1.0f;
                if (out_ch == 1) {
                    out[i] = 0.5f * (l + r);
                } else {
                    out[i * out_ch + 0] = l;
                    out[i * out_ch + 1] = r;
                    for (int c = 2; c < out_ch; c++) out[i * out_ch + c] = 0.0f;
                }
            }
        } else if (!is_float && bits == 16) {
            int16_t *out = (int16_t *)dst + (size_t)done * (size_t)out_ch;
            for (int i = 0; i < chunk; i++) {
                float l = lr[i * 2 + 0] * 32767.0f;
                float r = lr[i * 2 + 1] * 32767.0f;
                int32_t il = (int32_t)l, ir = (int32_t)r;
                if (il > 32767) il = 32767; else if (il < -32768) il = -32768;
                if (ir > 32767) ir = 32767; else if (ir < -32768) ir = -32768;
                if (out_ch == 1) {
                    out[i] = (int16_t)((il + ir) / 2);
                } else {
                    out[i * out_ch + 0] = (int16_t)il;
                    out[i * out_ch + 1] = (int16_t)ir;
                    for (int c = 2; c < out_ch; c++) out[i * out_ch + c] = 0;
                }
            }
        } else {
            size_t bps = (size_t)(bits / 8) * (size_t)out_ch;
            memset((uint8_t *)dst + (size_t)done * bps, 0, (size_t)chunk * bps);
        }
        done += chunk;
    }
}

static DWORD WINAPI wasapi_thread_proc(LPVOID arg) {
    (void)arg;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);

    IMMDeviceEnumerator *enumerator = NULL;
    IMMDevice *device = NULL;
    IAudioClient *client = NULL;
    IAudioRenderClient *render = NULL;
    WAVEFORMATEX *pwfx = NULL;

    HRESULT hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                                  &IID_IMMDeviceEnumerator, (void **)&enumerator);
    if (FAILED(hr) || !enumerator) goto fail;
    hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &device);
    if (FAILED(hr) || !device) goto fail;
    hr = IMMDevice_Activate(device, &IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&client);
    if (FAILED(hr) || !client) goto fail;
    hr = IAudioClient_GetMixFormat(client, &pwfx);
    if (FAILED(hr) || !pwfx) goto fail;

    int is_float = 0;
    static const GUID k_sub_ieee_float = {
        0x00000003u, 0x0000u, 0x0010u, {0x80u, 0x00u, 0x00u, 0xAAu, 0x00u, 0x38u, 0x9Bu, 0x71u}
    };
    if (pwfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        is_float = 1;
    } else if (pwfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && pwfx->cbSize >= 22) {
        const WAVEFORMATEXTENSIBLE *wfxe = (const WAVEFORMATEXTENSIBLE *)pwfx;
        if (IsEqualGUID(&wfxe->SubFormat, &k_sub_ieee_float)) is_float = 1;
    }
    if (!((is_float && pwfx->wBitsPerSample == 32) || (!is_float && pwfx->wBitsPerSample == 16))) {
        goto fail;
    }

    REFERENCE_TIME def_period = 100000, min_period = 0;
    IAudioClient_GetDevicePeriod(client, &def_period, &min_period);
    if (def_period < 100000) def_period = 100000;

    int event_mode = 1;
    hr = IAudioClient_Initialize(client, AUDCLNT_SHAREMODE_SHARED,
                                 AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                 def_period * 2, 0, pwfx, NULL);
    if (FAILED(hr)) {
        event_mode = 0;
        hr = IAudioClient_Initialize(client, AUDCLNT_SHAREMODE_SHARED, 0,
                                     def_period * 3, 0, pwfx, NULL);
        if (FAILED(hr)) goto fail;
    }

    UINT32 buf_frames = 0;
    hr = IAudioClient_GetBufferSize(client, &buf_frames);
    if (FAILED(hr) || buf_frames == 0) goto fail;

    if (event_mode) {
        hr = IAudioClient_SetEventHandle(client, g_event);
        if (FAILED(hr)) goto fail;
    }

    hr = IAudioClient_GetService(client, &IID_IAudioRenderClient, (void **)&render);
    if (FAILED(hr) || !render) goto fail;

    g_wasapi_rate = pwfx->nSamplesPerSec;
    g_wasapi_ch = pwfx->nChannels;
    g_wasapi_is_float = is_float;
    g_wasapi_bits = pwfx->wBitsPerSample;
    g_wasapi_buf_frames = buf_frames;
    g_wasapi_event_mode = event_mode;

    BYTE *pdata = NULL;
    if (SUCCEEDED(IAudioRenderClient_GetBuffer(render, buf_frames, &pdata))) {
        mix_render(pdata, (int)buf_frames, (int)g_wasapi_ch, (int)g_wasapi_rate,
                   g_wasapi_is_float, g_wasapi_bits);
        IAudioRenderClient_ReleaseBuffer(render, buf_frames, 0);
    }

    hr = IAudioClient_Start(client);
    if (FAILED(hr)) goto fail;

    g_wasapi_ok = 1;
    if (g_wasapi_ready_ev) SetEvent(g_wasapi_ready_ev);

    fprintf(stderr, "audio_win32: WASAPI shared (%u Hz, %u ch, %s%d, %u frames ~%u ms, %s)\n",
            (unsigned)g_wasapi_rate, (unsigned)g_wasapi_ch,
            g_wasapi_is_float ? "f" : "s", g_wasapi_bits,
            (unsigned)g_wasapi_buf_frames,
            (unsigned)((g_wasapi_buf_frames * 1000u) / (g_wasapi_rate ? g_wasapi_rate : 48000u)),
            event_mode ? "event" : "poll");

    while (g_running) {
        if (event_mode) {
            WaitForSingleObject(g_event, 50);
        } else {
            Sleep(5);
        }
        if (!g_running) break;

        UINT32 pad = 0;
        if (FAILED(IAudioClient_GetCurrentPadding(client, &pad))) break;
        if (pad >= buf_frames) continue;
        UINT32 avail = buf_frames - pad;
        if (avail == 0) continue;

        pdata = NULL;
        if (SUCCEEDED(IAudioRenderClient_GetBuffer(render, avail, &pdata)) && pdata) {
            mix_render(pdata, (int)avail, (int)g_wasapi_ch, (int)g_wasapi_rate,
                       g_wasapi_is_float, g_wasapi_bits);
            IAudioRenderClient_ReleaseBuffer(render, avail, 0);
        }
    }

    IAudioClient_Stop(client);
    CoTaskMemFree(pwfx);
    IAudioRenderClient_Release(render);
    IAudioClient_Release(client);
    IMMDevice_Release(device);
    IMMDeviceEnumerator_Release(enumerator);
    CoUninitialize();
    return 0;

fail:
    if (pwfx) CoTaskMemFree(pwfx);
    if (render) IAudioRenderClient_Release(render);
    if (client) IAudioClient_Release(client);
    if (device) IMMDevice_Release(device);
    if (enumerator) IMMDeviceEnumerator_Release(enumerator);
    CoUninitialize();
    g_wasapi_ok = 0;
    if (g_wasapi_ready_ev) SetEvent(g_wasapi_ready_ev);
    return 1;
}

static DWORD WINAPI waveout_thread_proc(LPVOID arg) {
    (void)arg;
    while (g_running) {
        int submitted = 0;
        for (int i = 0; i < WAVEOUT_BUFFERS; i++) {
            if (g_hdrs[i].dwFlags & WHDR_DONE) {
                mix_render(g_bufs[i], WAVEOUT_FRAMES, 2, WAVEOUT_RATE, 0, 16);
                g_hdrs[i].dwFlags &= ~WHDR_DONE;
                waveOutWrite(g_wo, &g_hdrs[i], sizeof(WAVEHDR));
                submitted = 1;
            }
        }
        if (!submitted) {
            WaitForSingleObject(g_event, 10);
        }
    }
    return 0;
}

void audio_win32_init(void) {
    if (g_thread) return;
    if (!g_cs_init) {
        InitializeCriticalSection(&g_cs);
        g_cs_init = 1;
    }
    if (getenv("ASPHALT5_NO_AUDIO") != NULL) return;
    if (g_aud_trace < 0) g_aud_trace = (getenv("ASPHALT5_AUDIO_TRACE") != NULL) ? 1 : 0;

    timeBeginPeriod(1);
    g_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    g_wasapi_ready_ev = CreateEventA(NULL, FALSE, FALSE, NULL);

    if (getenv("ASPHALT5_FORCE_WAVEOUT") == NULL) {
        g_running = 1;
        g_wasapi_ok = 0;
        g_thread = CreateThread(NULL, 0, wasapi_thread_proc, NULL, 0, NULL);
        if (g_thread) {
            SetThreadPriority(g_thread, THREAD_PRIORITY_HIGHEST);
            if (g_wasapi_ready_ev) WaitForSingleObject(g_wasapi_ready_ev, 2000);
            if (g_wasapi_ok) {
                g_use_wasapi = 1;
                if (g_wasapi_ready_ev) { CloseHandle(g_wasapi_ready_ev); g_wasapi_ready_ev = NULL; }
                return;
            }
            g_running = 0;
            WaitForSingleObject(g_thread, 1000);
            CloseHandle(g_thread);
            g_thread = NULL;
        }
    }
    if (g_wasapi_ready_ev) { CloseHandle(g_wasapi_ready_ev); g_wasapi_ready_ev = NULL; }

    /* WinMM waveOut fallback */
    WAVEFORMATEX wfx;
    memset(&wfx, 0, sizeof(wfx));
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = WAVEOUT_RATE;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 4;
    wfx.nAvgBytesPerSec = WAVEOUT_RATE * 4;

    if (waveOutOpen(&g_wo, WAVE_MAPPER, &wfx, (DWORD_PTR)g_event, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        fprintf(stderr, "audio_win32: audio open failed (disabled)\n");
        g_wo = NULL;
        if (g_event) { CloseHandle(g_event); g_event = NULL; }
        timeEndPeriod(1);
        return;
    }

    memset(g_hdrs, 0, sizeof(g_hdrs));
    memset(g_bufs, 0, sizeof(g_bufs));
    for (int i = 0; i < WAVEOUT_BUFFERS; i++) {
        g_hdrs[i].lpData = (LPSTR)g_bufs[i];
        g_hdrs[i].dwBufferLength = sizeof(g_bufs[i]);
        waveOutPrepareHeader(g_wo, &g_hdrs[i], sizeof(WAVEHDR));
        waveOutWrite(g_wo, &g_hdrs[i], sizeof(WAVEHDR));
    }

    g_use_wasapi = 0;
    g_running = 1;
    g_thread = CreateThread(NULL, 0, waveout_thread_proc, NULL, 0, NULL);
    if (g_thread) SetThreadPriority(g_thread, THREAD_PRIORITY_HIGHEST);
    fprintf(stderr, "audio_win32: WinMM waveOut fallback (%d Hz stereo, %d ms buffer)\n",
            WAVEOUT_RATE, (WAVEOUT_FRAMES * WAVEOUT_BUFFERS * 1000) / WAVEOUT_RATE);
}

void audio_win32_shutdown(void) {
    g_stream_active = 0;
    if (!g_thread && !g_wo) return;
    g_running = 0;
    if (g_event) SetEvent(g_event);
    if (g_thread) {
        WaitForSingleObject(g_thread, 1000);
        CloseHandle(g_thread);
        g_thread = NULL;
    }
    if (g_wo) {
        waveOutReset(g_wo);
        for (int i = 0; i < WAVEOUT_BUFFERS; i++) {
            waveOutUnprepareHeader(g_wo, &g_hdrs[i], sizeof(WAVEHDR));
        }
        waveOutClose(g_wo);
        g_wo = NULL;
    }
    if (g_event) { CloseHandle(g_event); g_event = NULL; }
    timeEndPeriod(1);
}

static void load_ogg_asset(int id, int is_big) {
    if (id < 0 || id >= MAX_SOUNDS) return;
    if (g_sounds[id].loaded) return;

    const char *gd = getenv("ASPHALT5_GAMEDATA");
    if (!gd || !*gd) gd = EDITION_GAMEDATA_DIR;
    char path[512];
    snprintf(path, sizeof(path), "%s/raw_%03d.ogg", gd, id);

    DWORD t0 = GetTickCount();
    int ch = 0, rate = 0;
    short *pcm = NULL;
    int frames = stb_vorbis_decode_filename(path, &ch, &rate, &pcm);
    if (frames <= 0 || !pcm) {
        snprintf(path, sizeof(path), "%s/raw_%03d.glsnd", gd, id);
        frames = stb_vorbis_decode_filename(path, &ch, &rate, &pcm);
    }
#ifdef EDITION_324
    if (frames <= 0 || !pcm) {
        snprintf(path, sizeof(path), "gamedata_324/raw_%03d.ogg", id);
        frames = stb_vorbis_decode_filename(path, &ch, &rate, &pcm);
    }
#endif
    if (frames <= 0 || !pcm) {
        return;
    }
    if (g_aud_trace > 0) {
        fprintf(stderr, "[%5lu ms] load_ogg(id=%d big=%d) -> %d frames @ %d Hz %d ch (took %lu ms)\n",
                (unsigned long)aud_ms(), id, is_big, frames, rate, ch, (unsigned long)(GetTickCount() - t0));
    }

    if (g_cs_init) EnterCriticalSection(&g_cs);
    g_sounds[id].pcm = pcm;
    const char *clip_env = is_big ? getenv("ASPHALT5_TEST_CLIP_MS") : NULL;
    if (clip_env && atoi(clip_env) > 0 && rate > 0) {
        uint64_t cap_frames = ((uint64_t)rate * (uint64_t)atoi(clip_env)) / 1000u;
        if (cap_frames > 0 && cap_frames < (uint64_t)frames) frames = (int)cap_frames;
    }
    g_sounds[id].frames = (uint32_t)frames;
    g_sounds[id].channels = ch;
    g_sounds[id].sample_rate = rate > 0 ? rate : 44100;
    g_sounds[id].loaded = 1;
    g_sounds[id].is_big = is_big;
    if (is_big) g_sounds[id].loop_big = 0;
    if (g_cs_init) LeaveCriticalSection(&g_cs);
}

void audio_load_sound(int id) { load_ogg_asset(id, 0); }
void audio_load_sound_big(int id) { load_ogg_asset(id, 1); }

int audio_is_sound_loaded(int id) {
    if (id < 0 || id >= MAX_SOUNDS) return -1;
    return g_sounds[id].loaded ? 0 : -1;
}

int audio_is_sound_loaded_big(int id) {
    if (id < 0 || id >= MAX_SOUNDS) return -1;
    return g_sounds[id].loaded ? 0 : -1;
}

static void start_voice(int id, int inst, int is_big, float vol) {
    if (id < 0 || id >= MAX_SOUNDS) return;
    if (!g_sounds[id].loaded) load_ogg_asset(id, is_big);
    if (!g_sounds[id].loaded || !g_cs_init) return;

    EnterCriticalSection(&g_cs);
    if (is_big) completed_big_remove_locked(id);
    int slot = -1;
    for (int i = 0; i < MAX_VOICES; i++) {
        if (g_voices[i].active && g_voices[i].id == id && g_voices[i].inst == inst && g_voices[i].is_big == is_big) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        for (int i = 0; i < MAX_VOICES; i++) {
            if (!g_voices[i].active) { slot = i; break; }
        }
    }
    if (slot < 0) {
        for (int i = 0; i < MAX_VOICES; i++) {
            if (!g_voices[i].is_big) { slot = i; break; }
        }
    }
    if (slot < 0) slot = 0;

    g_voices[slot].active = 1;
    g_voices[slot].paused = 0;
    g_voices[slot].id = id;
    g_voices[slot].inst = inst;
    g_voices[slot].is_big = is_big;
    g_voices[slot].loop = is_big ? g_sounds[id].loop_big : 0;
    g_voices[slot].vol = vol;
    g_voices[slot].pitch = 1.0f;
    g_voices[slot].pos = 0.0;
    if (g_aud_trace > 0) {
        fprintf(stderr, "[%5lu ms] play(id=%d inst=%d big=%d vol=%.2f slot=%d)\n",
                (unsigned long)aud_ms(), id, inst, is_big, vol, slot);
    }
    LeaveCriticalSection(&g_cs);
}

void audio_play_sound(int id, int inst, float vol) { start_voice(id, inst, 0, vol); }
void audio_play_sound_big(int id, float vol) { start_voice(id, 0, 1, vol); }

void audio_pause_sound(int id, int inst) {
    if (!g_cs_init) return;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < MAX_VOICES; i++) {
        if (g_voices[i].active && g_voices[i].id == id && (inst < 0 || g_voices[i].inst == inst)) {
            g_voices[i].paused = 1;
        }
    }
    LeaveCriticalSection(&g_cs);
}
void audio_pause_sound_big(int id) { audio_pause_sound(id, -1); }

void audio_resume_sound(int id, int inst) {
    if (!g_cs_init) return;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < MAX_VOICES; i++) {
        if (g_voices[i].active && g_voices[i].id == id && (inst < 0 || g_voices[i].inst == inst)) {
            g_voices[i].paused = 0;
        }
    }
    LeaveCriticalSection(&g_cs);
}
void audio_resume_sound_big(int id) { audio_resume_sound(id, -1); }

void audio_stop_sound(int id, int inst) {
    if (!g_cs_init) return;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < MAX_VOICES; i++) {
        if (g_voices[i].active && g_voices[i].id == id && (inst < 0 || g_voices[i].inst == inst)) {
            g_voices[i].active = 0;
        }
    }
    if (inst < 0) completed_big_remove_locked(id);
    LeaveCriticalSection(&g_cs);
}
void audio_stop_sound_big(int id) { audio_stop_sound(id, -1); }

void audio_stop_all_sounds(void) {
    if (!g_cs_init) return;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < MAX_VOICES; i++) g_voices[i].active = 0;
    completed_big_remove_locked(-1);
    LeaveCriticalSection(&g_cs);
}

void audio_stop_all_big(void) {
    audio_stop_all_big_except(-1);
}

void audio_stop_all_big_except(int except_id) {
    if (!g_cs_init) return;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < MAX_VOICES; i++) {
        if (g_voices[i].active && g_voices[i].is_big && g_voices[i].id != except_id) {
            int vid = g_voices[i].id;
            g_voices[i].active = 0;
            completed_big_remove_locked(vid);
        }
    }
    if (except_id < 0) completed_big_remove_locked(-1);
    LeaveCriticalSection(&g_cs);
}

void audio_stop_all_pool(int except_id) {
    if (!g_cs_init) return;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < MAX_VOICES; i++) {
        if (g_voices[i].active && !g_voices[i].is_big && g_voices[i].id != except_id) {
            g_voices[i].active = 0;
        }
    }
    if (g_aud_trace > 0) {
        fprintf(stderr, "[%5lu ms] stop_all_pool(except=%d)\n", (unsigned long)aud_ms(), except_id);
    }
    LeaveCriticalSection(&g_cs);
}

void audio_unload_sound(int id) {
    audio_stop_sound(id, -1);
    if (id < 0 || id >= MAX_SOUNDS || !g_cs_init) return;
    EnterCriticalSection(&g_cs);
    if (g_sounds[id].pcm) { free(g_sounds[id].pcm); g_sounds[id].pcm = NULL; }
    g_sounds[id].loaded = 0;
    g_sounds[id].frames = 0;
    g_sounds[id].loop_big = 0;
    completed_big_remove_locked(id);
    LeaveCriticalSection(&g_cs);
}
void audio_unload_sound_big(int id) { audio_unload_sound(id); }
void audio_reset_sound(int id) {
    audio_stop_sound(id, -1);
    if (id >= 0 && id < MAX_SOUNDS && g_cs_init) {
        EnterCriticalSection(&g_cs);
        g_sounds[id].loop_big = 0;
        LeaveCriticalSection(&g_cs);
    }
}

int audio_is_playing_big(int id) {
    if (id < 0 || id >= MAX_SOUNDS || !g_cs_init) return 0;
    int playing = 0;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < MAX_VOICES; i++) {
        if (g_voices[i].active && !g_voices[i].paused && g_voices[i].is_big && g_voices[i].id == id) {
            playing = 1;
            break;
        }
    }
    LeaveCriticalSection(&g_cs);
    return playing;
}

int audio_win32_poll_completed_big(void) {
    if (!g_cs_init) return -1;
    int id = -1;
    EnterCriticalSection(&g_cs);
    if (g_completed_head != g_completed_tail) {
        id = g_completed_big[g_completed_head];
        g_completed_head = (g_completed_head + 1) % COMPLETED_BIG_CAP;
    }
    if (id >= 0 && g_aud_trace > 0) {
        fprintf(stderr, "[%5lu ms] completed_big(id=%d)\n", (unsigned long)aud_ms(), id);
    }
    LeaveCriticalSection(&g_cs);
    return id;
}

void audio_set_volume(int id, int inst, float vol) {
    if (!g_cs_init) return;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < MAX_VOICES; i++) {
        if (g_voices[i].active && g_voices[i].id == id && (inst < 0 || g_voices[i].inst == inst)) {
            g_voices[i].vol = vol;
        }
    }
    LeaveCriticalSection(&g_cs);
}
void audio_set_volume_big(int id, float vol) { audio_set_volume(id, -1, vol); }

void audio_set_pitch(int id, int inst, float pitch) {
    if (!g_cs_init) return;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < MAX_VOICES; i++) {
        if (g_voices[i].active && g_voices[i].id == id && (inst < 0 || g_voices[i].inst == inst)) {
            g_voices[i].pitch = pitch;
        }
    }
    LeaveCriticalSection(&g_cs);
}

void audio_set_loop_big(int id, int loop) {
    if (id < 0 || id >= MAX_SOUNDS || !g_cs_init) return;
    EnterCriticalSection(&g_cs);
    g_sounds[id].loop_big = loop ? 1 : 0;
    for (int i = 0; i < MAX_VOICES; i++) {
        if (g_voices[i].active && g_voices[i].id == id && g_voices[i].is_big) {
            g_voices[i].loop = loop ? 1 : 0;
        }
    }
    LeaveCriticalSection(&g_cs);
}

void audio_win32_stream_open(int sample_rate, int channels) {
    if (!g_cs_init) return;
    EnterCriticalSection(&g_cs);
    g_stream_rate   = (sample_rate >= 8000 && sample_rate <= 96000) ? sample_rate : 44100;
    g_stream_ch     = (channels == 1) ? 1 : 2;
    g_stream_wr     = 0u;
    g_stream_rd     = 0u;
    g_stream_pos    = 0.0;
    g_stream_primed = 0;
    g_stream_last_l = 0.0f;
    g_stream_last_r = 0.0f;
    LeaveCriticalSection(&g_cs);
    if (g_aud_trace > 0) {
        fprintf(stderr, "audio_win32: AudioTrack stream open (%d Hz, %d ch)\n",
                g_stream_rate, g_stream_ch);
    }
    g_stream_underruns = 0;
    g_stream_mix_calls = 0;
    g_stream_waits = 0;
    g_stream_writes = 0;
}

void audio_win32_stream_set_active(int active) {
    if (g_aud_trace > 0) {
        fprintf(stderr, "audio_win32: stream_set_active(%d) avail=%u underruns=%llu writes=%llu waits=%llu\n",
                active, (unsigned)(g_stream_wr - g_stream_rd),
                (unsigned long long)g_stream_underruns,
                (unsigned long long)g_stream_writes,
                (unsigned long long)g_stream_waits);
    }
    g_stream_active = active ? 1 : 0;
    if (!active && g_cs_init) {
        EnterCriticalSection(&g_cs);
        g_stream_wr     = 0u;
        g_stream_rd     = 0u;
        g_stream_pos    = 0.0;
        g_stream_primed = 0;
        g_stream_last_l = 0.0f;
        g_stream_last_r = 0.0f;
        LeaveCriticalSection(&g_cs);
    }
}

int audio_win32_stream_write(const uint8_t *pcm, int bytes) {
    if (!pcm || bytes <= 0) return 0;
    int ch = g_stream_ch;
    int bpf = ch * 2;
    int frames = bytes / bpf;
    if (frames <= 0 || !g_cs_init) return bytes;

    int hw_ok = g_running && (g_use_wasapi ? g_wasapi_ok : (g_wo != NULL));
    if (!hw_ok) {
        Sleep(10);
        return bytes;
    }

    const int16_t *src = (const int16_t *)pcm;
    int written = 0;
    int batch_peak = 0;
    uint32_t batch_nz = 0;
    const uint32_t max_buf = 12288u; /* ~250ms cap so AudioTrack pacing matches realtime */
    while (written < frames && g_running) {
        EnterCriticalSection(&g_cs);
        uint32_t used = g_stream_wr - g_stream_rd;
        uint32_t space = (used < max_buf) ? (max_buf - used) : 0u;
        int take = frames - written;
        if ((uint32_t)take > space) take = (int)space;
        for (int i = 0; i < take; i++) {
            uint32_t slot = (g_stream_wr & (STREAM_RING_FRAMES - 1u)) * 2u;
            int16_t l = src[(written + i) * ch];
            int16_t r = (ch == 2) ? src[(written + i) * 2 + 1] : l;
            if (l != 0 || r != 0) {
                batch_nz++;
                int al = l < 0 ? -l : l;
                int ar = r < 0 ? -r : r;
                if (al > batch_peak) batch_peak = al;
                if (ar > batch_peak) batch_peak = ar;
            }
            g_stream_ring[slot + 0u] = l;
            g_stream_ring[slot + 1u] = r;
            g_stream_wr++;
        }
        LeaveCriticalSection(&g_cs);
        written += take;
        if (written < frames) {
            if (!g_stream_active) break;
            g_stream_waits++;
            Sleep(4);
        }
    }
    g_stream_writes++;
    if (g_aud_trace > 0 && (g_stream_writes <= 15 || (g_stream_writes % 50) == 0 || batch_nz > 0)) {
        static int nz_prints = 0;
        if (batch_nz == 0 || nz_prints < 15) {
            if (batch_nz > 0) nz_prints++;
            fprintf(stderr, "audio_win32: stream_write #%llu bytes=%d frames=%d wrote=%d used=%u srate=%d underruns=%llu nz=%u peak=%d\n",
                    (unsigned long long)g_stream_writes, bytes, frames, written,
                    (unsigned)(g_stream_wr - g_stream_rd), g_stream_rate,
                    (unsigned long long)g_stream_underruns, (unsigned)batch_nz, batch_peak);
        }
    }
    return written * bpf;
}

void audio_win32_set_movie_duck(int duck) {
    g_movie_duck = duck ? 1 : 0;
}

void audio_win32_movie_audio_begin(int sample_rate, int channels) {
    if (!g_cs_init) return;
    EnterCriticalSection(&g_cs);
    g_movie_rate   = (sample_rate >= 8000 && sample_rate <= 96000) ? sample_rate : 44100;
    g_movie_ch     = (channels == 1) ? 1 : 2;
    g_movie_wr     = 0u;
    g_movie_rd     = 0u;
    g_movie_primed = 0;
    g_movie_pos    = 0.0;
    g_movie_last_l = 0.0f;
    g_movie_last_r = 0.0f;
    g_movie_duck   = 1;
    g_movie_active = 1;
    LeaveCriticalSection(&g_cs);
}

void audio_win32_movie_audio_set_format(int sample_rate, int channels) {
    if (!g_cs_init) return;
    EnterCriticalSection(&g_cs);
    if (sample_rate >= 8000 && sample_rate <= 96000) {
        g_movie_rate = sample_rate;
    }
    if (channels == 1 || channels == 2) {
        g_movie_ch = channels;
    }
    LeaveCriticalSection(&g_cs);
}

void audio_win32_movie_audio_end(void) {
    g_movie_active = 0;
    g_movie_duck   = 0;
    if (!g_cs_init) return;
    EnterCriticalSection(&g_cs);
    g_movie_wr     = 0u;
    g_movie_rd     = 0u;
    g_movie_primed = 0;
    g_movie_pos    = 0.0;
    g_movie_last_l = 0.0f;
    g_movie_last_r = 0.0f;
    LeaveCriticalSection(&g_cs);
}

uint32_t audio_win32_movie_audio_queued_frames(void) {
    if (!g_cs_init || !g_movie_active) return 0u;
    EnterCriticalSection(&g_cs);
    uint32_t q = g_movie_wr - g_movie_rd;
    LeaveCriticalSection(&g_cs);
    return q;
}

int audio_win32_movie_audio_push(const int16_t *pcm, int frames) {
    if (!pcm || frames <= 0 || !g_cs_init || !g_movie_active) return 0;
    int ch = g_movie_ch;
    int pushed = 0;
    EnterCriticalSection(&g_cs);
    uint32_t used = g_movie_wr - g_movie_rd;
    uint32_t room = (used < MOVIE_RING_FRAMES) ? (MOVIE_RING_FRAMES - 1u - used) : 0u;
    int take = frames;
    if ((uint32_t)take > room) take = (int)room;
    for (int i = 0; i < take; i++) {
        uint32_t slot = (g_movie_wr & (MOVIE_RING_FRAMES - 1u)) * 2u;
        int16_t l = pcm[i * ch];
        int16_t r = (ch == 2) ? pcm[i * 2 + 1] : l;
        g_movie_ring[slot + 0u] = l;
        g_movie_ring[slot + 1u] = r;
        g_movie_wr++;
    }
    pushed = take;
    LeaveCriticalSection(&g_cs);
    return pushed;
}
