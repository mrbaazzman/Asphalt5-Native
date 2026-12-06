/* In-game OpenGL ES 1.1 Game Installer UI for Asphalt 5 HD 3.3.7.
 *
 * Uses the APK's official Gameloft Installer sprite atlas (`res/raw/interface_menu_01.png`)
 * rendered in the live ANGLE GLES 1.1 viewport before libasphalt5.so initializes:
 *   - Official cyan speed-tunnel background
 *   - 9-sliced chamfered Asphalt 5 dialog frame
 *   - 3-sliced metallic track, glowing magenta nitro progress bar, and animated spark
 *   - 3-sliced magenta (selected) & dark charcoal (unselected) buttons
 *   - Live WinHTTP Range download & streaming zlib unpack of AndroidResources_PVRT.zip
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "installer.h"
#include "edition.h"
#include "platform.h"
#include "resolution.h"

/* ---- Minimal GLES 1.1 declarations resolved via platform_gl_proc() ---- */
typedef unsigned int   GLuint;
typedef int            GLint;
typedef int            GLsizei;
typedef unsigned int   GLenum;
typedef float          GLfloat;
typedef unsigned char  GLboolean;

#define GL_FALSE                0
#define GL_TRUE                 1
#define GL_SRC_ALPHA            0x0302
#define GL_ONE_MINUS_SRC_ALPHA  0x0303
#define GL_ONE                  0x0001
#define GL_BLEND                0x0BE2
#define GL_DEPTH_TEST           0x0B71
#define GL_CULL_FACE            0x0B44
#define GL_LIGHTING             0x0B50
#define GL_TEXTURE_2D           0x0DE1
#define GL_UNSIGNED_BYTE        0x1401
#define GL_FLOAT                0x1406
#define GL_TRIANGLES            0x0004
#define GL_RGBA                 0x1908
#define GL_TEXTURE_MIN_FILTER   0x2801
#define GL_TEXTURE_MAG_FILTER   0x2800
#define GL_TEXTURE_WRAP_S       0x2802
#define GL_TEXTURE_WRAP_T       0x2803
#define GL_LINEAR               0x2601
#define GL_CLAMP_TO_EDGE        0x812F
#define GL_COLOR_BUFFER_BIT     0x00004000
#define GL_PROJECTION           0x1701
#define GL_MODELVIEW            0x1700
#define GL_VERTEX_ARRAY         0x8074
#define GL_TEXTURE_COORD_ARRAY  0x8078

typedef struct {
    void (__stdcall *Viewport)(GLint, GLint, GLsizei, GLsizei);
    void (__stdcall *ClearColor)(GLfloat, GLfloat, GLfloat, GLfloat);
    void (__stdcall *Clear)(GLuint);
    void (__stdcall *Enable)(GLenum);
    void (__stdcall *Disable)(GLenum);
    void (__stdcall *BlendFunc)(GLenum, GLenum);
    void (__stdcall *MatrixMode)(GLenum);
    void (__stdcall *LoadIdentity)(void);
    void (__stdcall *Orthof)(GLfloat, GLfloat, GLfloat, GLfloat, GLfloat, GLfloat);
    void (__stdcall *Color4f)(GLfloat, GLfloat, GLfloat, GLfloat);
    void (__stdcall *GenTextures)(GLsizei, GLuint *);
    void (__stdcall *DeleteTextures)(GLsizei, const GLuint *);
    void (__stdcall *BindTexture)(GLenum, GLuint);
    void (__stdcall *TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
    void (__stdcall *TexParameteri)(GLenum, GLenum, GLint);
    void (__stdcall *EnableClientState)(GLenum);
    void (__stdcall *DisableClientState)(GLenum);
    void (__stdcall *VertexPointer)(GLint, GLenum, GLsizei, const void *);
    void (__stdcall *TexCoordPointer)(GLint, GLenum, GLsizei, const void *);
    void (__stdcall *DrawArrays)(GLenum, GLint, GLsizei);
    void (__stdcall *ReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
} Gl1Procs;

static int load_gl1_procs(Gl1Procs *g) {
    memset(g, 0, sizeof(*g));
#define GL_SYM(field, name) do { \
    void *p = platform_gl_proc(name); \
    if (!p) return 0; \
    memcpy(&g->field, &p, sizeof(p)); \
} while (0)
    GL_SYM(Viewport, "glViewport");
    GL_SYM(ClearColor, "glClearColor");
    GL_SYM(Clear, "glClear");
    GL_SYM(Enable, "glEnable");
    GL_SYM(Disable, "glDisable");
    GL_SYM(BlendFunc, "glBlendFunc");
    GL_SYM(MatrixMode, "glMatrixMode");
    GL_SYM(LoadIdentity, "glLoadIdentity");
    GL_SYM(Orthof, "glOrthof");
    GL_SYM(Color4f, "glColor4f");
    GL_SYM(GenTextures, "glGenTextures");
    GL_SYM(DeleteTextures, "glDeleteTextures");
    GL_SYM(BindTexture, "glBindTexture");
    GL_SYM(TexImage2D, "glTexImage2D");
    GL_SYM(TexParameteri, "glTexParameteri");
    GL_SYM(EnableClientState, "glEnableClientState");
    GL_SYM(DisableClientState, "glDisableClientState");
    GL_SYM(VertexPointer, "glVertexPointer");
    GL_SYM(TexCoordPointer, "glTexCoordPointer");
    GL_SYM(DrawArrays, "glDrawArrays");
    GL_SYM(ReadPixels, "glReadPixels");
#undef GL_SYM
    return 1;
}

#define VW 854.0f
#define VH 480.0f

#define CARD_X 147.0f
#define CARD_Y 106.0f
#define CARD_W 560.0f
#define CARD_H 272.0f
#define OV_W 1120
#define OV_H 544

static float g_atlas_w = 1024.0f;
static float g_atlas_h = 1024.0f;

#ifdef EDITION_WVGA_854
#define INST_BG_X        0.0f
#define INST_BG_Y        0.0f
#define INST_BG_W      854.0f
#define INST_BG_H      480.0f
#define INST_CARD_X    634.0f
#define INST_CARD_Y    585.0f
#define INST_CARD_W    125.0f
#define INST_CARD_H    128.0f
#define INST_TRACK_X     8.0f
#define INST_TRACK_Y   496.0f
#define INST_TRACK_W   429.0f
#define INST_TRACK_H    20.0f
#define INST_BAR_X       3.0f
#define INST_BAR_Y     523.0f
#define INST_BAR_W     428.0f
#define INST_BAR_H      23.0f
#define INST_SPARK_X   168.0f
#define INST_SPARK_Y   552.0f
#define INST_SPARK_W    75.0f
#define INST_SPARK_H    22.0f
#define INST_BTN_ON_X  484.0f
#define INST_BTN_ON_Y  592.0f
#define INST_BTN_ON_W  124.0f
#define INST_BTN_ON_H   56.0f
#define INST_BTN_ON_C   28.0f
#define INST_BTN_OFF_X 476.0f
#define INST_BTN_OFF_Y 651.0f
#define INST_BTN_OFF_W 124.0f
#define INST_BTN_OFF_H  56.0f
#define INST_BTN_OFF_C  28.0f
#else
#define INST_BG_X        0.0f
#define INST_BG_Y       96.0f
#define INST_BG_W     1024.0f
#define INST_BG_H      576.0f
#define INST_CARD_X    633.0f
#define INST_CARD_Y    873.0f
#define INST_CARD_W    126.0f
#define INST_CARD_H    128.0f
#define INST_TRACK_X     8.0f
#define INST_TRACK_Y   779.0f
#define INST_TRACK_W   442.0f
#define INST_TRACK_H    25.0f
#define INST_BAR_X       3.0f
#define INST_BAR_Y     810.0f
#define INST_BAR_W     429.0f
#define INST_BAR_H      24.0f
#define INST_SPARK_X   167.0f
#define INST_SPARK_Y   839.0f
#define INST_SPARK_W    77.0f
#define INST_SPARK_H    24.0f
#define INST_BTN_ON_X  470.0f
#define INST_BTN_ON_Y  880.0f
#define INST_BTN_ON_W  138.0f
#define INST_BTN_ON_H   58.0f
#define INST_BTN_ON_C   30.0f
#define INST_BTN_OFF_X 470.0f
#define INST_BTN_OFF_Y 938.0f
#define INST_BTN_OFF_W 130.0f
#define INST_BTN_OFF_H  57.0f
#define INST_BTN_OFF_C  30.0f
#endif

static GLuint make_rgba_tex(const Gl1Procs *g, const uint8_t *rgba, int w, int h) {
    GLuint tex = 0;
    g->GenTextures(1, &tex);
    g->BindTexture(GL_TEXTURE_2D, tex);
    g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    g->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    g->TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    return tex;
}

static GLuint load_ui_png_tex(const Gl1Procs *g, const char *apk_path, const char *entry_name) {
    uint8_t *raw = NULL;
    size_t raw_len = 0;
    if (!installer_read_asset(apk_path, EDITION_EXTRACT_DIR, entry_name, &raw, &raw_len)) return 0;
    uint8_t *rgba = NULL;
    int w = 0, h = 0;
    int ok = installer_decode_png_mem(raw, raw_len, &rgba, &w, &h);
    free(raw);
    if (!ok) return 0;
    g_atlas_w = (float)w;
    g_atlas_h = (float)h;
    GLuint tex = make_rgba_tex(g, rgba, w, h);
    free(rgba);
    return tex;
}

static void draw_quad_uv(const Gl1Procs *g, GLuint tex,
                         float x, float y, float w, float h,
                         float u0, float v0, float u1, float v1,
                         float r, float gr, float b, float a) {
    float pos[12] = {
        x,     y,
        x + w, y,
        x + w, y + h,
        x,     y,
        x + w, y + h,
        x,     y + h
    };
    float uv[12] = {
        u0, v0,
        u1, v0,
        u1, v1,
        u0, v0,
        u1, v1,
        u0, v1
    };
    g->BindTexture(GL_TEXTURE_2D, tex);
    g->Color4f(r, gr, b, a);
    g->VertexPointer(2, GL_FLOAT, 0, pos);
    g->TexCoordPointer(2, GL_FLOAT, 0, uv);
    g->DrawArrays(GL_TRIANGLES, 0, 6);
}

static void draw_atlas_px(const Gl1Procs *g, GLuint atlas,
                          float sx, float sy, float sw, float sh,
                          float dx, float dy, float dw, float dh,
                          float r, float gr, float b, float a) {
    draw_quad_uv(g, atlas, dx, dy, dw, dh,
                 sx / g_atlas_w, sy / g_atlas_h,
                 (sx + sw) / g_atlas_w, (sy + sh) / g_atlas_h,
                 r, gr, b, a);
}

static void draw_3slice_h(const Gl1Procs *g, GLuint atlas,
                          float sx, float sy, float sw, float sh, float cap_px,
                          float dx, float dy, float dw, float dh,
                          float r, float gr, float b, float a) {
    float cap_d = cap_px * (dh / sh);
    if (cap_d * 2.0f > dw) cap_d = dw * 0.45f;
    float mid_s = sw - 2.0f * cap_px;
    float mid_d = dw - 2.0f * cap_d;
    draw_atlas_px(g, atlas, sx, sy, cap_px, sh, dx, dy, cap_d, dh, r, gr, b, a);
    if (mid_d > 0.5f && mid_s > 0.5f) {
        draw_atlas_px(g, atlas, sx + cap_px, sy, mid_s, sh,
                      dx + cap_d, dy, mid_d, dh, r, gr, b, a);
    }
    draw_atlas_px(g, atlas, sx + sw - cap_px, sy, cap_px, sh,
                  dx + dw - cap_d, dy, cap_d, dh, r, gr, b, a);
}

static void draw_9slice(const Gl1Procs *g, GLuint atlas,
                        float sx, float sy, float sw, float sh, float border_px,
                        float dx, float dy, float dw, float dh,
                        float r, float gr, float b, float a) {
    float bx = border_px;
    float by = border_px;
    float mx_s = sw - 2.0f * bx;
    float my_s = sh - 2.0f * by;
    float xs_s[4] = { sx, sx + bx, sx + bx + mx_s, sx + sw };
    float ys_s[4] = { sy, sy + by, sy + by + my_s, sy + sh };
    float xs_d[4] = { dx, dx + bx, dx + dw - bx, dx + dw };
    float ys_d[4] = { dy, dy + by, dy + dh - by, dy + dh };
    for (int row = 0; row < 3; row++) {
        for (int col = 0; col < 3; col++) {
            float s_w = xs_s[col + 1] - xs_s[col];
            float s_h = ys_s[row + 1] - ys_s[row];
            float d_w = xs_d[col + 1] - xs_d[col];
            float d_h = ys_d[row + 1] - ys_d[row];
            if (s_w > 0.5f && s_h > 0.5f && d_w > 0.5f && d_h > 0.5f) {
                draw_atlas_px(g, atlas, xs_s[col], ys_s[row], s_w, s_h,
                              xs_d[col], ys_d[row], d_w, d_h, r, gr, b, a);
            }
        }
    }
}

/* ---- Crisp GDI Antialiased Text -> RGBA Card Texture ---- */
typedef struct {
    HDC hdc;
    HBITMAP bmp;
    uint32_t *dib;
    uint8_t *rgba;
    HFONT f_title;
    HFONT f_body;
    HFONT f_small;
    HFONT f_btn;
} TextCanvas;

static void canvas_init(TextCanvas *c) {
    memset(c, 0, sizeof(*c));
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = OV_W;
    bi.bmiHeader.biHeight = -OV_H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    HDC screen = GetDC(NULL);
    c->hdc = CreateCompatibleDC(screen);
    void *bits = NULL;
    c->bmp = CreateDIBSection(c->hdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, screen);
    SelectObject(c->hdc, c->bmp);
    c->dib = (uint32_t *)bits;
    c->rgba = (uint8_t *)calloc((size_t)OV_W * (size_t)OV_H * 4u, 1);

    c->f_title = CreateFontA(-40, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                             ANTIALIASED_QUALITY, 0, "Segoe UI");
    c->f_body = CreateFontA(-31, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                            ANTIALIASED_QUALITY, 0, "Segoe UI");
    c->f_small = CreateFontA(-24, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                             ANTIALIASED_QUALITY, 0, "Segoe UI");
    c->f_btn = CreateFontA(-30, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                           ANTIALIASED_QUALITY, 0, "Segoe UI");
}

static void canvas_destroy(TextCanvas *c) {
    if (c->f_title) DeleteObject(c->f_title);
    if (c->f_body) DeleteObject(c->f_body);
    if (c->f_small) DeleteObject(c->f_small);
    if (c->f_btn) DeleteObject(c->f_btn);
    if (c->bmp) DeleteObject(c->bmp);
    if (c->hdc) DeleteDC(c->hdc);
    free(c->rgba);
}

static void blend_over(uint8_t *dst, uint8_t sr, uint8_t sg, uint8_t sb, uint8_t sa) {
    if (sa == 0) return;
    uint32_t inv = 255u - sa;
    dst[0] = (uint8_t)((sr * sa + dst[0] * inv) / 255u);
    dst[1] = (uint8_t)((sg * sa + dst[1] * inv) / 255u);
    dst[2] = (uint8_t)((sb * sa + dst[2] * inv) / 255u);
    dst[3] = (uint8_t)(sa + (dst[3] * inv) / 255u);
}

static void canvas_draw_text_to(uint8_t *dst_rgba, int dst_w, int dst_h,
                                uint32_t *dib, HDC hdc, HFONT font, RECT r,
                                const char *txt, uint8_t cr, uint8_t cg, uint8_t cb, UINT fmt) {
    if (!txt || !txt[0]) return;
    memset(dib, 0, (size_t)dst_w * (size_t)dst_h * 4u);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    SelectObject(hdc, font);
    DrawTextA(hdc, txt, -1, &r, fmt);

    int x0 = r.left > 0 ? r.left : 0;
    int y0 = r.top > 0 ? r.top : 0;
    int x1 = r.right < dst_w - 3 ? r.right : dst_w - 3;
    int y1 = r.bottom < dst_h - 3 ? r.bottom : dst_h - 3;

    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            uint8_t lum = (uint8_t)((dib[y * dst_w + x] >> 8) & 0xFFu);
            if (lum == 0) continue;
            uint8_t sa = (uint8_t)((lum * 205u) / 255u);
            blend_over(&dst_rgba[((y + 2) * dst_w + (x + 2)) * 4], 0, 0, 0, sa);
        }
    }
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            uint8_t lum = (uint8_t)((dib[y * dst_w + x] >> 8) & 0xFFu);
            if (lum == 0) continue;
            blend_over(&dst_rgba[(y * dst_w + x) * 4], cr, cg, cb, lum);
        }
    }
}

typedef struct {
    float x, y, w, h;
    char label[48];
    int primary;
} UiButton;

static int hit_btn(const UiButton *b, float vx, float vy) {
    return vx >= b->x && vx <= b->x + b->w && vy >= b->y && vy <= b->y + b->h;
}

static void dump_gl_ppm(const Gl1Procs *g, const char *path, int pw, int ph) {
    if (pw <= 0 || ph <= 0) return;
    uint8_t *px = (uint8_t *)malloc((size_t)pw * (size_t)ph * 4u);
    if (!px) return;
    g->ReadPixels(0, 0, pw, ph, GL_RGBA, GL_UNSIGNED_BYTE, px);
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", pw, ph);
        uint8_t *row = (uint8_t *)malloc((size_t)pw * 3u);
        if (row) {
            for (int y = ph - 1; y >= 0; y--) {
                const uint8_t *src = px + (size_t)y * (size_t)pw * 4u;
                for (int x = 0; x < pw; x++) {
                    row[x * 3 + 0] = src[x * 4 + 0];
                    row[x * 3 + 1] = src[x * 4 + 1];
                    row[x * 3 + 2] = src[x * 4 + 2];
                }
                fwrite(row, 1, (size_t)pw * 3u, f);
            }
            free(row);
        }
        fclose(f);
    }
    free(px);
}

static GLuint build_header_banner_tex(const Gl1Procs *g, TextCanvas *canvas) {
    memset(canvas->rgba, 0, (size_t)OV_W * 128u * 4u);
    HFONT f_logo = CreateFontA(-44, 0, 0, 0, FW_HEAVY, 1, 0, 0, DEFAULT_CHARSET, 0, 0,
                               ANTIALIASED_QUALITY, 0, "Segoe UI");
    HFONT f_sub  = CreateFontA(-22, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                               ANTIALIASED_QUALITY, 0, "Segoe UI");
    RECT r1 = { 0, 12, OV_W, 66 };
    RECT r2 = { 0, 68, OV_W, 102 };
    canvas_draw_text_to(canvas->rgba, OV_W, 128, canvas->dib, canvas->hdc, f_logo, r1,
                        EDITION_BANNER_TITLE, 240, 248, 255, DT_CENTER | DT_SINGLELINE);
    canvas_draw_text_to(canvas->rgba, OV_W, 128, canvas->dib, canvas->hdc, f_sub, r2,
                        "GAMELOFT GAME INSTALLER", 110, 205, 255, DT_CENTER | DT_SINGLELINE);
    DeleteObject(f_logo);
    DeleteObject(f_sub);
    return make_rgba_tex(g, canvas->rgba, OV_W, 128);
}

int installer_ensure_gamedata_gl(void) {
    const char *skip = getenv("ASPHALT5_NO_INSTALLER");
    const char *force = getenv("ASPHALT5_FORCE_INSTALLER");
    if (skip && skip[0] == '1') return 1;

    char apk_path[MAX_PATH] = {0};
    int have_apk = installer_find_default_apk(apk_path, sizeof(apk_path));

    if ((!force || !force[0]) &&
        installer_quick_verify_gamedata(have_apk ? apk_path : "", EDITION_EXTRACT_DIR, EDITION_GAMEDATA_DIR)) {
        return 1;
    }

    Gl1Procs g;
    if (!load_gl1_procs(&g)) {
        return installer_ensure_gamedata();
    }

    WIN32_FILE_ATTRIBUTE_DATA fad;
    int have_dex = have_apk ||
                   GetFileAttributesExA(EDITION_EXTRACT_DIR "/classes.dex", GetFileExInfoStandard, &fad);

    GLuint tex_atlas = load_ui_png_tex(&g, have_apk ? apk_path : NULL, "res/raw/interface_menu_01.png");
    uint8_t white_px[4] = { 255, 255, 255, 255 };
    GLuint tex_white = make_rgba_tex(&g, white_px, 1, 1);

    TextCanvas canvas;
    canvas_init(&canvas);
    GLuint tex_header = build_header_banner_tex(&g, &canvas);
    GLuint tex_ov = 0;

    InstallerSession *sess = NULL;
#ifdef EDITION_324
    sess = installer_session_open(have_apk ? apk_path : "", EDITION_GAMEDATA_DIR, EDITION_EXTRACT_DIR);
    installer_session_start_check(sess);
#else
    if (have_dex || have_apk) {
        sess = installer_session_open(have_apk ? apk_path : "", EDITION_GAMEDATA_DIR, EDITION_EXTRACT_DIR);
        installer_session_start_check(sess);
    }
#endif

    const char *shot_path = getenv("ASPHALT5_INSTALLER_SHOT");
    const char *auto_ok = getenv("ASPHALT5_AUTO_TOUCH_OK");
    int shot_taken = 0;
    int done_frames = 0;

    InstallerPhase last_phase = (InstallerPhase)-1;
    uint32_t last_file_step = (uint32_t)-1;
    uint64_t last_bytes = (uint64_t)-1;
    int last_focus = -1;

    float hover_vx = -1.0f, hover_vy = -1.0f;
    int focus_idx = 0;
    int prev_btn_count = 0;
    int result = 0;
    DWORD t0 = GetTickCount();

    for (;;) {
        platform_poll();
        if (platform_should_quit()) {
            result = 0;
            break;
        }

        InstallerSnapshot snap;
        if (sess) {
            installer_session_snapshot(sess, &snap);
        } else {
            memset(&snap, 0, sizeof(snap));
            snap.phase = INST_PHASE_NO_MANIFEST;
            snprintf(snap.status, sizeof(snap.status), EDITION_APK_LABEL " APK not found.");
            snprintf(snap.detail, sizeof(snap.detail),
                     "Browse for " EDITION_APK_NAME " or copy " EDITION_GAMEDATA_DIR "/.");
        }

        UiButton btns[2];
        int btn_count = 0;
        if (snap.phase == INST_PHASE_ASK_DOWNLOAD) {
            btn_count = 2;
            btns[0] = (UiButton){ CARD_X + 90.0f,  CARD_Y + 204.0f, 174.0f, 44.0f, "YES", 1 };
            btns[1] = (UiButton){ CARD_X + 296.0f, CARD_Y + 204.0f, 174.0f, 44.0f, "EXIT", 0 };
        } else if (snap.phase == INST_PHASE_DOWNLOADING || snap.phase == INST_PHASE_VERIFYING) {
            btn_count = 1;
            btns[0] = (UiButton){ CARD_X + 185.0f, CARD_Y + 204.0f, 190.0f, 44.0f, "CANCEL", 0 };
        } else if (snap.phase == INST_PHASE_DONE) {
            btn_count = 1;
            btns[0] = (UiButton){ CARD_X + 185.0f, CARD_Y + 204.0f, 190.0f, 44.0f, "OK", 1 };
        } else if (snap.phase == INST_PHASE_NO_MANIFEST) {
            btn_count = 2;
            btns[0] = (UiButton){ CARD_X + 80.0f,  CARD_Y + 204.0f, 190.0f, 44.0f, "BROWSE APK", 1 };
            btns[1] = (UiButton){ CARD_X + 296.0f, CARD_Y + 204.0f, 174.0f, 44.0f, "EXIT", 0 };
        } else if (snap.phase == INST_PHASE_ERROR || snap.phase == INST_PHASE_CANCELED) {
            btn_count = 2;
            btns[0] = (UiButton){ CARD_X + 90.0f,  CARD_Y + 204.0f, 174.0f, 44.0f, "RETRY", 1 };
            btns[1] = (UiButton){ CARD_X + 296.0f, CARD_Y + 204.0f, 174.0f, 44.0f, "EXIT", 0 };
        }

        if (btn_count != prev_btn_count) {
            focus_idx = 0;
            prev_btn_count = btn_count;
        }

        /* Track live mouse hover in viewport space */
        {
            POINT pt;
            HWND hw = GetActiveWindow();
            if (hw && GetCursorPos(&pt) && ScreenToClient(hw, &pt)) {
                int cpw = platform_width(), cph = platform_height();
                if (cpw > 0 && cph > 0) {
                    float vx = (float)pt.x * VW / (float)cpw;
                    float vy = (float)pt.y * VH / (float)cph;
                    for (int i = 0; i < btn_count; i++) {
                        if (hit_btn(&btns[i], vx, vy)) focus_idx = i;
                    }
                }
            }
        }

        int activate = -1;
        int px = 0, py = 0, pdown = 0;
        int dw = resolution_width() > 0 ? resolution_width() : platform_width();
        int dh = resolution_height() > 0 ? resolution_height() : platform_height();
        while (platform_take_pointer(&px, &py, &pdown)) {
            hover_vx = (float)px * VW / (float)(dw > 0 ? dw : 1);
            hover_vy = (float)py * VH / (float)(dh > 0 ? dh : 1);
            for (int i = 0; i < btn_count; i++) {
                if (hit_btn(&btns[i], hover_vx, hover_vy)) {
                    focus_idx = i;
                    if (pdown == 1) activate = i;
                }
            }
        }

        int vk = platform_take_key();
        if (vk) {
            if ((vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN || vk == VK_TAB) &&
                btn_count > 1) {
                focus_idx = (focus_idx + 1) % btn_count;
            } else if ((vk == VK_RETURN || vk == VK_SPACE) && btn_count > 0) {
                activate = focus_idx;
            } else if (vk == VK_ESCAPE) {
                if (snap.phase == INST_PHASE_DOWNLOADING || snap.phase == INST_PHASE_VERIFYING) {
                    if (sess) installer_session_cancel(sess);
                } else {
                    result = 0;
                    goto cleanup;
                }
            }
        }
        /* Flush queued key transitions so no stale keys carry into main game init */
        {
            int kc = 0, kd = 0;
            while (platform_take_game_key(&kc, &kd)) {}
        }

        if (snap.phase == INST_PHASE_ASK_DOWNLOAD && auto_ok) {
            if (strcmp(auto_ok, "exit") == 0) {
                done_frames++;
                if (done_frames >= 12) {
                    if (shot_path && shot_path[0] && !shot_taken) {
                        dump_gl_ppm(&g, shot_path, platform_width(), platform_height());
                        shot_taken = 1;
                    }
                    result = 0;
                    goto cleanup;
                }
            } else if (strcmp(auto_ok, "download") == 0) {
                activate = 0;
            }
        }
        if (snap.phase == INST_PHASE_DONE && auto_ok &&
            (strcmp(auto_ok, "1") == 0 || strcmp(auto_ok, "download") == 0)) {
            done_frames++;
            if (done_frames >= 15) activate = 0;
        }

        if (activate >= 0 && activate < btn_count) {
            if (snap.phase == INST_PHASE_ASK_DOWNLOAD) {
                if (activate == 0) {
                    installer_session_start_download(sess);
                } else {
                    result = 0;
                    break;
                }
            } else if (snap.phase == INST_PHASE_DOWNLOADING || snap.phase == INST_PHASE_VERIFYING) {
                if (sess) installer_session_cancel(sess);
            } else if (snap.phase == INST_PHASE_DONE) {
                result = 1;
                break;
            } else if (snap.phase == INST_PHASE_NO_MANIFEST) {
                if (activate == 0) {
                    char picked[MAX_PATH] = {0};
                    if (installer_pick_apk_dialog(picked, sizeof(picked))) {
                        snprintf(apk_path, sizeof(apk_path), "%s", picked);
                        if (!tex_atlas) {
                            tex_atlas = load_ui_png_tex(&g, apk_path, "res/raw/interface_menu_01.png");
                        }
                        if (!sess) {
                            sess = installer_session_open(apk_path, EDITION_GAMEDATA_DIR, EDITION_EXTRACT_DIR);
                        } else {
                            installer_session_set_apk(sess, apk_path);
                        }
                        if (sess) installer_session_start_check(sess);
                    }
                } else {
                    result = 0;
                    break;
                }
            } else if (snap.phase == INST_PHASE_ERROR || snap.phase == INST_PHASE_CANCELED) {
                if (activate == 0 && sess) {
                    installer_session_start_check(sess);
                } else {
                    result = 0;
                    break;
                }
            }
        }

        /* Rebuild crisp card text overlay when state or progress updates */
        uint32_t cur_step = snap.done_files ? snap.done_files : snap.checked_files;
        if (!tex_ov || snap.phase != last_phase || cur_step != last_file_step ||
            (snap.bytes_downloaded >> 17) != (last_bytes >> 17) || focus_idx != last_focus) {

            memset(canvas.rgba, 0, (size_t)OV_W * (size_t)OV_H * 4u);

            const char *heading = "DOWNLOAD DATA";
            uint8_t hr = 90, hg = 215, hb = 255;
            char body[512] = {0};
            char sub[256] = {0};

            if (snap.phase == INST_PHASE_CHECKING) {
                heading = "CHECKING FILES";
                snprintf(body, sizeof(body), "Checking required Asphalt 5 game files...");
                snprintf(sub, sizeof(sub), "%s", snap.detail);
            } else if (snap.phase == INST_PHASE_ASK_DOWNLOAD) {
                heading = "ADDITIONAL DATA REQUIRED";
                double mb = (double)snap.missing_bytes / (1024.0 * 1024.0);
#ifdef EDITION_WVGA_854
                if (mb < 0.1) mb = 102.2;
#else
                if (mb < 0.1) mb = 132.4;
#endif
                snprintf(body, sizeof(body),
                         "This game requires additional data (%.1f MB) to run.\n"
                         "Do you want to launch the download?", mb);
                snprintf(sub, sizeof(sub), "Official Gameloft Server  -  %u files needed",
                         snap.missing_files);
            } else if (snap.phase == INST_PHASE_DOWNLOADING) {
                heading = "DOWNLOADING...";
                hr = 255; hg = 130; hb = 245;
                snprintf(body, sizeof(body),
                         "Please do not exit while the download is in progress.\n"
                         "Downloading official game data from Gameloft.");
                snprintf(sub, sizeof(sub), "%s", snap.detail);
            } else if (snap.phase == INST_PHASE_VERIFYING) {
                heading = "INSTALLING...";
                hr = 255; hg = 130; hb = 245;
                snprintf(body, sizeof(body), "Unpacking and verifying downloaded game data...");
                snprintf(sub, sizeof(sub), "%s", snap.detail);
            } else if (snap.phase == INST_PHASE_DONE) {
                heading = "DOWNLOAD COMPLETE";
                hr = 115; hg = 240; hb = 255;
                snprintf(body, sizeof(body),
                         "The files have been successfully downloaded.\n"
                         "Click OK to start playing!");
                snprintf(sub, sizeof(sub), "All %u game files verified OK", snap.total_files);
            } else if (snap.phase == INST_PHASE_NO_MANIFEST) {
                heading = "GAME DATA MISSING";
                hr = 255; hg = 205; hb = 95;
                snprintf(body, sizeof(body),
                         EDITION_APK_LABEL " APK was not found.\n"
                         "Browse for your APK to download data from Gameloft.");
                snprintf(sub, sizeof(sub), "Or place " EDITION_GAMEDATA_DIR "/ next to the executable.");
            } else {
                heading = "NETWORK NOTICE";
                hr = 255; hg = 120; hb = 105;
                snprintf(body, sizeof(body), "%s\nWould you like to try again?", snap.status);
                snprintf(sub, sizeof(sub), "%s", snap.detail);
            }

            RECT r_head = { 60, 44,  OV_W - 60, 96 };
            RECT r_body = { 68, 114, OV_W - 68, 250 };
            RECT r_sub  = { 68, 254, OV_W - 68, 300 };
            canvas_draw_text_to(canvas.rgba, OV_W, OV_H, canvas.dib, canvas.hdc,
                                canvas.f_title, r_head, heading, hr, hg, hb,
                                DT_CENTER | DT_SINGLELINE);
            canvas_draw_text_to(canvas.rgba, OV_W, OV_H, canvas.dib, canvas.hdc,
                                canvas.f_body, r_body, body, 244, 247, 252,
                                DT_CENTER | DT_WORDBREAK);
            canvas_draw_text_to(canvas.rgba, OV_W, OV_H, canvas.dib, canvas.hdc,
                                canvas.f_small, r_sub, sub, 210, 230, 248,
                                DT_CENTER | DT_SINGLELINE);

            for (int i = 0; i < btn_count; i++) {
                int bx = (int)((btns[i].x - CARD_X) * 2.0f);
                int by = (int)((btns[i].y - CARD_Y) * 2.0f);
                int bw = (int)(btns[i].w * 2.0f);
                int bh = (int)(btns[i].h * 2.0f);
                RECT r_btn = { bx, by + 22, bx + bw, by + bh };
                canvas_draw_text_to(canvas.rgba, OV_W, OV_H, canvas.dib, canvas.hdc,
                                    canvas.f_btn, r_btn, btns[i].label,
                                    255, 255, 255, DT_CENTER | DT_SINGLELINE);
            }

            if (!tex_ov) {
                tex_ov = make_rgba_tex(&g, canvas.rgba, OV_W, OV_H);
            } else {
                g.BindTexture(GL_TEXTURE_2D, tex_ov);
                g.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, OV_W, OV_H, 0,
                             GL_RGBA, GL_UNSIGNED_BYTE, canvas.rgba);
            }
            last_phase = snap.phase;
            last_file_step = cur_step;
            last_bytes = snap.bytes_downloaded;
            last_focus = focus_idx;
        }

        /* ---- Render Fullscreen Frame via GLES 1.1 Fixed Function ---- */
        int pw = platform_width();
        int ph = platform_height();
        g.Viewport(0, 0, pw, ph);
        g.ClearColor(0.03f, 0.05f, 0.10f, 1.0f);
        g.Clear(GL_COLOR_BUFFER_BIT);

        g.Disable(GL_DEPTH_TEST);
        g.Disable(GL_CULL_FACE);
        g.Disable(GL_LIGHTING);
        g.Enable(GL_TEXTURE_2D);
        g.Enable(GL_BLEND);
        g.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        g.EnableClientState(GL_VERTEX_ARRAY);
        g.EnableClientState(GL_TEXTURE_COORD_ARRAY);

        g.MatrixMode(GL_PROJECTION);
        g.LoadIdentity();
        g.Orthof(0.0f, VW, VH, 0.0f, -1.0f, 1.0f);
        g.MatrixMode(GL_MODELVIEW);
        g.LoadIdentity();

        float sec = (float)(GetTickCount() - t0) / 1000.0f;
        float pulse = 0.5f + 0.5f * sinf(sec * 4.2f);

        /* Asphalt 5 blue tunnel background (16:9 crop keeping HUD radar circular) */
        if (tex_atlas) {
            draw_atlas_px(&g, tex_atlas, INST_BG_X, INST_BG_Y, INST_BG_W, INST_BG_H,
                          0.0f, 0.0f, VW, VH, 1.0f, 1.0f, 1.0f, 1.0f);
        }
        draw_quad_uv(&g, tex_white, 0.0f, 0.0f, VW, VH, 0, 0, 1, 1, 0.01f, 0.03f, 0.07f, 0.25f);

        /* Top translucent dark header + cyan accent line + title */
        draw_quad_uv(&g, tex_white, 0.0f, 0.0f, VW, 66.0f, 0, 0, 1, 1, 0.02f, 0.05f, 0.11f, 0.80f);
        draw_quad_uv(&g, tex_white, 0.0f, 65.0f, VW, 2.0f, 0, 0, 1, 1, 0.22f, 0.78f, 1.00f, 0.85f);
        if (tex_header) {
            draw_quad_uv(&g, tex_header, (VW - 560.0f) * 0.5f, 2.0f, 560.0f, 64.0f,
                         0, 0, 1, 1, 1.0f, 1.0f, 1.0f, 1.0f);
        }

        /* Chamfered dialog frame from interface_menu_01.png */
        if (tex_atlas) {
            draw_9slice(&g, tex_atlas, INST_CARD_X, INST_CARD_Y, INST_CARD_W, INST_CARD_H, 28.0f,
                        CARD_X, CARD_Y, CARD_W, CARD_H, 1.0f, 1.0f, 1.0f, 0.96f);
        } else {
            draw_quad_uv(&g, tex_white, CARD_X - 2.0f, CARD_Y - 2.0f, CARD_W + 4.0f, CARD_H + 4.0f,
                         0, 0, 1, 1, 0.28f, 0.72f, 1.0f, 0.85f);
            draw_quad_uv(&g, tex_white, CARD_X, CARD_Y, CARD_W, CARD_H,
                         0, 0, 1, 1, 0.05f, 0.09f, 0.15f, 0.94f);
        }

        /* Authentic Asphalt 5 metallic track + magenta nitro bar fill + spark */
        if (snap.phase == INST_PHASE_CHECKING || snap.phase == INST_PHASE_DOWNLOADING ||
            snap.phase == INST_PHASE_VERIFYING || snap.phase == INST_PHASE_DONE) {
            float bx = CARD_X + 56.0f;
            float by = CARD_Y + 158.0f;
            float bw = CARD_W - 112.0f;
            float bh = 24.0f;

            float frac = (float)snap.fraction;
            if (frac < 0.0f) frac = 0.0f;
            if (frac > 1.0f) frac = 1.0f;
            if (snap.phase == INST_PHASE_DONE) frac = 1.0f;

            if (tex_atlas) {
                draw_3slice_h(&g, tex_atlas, INST_TRACK_X, INST_TRACK_Y, INST_TRACK_W, INST_TRACK_H, 24.0f,
                              bx, by, bw, bh, 1.0f, 1.0f, 1.0f, 1.0f);
                if (frac > 0.01f) {
                    float fpad_x = 4.0f, fpad_y = 2.0f;
                    float fmax_w = bw - fpad_x * 2.0f;
                    float fh = bh - fpad_y * 2.0f;
                    float fill_w = fmax_w * frac;
                    draw_atlas_px(&g, tex_atlas,
                                  INST_BAR_X, INST_BAR_Y, INST_BAR_W * frac, INST_BAR_H,
                                  bx + fpad_x, by + fpad_y, fill_w, fh,
                                  1.0f, 1.0f, 1.0f, 1.0f);
                    if (frac < 0.995f) {
                        g.BlendFunc(GL_SRC_ALPHA, GL_ONE);
                        float tip_x = bx + fpad_x + fill_w - 42.0f;
                        draw_atlas_px(&g, tex_atlas, INST_SPARK_X, INST_SPARK_Y, INST_SPARK_W, INST_SPARK_H,
                                      tip_x, by + fpad_y - 1.0f, 64.0f, fh + 2.0f,
                                      1.0f, 1.0f, 1.0f, 0.65f + 0.35f * pulse);
                        g.BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                    }
                }
            } else {
                draw_quad_uv(&g, tex_white, bx, by, bw, bh, 0, 0, 1, 1, 0.08f, 0.12f, 0.19f, 0.95f);
                if (frac > 0.01f) {
                    draw_quad_uv(&g, tex_white, bx + 2.0f, by + 2.0f, (bw - 4.0f) * frac, bh - 4.0f,
                                 0, 0, 1, 1, 0.88f, 0.16f, 0.94f, 0.96f);
                }
            }
        }

        /* Asphalt 5 magenta (focused) / dark charcoal (unfocused) 3-slice buttons */
        for (int i = 0; i < btn_count; i++) {
            int sel = (i == focus_idx);
            if (tex_atlas) {
                if (sel) {
                    draw_3slice_h(&g, tex_atlas, INST_BTN_ON_X, INST_BTN_ON_Y, INST_BTN_ON_W, INST_BTN_ON_H, INST_BTN_ON_C,
                                  btns[i].x, btns[i].y, btns[i].w, btns[i].h,
                                  1.0f, 1.0f, 1.0f, 0.94f + 0.06f * pulse);
                } else {
                    draw_3slice_h(&g, tex_atlas, INST_BTN_OFF_X, INST_BTN_OFF_Y, INST_BTN_OFF_W, INST_BTN_OFF_H, INST_BTN_OFF_C,
                                  btns[i].x, btns[i].y, btns[i].w, btns[i].h,
                                  1.0f, 1.0f, 1.0f, 0.92f);
                }
            } else {
                float br = sel ? 0.80f : 0.16f;
                float bg = sel ? 0.18f : 0.22f;
                float bb = sel ? 0.86f : 0.30f;
                draw_quad_uv(&g, tex_white, btns[i].x, btns[i].y, btns[i].w, btns[i].h,
                             0, 0, 1, 1, br, bg, bb, 0.95f);
            }
        }

        if (tex_ov) {
            draw_quad_uv(&g, tex_ov, CARD_X, CARD_Y, CARD_W, CARD_H,
                         0, 0, 1, 1, 1.0f, 1.0f, 1.0f, 1.0f);
        }

        if (shot_path && shot_path[0] && !shot_taken &&
            (snap.phase == INST_PHASE_ASK_DOWNLOAD || snap.phase == INST_PHASE_DONE)) {
            dump_gl_ppm(&g, shot_path, pw, ph);
            shot_taken = 1;
        }

        platform_swap();
    }

cleanup:
    if (sess) installer_session_close(sess);
    canvas_destroy(&canvas);
    if (tex_atlas) g.DeleteTextures(1, &tex_atlas);
    if (tex_header) g.DeleteTextures(1, &tex_header);
    if (tex_ov) g.DeleteTextures(1, &tex_ov);
    if (tex_white) g.DeleteTextures(1, &tex_white);

    /* Restore clean GLES 1.1 state before Asphalt 5 nativeInit runs */
    g.BindTexture(GL_TEXTURE_2D, 0);
    g.Disable(GL_BLEND);
    g.Disable(GL_TEXTURE_2D);
    g.DisableClientState(GL_VERTEX_ARRAY);
    g.DisableClientState(GL_TEXTURE_COORD_ARRAY);
    g.Color4f(1.0f, 1.0f, 1.0f, 1.0f);
    g.MatrixMode(GL_PROJECTION);
    g.LoadIdentity();
    g.MatrixMode(GL_MODELVIEW);
    g.LoadIdentity();
    g.ClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    g.Clear(GL_COLOR_BUFFER_BIT);
    platform_swap();
    return result;
}
