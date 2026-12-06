/* Pure C11 native Windows APK game-data downloader & stream-unpacker for Asphalt 5 HD 3.3.7.
 *
 * Parses the official Gameloft CDN URL (`wA`) and 345-file manifest (`wI` / `wJ`)
 * directly from the APK's `classes.dex` (`GameInstaller`), checks `gamedata/` for
 * missing or wrong-size files, downloads `AndroidResources_PVRT.zip` via WinHTTP
 * with HTTP Range resume support, stream-decompresses the single zlib pack using
 * a 32 KiB sliding window (< 150 KiB RAM), and writes files atomically.
 *
 * Zero third-party dependencies.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "installer.h"
#include "edition.h"

/* ---- WinHTTP minimal ABI declarations (loaded dynamically) ---- */
typedef void *HINTERNET;
typedef struct {
    DWORD dwStructSize;
    LPWSTR lpszScheme;
    DWORD dwSchemeLength;
    int nScheme;
    LPWSTR lpszHostName;
    DWORD dwHostNameLength;
    WORD nPort;
    LPWSTR lpszUserName;
    DWORD dwUserNameLength;
    LPWSTR lpszPassword;
    DWORD dwPasswordLength;
    LPWSTR lpszUrlPath;
    DWORD dwUrlPathLength;
    LPWSTR lpszExtraInfo;
    DWORD dwExtraInfoLength;
} INST_URL_COMPONENTS;

#define INST_WINHTTP_ACCESS_TYPE_DEFAULT_PROXY 0
#define INST_WINHTTP_FLAG_SECURE 0x00800000u
#define INST_WINHTTP_QUERY_CONTENT_LENGTH 5
#define INST_WINHTTP_QUERY_STATUS_CODE 19
#define INST_WINHTTP_QUERY_FLAG_NUMBER 0x20000000u
#define INST_WINHTTP_ADDREQ_FLAG_ADD 0x20000000u
#define INST_WINHTTP_ADDREQ_FLAG_REPLACE 0x80000000u

typedef HINTERNET (WINAPI *pfn_WinHttpOpen)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, DWORD);
typedef HINTERNET (WINAPI *pfn_WinHttpConnect)(HINTERNET, LPCWSTR, WORD, DWORD);
typedef HINTERNET (WINAPI *pfn_WinHttpOpenRequest)(HINTERNET, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR *, DWORD);
typedef BOOL (WINAPI *pfn_WinHttpAddRequestHeaders)(HINTERNET, LPCWSTR, DWORD, DWORD);
typedef BOOL (WINAPI *pfn_WinHttpSendRequest)(HINTERNET, LPCWSTR, DWORD, LPVOID, DWORD, DWORD, DWORD_PTR);
typedef BOOL (WINAPI *pfn_WinHttpReceiveResponse)(HINTERNET, LPVOID);
typedef BOOL (WINAPI *pfn_WinHttpQueryHeaders)(HINTERNET, DWORD, LPCWSTR, LPVOID, LPDWORD, LPDWORD);
typedef BOOL (WINAPI *pfn_WinHttpQueryDataAvailable)(HINTERNET, LPDWORD);
typedef BOOL (WINAPI *pfn_WinHttpReadData)(HINTERNET, LPVOID, DWORD, LPDWORD);
typedef BOOL (WINAPI *pfn_WinHttpCloseHandle)(HINTERNET);
typedef BOOL (WINAPI *pfn_WinHttpCrackUrl)(LPCWSTR, DWORD, DWORD, INST_URL_COMPONENTS *);
typedef BOOL (WINAPI *pfn_WinHttpSetTimeouts)(HINTERNET, int, int, int, int);
typedef BOOL (WINAPI *pfn_GetOpenFileNameA)(LPOPENFILENAMEA);

typedef struct {
    HMODULE mod;
    pfn_WinHttpOpen Open;
    pfn_WinHttpConnect Connect;
    pfn_WinHttpOpenRequest OpenRequest;
    pfn_WinHttpAddRequestHeaders AddRequestHeaders;
    pfn_WinHttpSendRequest SendRequest;
    pfn_WinHttpReceiveResponse ReceiveResponse;
    pfn_WinHttpQueryHeaders QueryHeaders;
    pfn_WinHttpQueryDataAvailable QueryDataAvailable;
    pfn_WinHttpReadData ReadData;
    pfn_WinHttpCloseHandle CloseHandle;
    pfn_WinHttpCrackUrl CrackUrl;
    pfn_WinHttpSetTimeouts SetTimeouts;
} WinHttpApi;

static int load_winhttp(WinHttpApi *api) {
    memset(api, 0, sizeof(*api));
    api->mod = LoadLibraryA("winhttp.dll");
    if (!api->mod) return 0;
#define WH_SYM(field, name) do { \
    FARPROC fp = GetProcAddress(api->mod, name); \
    if (!fp) return 0; \
    memcpy(&api->field, &fp, sizeof(fp)); \
} while (0)
    WH_SYM(Open, "WinHttpOpen");
    WH_SYM(Connect, "WinHttpConnect");
    WH_SYM(OpenRequest, "WinHttpOpenRequest");
    WH_SYM(AddRequestHeaders, "WinHttpAddRequestHeaders");
    WH_SYM(SendRequest, "WinHttpSendRequest");
    WH_SYM(ReceiveResponse, "WinHttpReceiveResponse");
    WH_SYM(QueryHeaders, "WinHttpQueryHeaders");
    WH_SYM(QueryDataAvailable, "WinHttpQueryDataAvailable");
    WH_SYM(ReadData, "WinHttpReadData");
    WH_SYM(CloseHandle, "WinHttpCloseHandle");
    WH_SYM(CrackUrl, "WinHttpCrackUrl");
    WH_SYM(SetTimeouts, "WinHttpSetTimeouts");
#undef WH_SYM
    return 1;
}

/* ---- Byte Order & Path Helpers ---- */
static uint16_t rd16le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static const char *base_filename(const char *p) {
    if (!p) return "";
    const char *slash = strrchr(p, '/');
    const char *bslash = strrchr(p, '\\');
    const char *cut = slash > bslash ? slash : bslash;
    return cut ? cut + 1 : p;
}

static void mkdirs_dir(const char *dir) {
    char tmp[MAX_PATH * 2];
    snprintf(tmp, sizeof(tmp), "%s", dir);
    for (char *p = tmp; *p; p++) {
        if (*p == '/' || *p == '\\') {
            if (p > tmp && p[-1] != ':') {
                char saved = *p;
                *p = '\0';
                CreateDirectoryA(tmp, NULL);
                *p = saved;
            }
        }
    }
    if (tmp[0]) CreateDirectoryA(tmp, NULL);
}

static void mkdirs_for_file(const char *path) {
    char tmp[MAX_PATH * 2];
    snprintf(tmp, sizeof(tmp), "%s", path);
    char *slash = strrchr(tmp, '/');
    char *bslash = strrchr(tmp, '\\');
    char *cut = slash > bslash ? slash : bslash;
    if (cut) {
        *cut = '\0';
        mkdirs_dir(tmp);
    }
}

static int write_file_atomic(const char *path, const uint8_t *buf, size_t len) {
    mkdirs_for_file(path);
    char tmp[MAX_PATH * 2 + 16];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return 0;
    size_t wr = len > 0 ? fwrite(buf, 1, len, f) : 0;
    int err = ferror(f);
    if (fclose(f) != 0) err = 1;
    if (err || wr != len) {
        DeleteFileA(tmp);
        return 0;
    }
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileA(tmp);
        return 0;
    }
    return 1;
}

static int file_exists_exact_size(const char *path, uint64_t expected_size) {
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &fad)) return 0;
    if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return 0;
    uint64_t sz = ((uint64_t)fad.nFileSizeHigh << 32) | (uint64_t)fad.nFileSizeLow;
    return sz == expected_size;
}

/* ---- IEEE CRC-32 (used for ZIP APK entries) ---- */
static uint32_t g_crc_table[256];
static int g_crc_init = 0;

static void init_crc32(void) {
    if (g_crc_init) return;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        g_crc_table[i] = c;
    }
    g_crc_init = 1;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *buf, size_t len) {
    init_crc32();
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        c = g_crc_table[(c ^ buf[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

/* ---- Pure C11 RFC 1951 DEFLATE (shared Huffman tables, in-memory + streaming) ---- */
#define MAXBITS 15
#define MAXLCODES 286
#define MAXDCODES 30
#define FIXLCODES 288
#define STREAM_IN_CAP 65536u
#define STREAM_OUT_CAP 65536u
#define STREAM_WIN_MASK 32767u

typedef struct {
    int16_t count[MAXBITS + 1];
    int16_t symbol[FIXLCODES];
} HuffTable;

static int huff_build(HuffTable *h, const int16_t *lengths, int n) {
    int16_t offs[MAXBITS + 1];
    for (int len = 0; len <= MAXBITS; len++) h->count[len] = 0;
    for (int sym = 0; sym < n; sym++) {
        if (lengths[sym] < 0 || lengths[sym] > MAXBITS) return -1;
        h->count[lengths[sym]]++;
    }
    if (h->count[0] == n) return 0;

    int left = 1;
    for (int len = 1; len <= MAXBITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return -1;
    }

    offs[1] = 0;
    for (int len = 1; len < MAXBITS; len++) {
        offs[len + 1] = (int16_t)(offs[len] + h->count[len]);
    }
    for (int sym = 0; sym < n; sym++) {
        if (lengths[sym] != 0) {
            h->symbol[offs[lengths[sym]]++] = (int16_t)sym;
        }
    }
    return left;
}

/* ---- In-memory RFC 1951 inflate (ZIP entries & PNG IDAT) ---- */
typedef struct {
    const uint8_t *in;
    size_t in_len;
    size_t in_pos;
    uint8_t *out;
    size_t out_cap;
    size_t out_pos;
    uint32_t bitbuf;
    int bitcnt;
} InfState;

static int inf_bits(InfState *s, int need) {
    uint32_t val = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->in_pos >= s->in_len) return -1;
        val |= ((uint32_t)s->in[s->in_pos++]) << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = val >> need;
    s->bitcnt -= need;
    return (int)(val & ((1u << need) - 1u));
}

static void inf_align_byte(InfState *s) {
    int full_bytes = s->bitcnt >> 3;
    if (full_bytes > 0 && s->in_pos >= (size_t)full_bytes) {
        s->in_pos -= (size_t)full_bytes;
    }
    s->bitbuf = 0;
    s->bitcnt = 0;
}

static int huff_decode_mem(InfState *s, const HuffTable *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= MAXBITS; len++) {
        int b = inf_bits(s, 1);
        if (b < 0) return -1;
        code |= b;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static int inflate_codes_mem(InfState *s, const HuffTable *lencode, const HuffTable *distcode) {
    static const int16_t lens[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const int16_t lext[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const int16_t dists[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static const int16_t dext[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };

    for (;;) {
        int sym = huff_decode_mem(s, lencode);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (s->out_pos >= s->out_cap) return -1;
            s->out[s->out_pos++] = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) return -1;
            int ex = lext[sym] ? inf_bits(s, lext[sym]) : 0;
            if (ex < 0) return -1;
            int length = lens[sym] + ex;

            int dsym = huff_decode_mem(s, distcode);
            if (dsym < 0 || dsym >= 30) return -1;
            int dex = dext[dsym] ? inf_bits(s, dext[dsym]) : 0;
            if (dex < 0) return -1;
            size_t dist = (size_t)(dists[dsym] + dex);
            if (dist == 0 || dist > s->out_pos || s->out_pos + (size_t)length > s->out_cap) return -1;

            for (int k = 0; k < length; k++) {
                s->out[s->out_pos] = s->out[s->out_pos - dist];
                s->out_pos++;
            }
        }
    }
}

static void build_fixed_tables(HuffTable *lencode, HuffTable *distcode) {
    int16_t lengths[FIXLCODES];
    int sym = 0;
    for (; sym < 144; sym++) lengths[sym] = 8;
    for (; sym < 256; sym++) lengths[sym] = 9;
    for (; sym < 280; sym++) lengths[sym] = 7;
    for (; sym < FIXLCODES; sym++) lengths[sym] = 8;
    huff_build(lencode, lengths, FIXLCODES);
    for (sym = 0; sym < MAXDCODES; sym++) lengths[sym] = 5;
    huff_build(distcode, lengths, MAXDCODES);
}

static int inflate_raw(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap, size_t *out_len) {
    static const int16_t order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    InfState s = { in, in_len, 0, out, out_cap, 0, 0, 0 };
    int last = 0;

    do {
        last = inf_bits(&s, 1);
        int type = inf_bits(&s, 2);
        if (last < 0 || type < 0) return -1;

        if (type == 0) {
            inf_align_byte(&s);
            if (s.in_pos + 4 > s.in_len) return -1;
            uint16_t len = (uint16_t)(s.in[s.in_pos] | (s.in[s.in_pos + 1] << 8));
            uint16_t nlen = (uint16_t)(s.in[s.in_pos + 2] | (s.in[s.in_pos + 3] << 8));
            s.in_pos += 4;
            if ((uint16_t)(~len) != nlen || s.in_pos + len > s.in_len || s.out_pos + len > s.out_cap) {
                return -1;
            }
            if (len > 0) {
                memcpy(s.out + s.out_pos, s.in + s.in_pos, len);
                s.in_pos += len;
                s.out_pos += len;
            }
        } else if (type == 1) {
            HuffTable lencode, distcode;
            build_fixed_tables(&lencode, &distcode);
            if (inflate_codes_mem(&s, &lencode, &distcode) != 0) return -1;
        } else if (type == 2) {
            int nlen = inf_bits(&s, 5) + 257;
            int ndist = inf_bits(&s, 5) + 1;
            int ncode = inf_bits(&s, 4) + 4;
            if (nlen > MAXLCODES || ndist > MAXDCODES || ncode > 19) return -1;
            int16_t lengths[MAXLCODES + MAXDCODES];
            memset(lengths, 0, sizeof(lengths));
            for (int i = 0; i < ncode; i++) {
                int v = inf_bits(&s, 3);
                if (v < 0) return -1;
                lengths[order[i]] = (int16_t)v;
            }
            HuffTable lencode, distcode;
            if (huff_build(&lencode, lengths, 19) < 0) return -1;

            int index = 0;
            while (index < nlen + ndist) {
                int sym = huff_decode_mem(&s, &lencode);
                if (sym < 0) return -1;
                if (sym < 16) {
                    lengths[index++] = (int16_t)sym;
                } else {
                    int rep_val = 0, rep_len = 0;
                    if (sym == 16) {
                        if (index == 0) return -1;
                        rep_val = lengths[index - 1];
                        int b = inf_bits(&s, 2);
                        if (b < 0) return -1;
                        rep_len = 3 + b;
                    } else if (sym == 17) {
                        int b = inf_bits(&s, 3);
                        if (b < 0) return -1;
                        rep_len = 3 + b;
                    } else {
                        int b = inf_bits(&s, 7);
                        if (b < 0) return -1;
                        rep_len = 11 + b;
                    }
                    if (index + rep_len > nlen + ndist) return -1;
                    while (rep_len--) lengths[index++] = (int16_t)rep_val;
                }
            }
            if (lengths[256] == 0) return -1;
            if (huff_build(&lencode, lengths, nlen) < 0) return -1;
            if (huff_build(&distcode, lengths + nlen, ndist) < 0) return -1;
            if (inflate_codes_mem(&s, &lencode, &distcode) != 0) return -1;
        } else {
            return -1;
        }
    } while (!last);

    *out_len = s.out_pos;
    return 0;
}

/* ---- Streaming File RFC 1951 Inflate (32 KiB window -> callback sink) ---- */
typedef int (*InfStreamWriteFn)(void *ctx, const uint8_t *data, size_t len);

typedef struct {
    FILE *fp;
    uint8_t in_buf[STREAM_IN_CAP];
    size_t in_pos;
    size_t in_len;
    uint32_t bitbuf;
    int bitcnt;
    uint8_t win[32768];
    uint64_t wpos;
    uint8_t out_buf[STREAM_OUT_CAP];
    size_t out_fill;
    InfStreamWriteFn write_cb;
    void *write_ctx;
    int err;
} InfStream;

static int stream_next_raw_byte(InfStream *s) {
    if (s->in_pos >= s->in_len) {
        s->in_len = fread(s->in_buf, 1, sizeof(s->in_buf), s->fp);
        s->in_pos = 0;
        if (s->in_len == 0) return -1;
    }
    return s->in_buf[s->in_pos++];
}

static int stream_bits(InfStream *s, int need) {
    uint32_t val = s->bitbuf;
    while (s->bitcnt < need) {
        int b = stream_next_raw_byte(s);
        if (b < 0) return -1;
        val |= ((uint32_t)b) << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = val >> need;
    s->bitcnt -= need;
    return (int)(val & ((1u << need) - 1u));
}

static void stream_align_byte(InfStream *s) {
    int discard = s->bitcnt & 7;
    s->bitbuf >>= discard;
    s->bitcnt -= discard;
}

static int stream_next_aligned_byte(InfStream *s) {
    if (s->bitcnt >= 8) {
        uint8_t b = (uint8_t)(s->bitbuf & 0xFFu);
        s->bitbuf >>= 8;
        s->bitcnt -= 8;
        return b;
    }
    return stream_next_raw_byte(s);
}

static int stream_flush(InfStream *s) {
    if (s->out_fill == 0) return 0;
    if (s->write_cb && !s->write_cb(s->write_ctx, s->out_buf, s->out_fill)) {
        s->err = 1;
        return -1;
    }
    s->out_fill = 0;
    return 0;
}

static int stream_emit(InfStream *s, uint8_t b) {
    s->win[s->wpos & STREAM_WIN_MASK] = b;
    s->wpos++;
    s->out_buf[s->out_fill++] = b;
    if (s->out_fill >= sizeof(s->out_buf)) {
        return stream_flush(s);
    }
    return 0;
}

static int stream_huff_decode(InfStream *s, const HuffTable *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= MAXBITS; len++) {
        int b = stream_bits(s, 1);
        if (b < 0) return -1;
        code |= b;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static int stream_inflate_codes(InfStream *s, const HuffTable *lencode, const HuffTable *distcode) {
    static const int16_t lens[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const int16_t lext[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const int16_t dists[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static const int16_t dext[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };

    for (;;) {
        int sym = stream_huff_decode(s, lencode);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (stream_emit(s, (uint8_t)sym) != 0) return -1;
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) return -1;
            int ex = lext[sym] ? stream_bits(s, lext[sym]) : 0;
            if (ex < 0) return -1;
            int length = lens[sym] + ex;

            int dsym = stream_huff_decode(s, distcode);
            if (dsym < 0 || dsym >= 30) return -1;
            int dex = dext[dsym] ? stream_bits(s, dext[dsym]) : 0;
            if (dex < 0) return -1;
            uint64_t dist = (uint64_t)(dists[dsym] + dex);
            if (dist == 0 || dist > s->wpos) return -1;

            for (int k = 0; k < length; k++) {
                uint8_t b = s->win[(s->wpos - dist) & STREAM_WIN_MASK];
                if (stream_emit(s, b) != 0) return -1;
            }
        }
    }
}

static int inflate_zlib_file(const char *path, InfStreamWriteFn write_cb, void *write_ctx) {
    static const int16_t order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;

    InfStream *s = (InfStream *)calloc(1, sizeof(InfStream));
    if (!s) { fclose(fp); return 0; }
    s->fp = fp;
    s->write_cb = write_cb;
    s->write_ctx = write_ctx;

    int cmf = stream_next_raw_byte(s);
    int flg = stream_next_raw_byte(s);
    if (cmf < 0 || flg < 0 || (cmf & 0x0f) != 8 || (flg & 0x20) != 0 ||
        ((cmf * 256 + flg) % 31) != 0) {
        free(s);
        fclose(fp);
        return 0;
    }

    int ok = 1;
    int last = 0;
    do {
        last = stream_bits(s, 1);
        int type = stream_bits(s, 2);
        if (last < 0 || type < 0) { ok = 0; break; }

        if (type == 0) {
            stream_align_byte(s);
            int b0 = stream_next_aligned_byte(s);
            int b1 = stream_next_aligned_byte(s);
            int b2 = stream_next_aligned_byte(s);
            int b3 = stream_next_aligned_byte(s);
            if (b0 < 0 || b1 < 0 || b2 < 0 || b3 < 0) { ok = 0; break; }
            uint16_t len = (uint16_t)(b0 | (b1 << 8));
            uint16_t nlen = (uint16_t)(b2 | (b3 << 8));
            if ((uint16_t)(~len) != nlen) { ok = 0; break; }
            for (uint16_t k = 0; k < len; k++) {
                int v = stream_next_aligned_byte(s);
                if (v < 0 || stream_emit(s, (uint8_t)v) != 0) { ok = 0; break; }
            }
            if (!ok) break;
        } else if (type == 1) {
            HuffTable lencode, distcode;
            build_fixed_tables(&lencode, &distcode);
            if (stream_inflate_codes(s, &lencode, &distcode) != 0) { ok = 0; break; }
        } else if (type == 2) {
            int nlen = stream_bits(s, 5) + 257;
            int ndist = stream_bits(s, 5) + 1;
            int ncode = stream_bits(s, 4) + 4;
            if (nlen > MAXLCODES || ndist > MAXDCODES || ncode > 19) { ok = 0; break; }
            int16_t lengths[MAXLCODES + MAXDCODES];
            memset(lengths, 0, sizeof(lengths));
            for (int i = 0; i < ncode; i++) {
                int v = stream_bits(s, 3);
                if (v < 0) { ok = 0; break; }
                lengths[order[i]] = (int16_t)v;
            }
            if (!ok) break;
            HuffTable lencode, distcode;
            if (huff_build(&lencode, lengths, 19) < 0) { ok = 0; break; }

            int index = 0;
            while (index < nlen + ndist) {
                int sym = stream_huff_decode(s, &lencode);
                if (sym < 0) { ok = 0; break; }
                if (sym < 16) {
                    lengths[index++] = (int16_t)sym;
                } else {
                    int rep_val = 0, rep_len = 0;
                    if (sym == 16) {
                        if (index == 0) { ok = 0; break; }
                        rep_val = lengths[index - 1];
                        int b = stream_bits(s, 2);
                        if (b < 0) { ok = 0; break; }
                        rep_len = 3 + b;
                    } else if (sym == 17) {
                        int b = stream_bits(s, 3);
                        if (b < 0) { ok = 0; break; }
                        rep_len = 3 + b;
                    } else {
                        int b = stream_bits(s, 7);
                        if (b < 0) { ok = 0; break; }
                        rep_len = 11 + b;
                    }
                    if (index + rep_len > nlen + ndist) { ok = 0; break; }
                    while (rep_len--) lengths[index++] = (int16_t)rep_val;
                }
            }
            if (!ok || lengths[256] == 0 ||
                huff_build(&lencode, lengths, nlen) < 0 ||
                huff_build(&distcode, lengths + nlen, ndist) < 0 ||
                stream_inflate_codes(s, &lencode, &distcode) != 0) {
                ok = 0;
                break;
            }
        } else {
            ok = 0;
            break;
        }
    } while (!last);

    if (ok && stream_flush(s) != 0) ok = 0;
    free(s);
    fclose(fp);
    return ok;
}

/* ---- Minimal Pure C11 PNG Decoder (8-bit ct=0,2,3,4,6) ---- */
static uint8_t paeth_pred(uint8_t a, uint8_t b, uint8_t c) {
    int p = (int)a + (int)b - (int)c;
    int pa = p >= (int)a ? p - (int)a : (int)a - p;
    int pb = p >= (int)b ? p - (int)b : (int)b - p;
    int pc = p >= (int)c ? p - (int)c : (int)c - p;
    if (pa <= pb && pa <= pc) return a;
    if (pb <= pc) return b;
    return c;
}

int installer_decode_png_mem(const uint8_t *png, size_t png_len,
                             uint8_t **out_rgba, int *out_w, int *out_h) {
    static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    if (!png || png_len < 33 || memcmp(png, sig, 8) != 0) return 0;

    uint32_t w = 0, h = 0;
    uint8_t bit_depth = 0, color_type = 0, interlace = 0;
    uint8_t plte[256 * 3];
    uint8_t trns[256];
    int has_ihdr = 0, has_plte = 0;
    size_t trns_len = 0;
    memset(trns, 255, sizeof(trns));

    uint8_t *idat = NULL;
    size_t idat_len = 0, idat_cap = 0;

    size_t pos = 8;
    while (pos + 12 <= png_len) {
        uint32_t clen = ((uint32_t)png[pos] << 24) | ((uint32_t)png[pos + 1] << 16) |
                        ((uint32_t)png[pos + 2] << 8) | (uint32_t)png[pos + 3];
        const uint8_t *ctype = png + pos + 4;
        const uint8_t *cdata = png + pos + 8;
        if (pos + 12 + (size_t)clen > png_len) break;

        if (memcmp(ctype, "IHDR", 4) == 0 && clen >= 13) {
            w = ((uint32_t)cdata[0] << 24) | ((uint32_t)cdata[1] << 16) |
                ((uint32_t)cdata[2] << 8) | (uint32_t)cdata[3];
            h = ((uint32_t)cdata[4] << 24) | ((uint32_t)cdata[5] << 16) |
                ((uint32_t)cdata[6] << 8) | (uint32_t)cdata[7];
            bit_depth = cdata[8];
            color_type = cdata[9];
            interlace = cdata[12];
            has_ihdr = 1;
        } else if (memcmp(ctype, "PLTE", 4) == 0 && clen <= sizeof(plte)) {
            memcpy(plte, cdata, clen);
            has_plte = 1;
        } else if (memcmp(ctype, "tRNS", 4) == 0 && clen <= sizeof(trns)) {
            memcpy(trns, cdata, clen);
            trns_len = clen;
        } else if (memcmp(ctype, "IDAT", 4) == 0 && clen > 0) {
            if (idat_len + clen > idat_cap) {
                size_t ncap = idat_cap ? idat_cap * 2 : (size_t)clen * 2 + 1024u;
                while (ncap < idat_len + clen) ncap *= 2;
                uint8_t *nb = (uint8_t *)realloc(idat, ncap);
                if (!nb) { free(idat); return 0; }
                idat = nb;
                idat_cap = ncap;
            }
            memcpy(idat + idat_len, cdata, clen);
            idat_len += clen;
        } else if (memcmp(ctype, "IEND", 4) == 0) {
            break;
        }
        pos += 12u + (size_t)clen;
    }

    if (!has_ihdr || !idat || idat_len < 6 || w == 0 || h == 0 ||
        w > 4096 || h > 4096 || bit_depth != 8 || interlace != 0) {
        free(idat);
        return 0;
    }

    int bpp = 0;
    switch (color_type) {
    case 0: bpp = 1; break;
    case 2: bpp = 3; break;
    case 3: bpp = has_plte ? 1 : 0; break;
    case 4: bpp = 2; break;
    case 6: bpp = 4; break;
    default: bpp = 0; break;
    }
    if (bpp == 0) { free(idat); return 0; }

    size_t row_bytes = (size_t)w * (size_t)bpp;
    size_t raw_cap = (size_t)h * (1u + row_bytes);
    uint8_t *raw = (uint8_t *)malloc(raw_cap);
    if (!raw) { free(idat); return 0; }

    size_t raw_got = 0;
    int zok = inflate_raw(idat + 2, idat_len - 2, raw, raw_cap, &raw_got);
    free(idat);
    if (zok != 0 || raw_got < raw_cap) { free(raw); return 0; }

    uint8_t *rgba = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
    if (!rgba) { free(raw); return 0; }

    uint8_t *prev = (uint8_t *)calloc(row_bytes, 1);
    uint8_t *curr = (uint8_t *)malloc(row_bytes);
    if (!prev || !curr) { free(prev); free(curr); free(raw); free(rgba); return 0; }

    int ok = 1;
    for (uint32_t y = 0; y < h && ok; y++) {
        const uint8_t *src = raw + (size_t)y * (1u + row_bytes);
        uint8_t ftype = src[0];
        const uint8_t *srow = src + 1;
        for (size_t x = 0; x < row_bytes; x++) {
            uint8_t a = (x >= (size_t)bpp) ? curr[x - (size_t)bpp] : 0;
            uint8_t b = prev[x];
            uint8_t c = (x >= (size_t)bpp) ? prev[x - (size_t)bpp] : 0;
            uint8_t v = srow[x];
            switch (ftype) {
            case 0: curr[x] = v; break;
            case 1: curr[x] = (uint8_t)(v + a); break;
            case 2: curr[x] = (uint8_t)(v + b); break;
            case 3: curr[x] = (uint8_t)(v + ((a + b) >> 1)); break;
            case 4: curr[x] = (uint8_t)(v + paeth_pred(a, b, c)); break;
            default: ok = 0; break;
            }
        }
        uint8_t *dst = rgba + (size_t)y * (size_t)w * 4u;
        for (uint32_t x = 0; x < w; x++) {
            if (color_type == 6) {
                memcpy(dst + x * 4u, curr + x * 4u, 4);
            } else if (color_type == 2) {
                dst[x * 4u + 0] = curr[x * 3u + 0];
                dst[x * 4u + 1] = curr[x * 3u + 1];
                dst[x * 4u + 2] = curr[x * 3u + 2];
                dst[x * 4u + 3] = 255;
            } else if (color_type == 3) {
                uint8_t idx = curr[x];
                dst[x * 4u + 0] = plte[idx * 3u + 0];
                dst[x * 4u + 1] = plte[idx * 3u + 1];
                dst[x * 4u + 2] = plte[idx * 3u + 2];
                dst[x * 4u + 3] = (idx < trns_len) ? trns[idx] : 255;
            } else if (color_type == 4) {
                dst[x * 4u + 0] = curr[x * 2u];
                dst[x * 4u + 1] = curr[x * 2u];
                dst[x * 4u + 2] = curr[x * 2u];
                dst[x * 4u + 3] = curr[x * 2u + 1];
            } else {
                dst[x * 4u + 0] = curr[x];
                dst[x * 4u + 1] = curr[x];
                dst[x * 4u + 2] = curr[x];
                dst[x * 4u + 3] = 255;
            }
        }
        memcpy(prev, curr, row_bytes);
    }

    free(prev);
    free(curr);
    free(raw);
    if (!ok) { free(rgba); return 0; }
    *out_rgba = rgba;
    *out_w = (int)w;
    *out_h = (int)h;
    return 1;
}

/* ---- Minimal ZIP APK Reader ---- */
typedef struct {
    char *name;
    uint16_t method;
    uint32_t crc32;
    uint32_t comp_sz;
    uint32_t uncomp_sz;
    uint32_t lfh_off;
} ApkZipEntry;

typedef struct {
    FILE *fp;
    ApkZipEntry *entries;
    uint32_t count;
} ApkZip;

static void apk_zip_close(ApkZip *z) {
    if (z->fp) fclose(z->fp);
    for (uint32_t i = 0; i < z->count; i++) free(z->entries[i].name);
    free(z->entries);
    memset(z, 0, sizeof(*z));
}

static int apk_zip_open(const char *path, ApkZip *z) {
    memset(z, 0, sizeof(*z));
    z->fp = fopen(path, "rb");
    if (!z->fp) return 0;

    if (_fseeki64(z->fp, 0, SEEK_END) != 0) { apk_zip_close(z); return 0; }
    __int64 fsz = _ftelli64(z->fp);
    if (fsz < 22) { apk_zip_close(z); return 0; }

    size_t tail_sz = (size_t)(fsz > 65558 ? 65558 : fsz);
    uint8_t *tail = (uint8_t *)malloc(tail_sz);
    if (!tail) { apk_zip_close(z); return 0; }

    _fseeki64(z->fp, fsz - (__int64)tail_sz, SEEK_SET);
    if (fread(tail, 1, tail_sz, z->fp) != tail_sz) {
        free(tail);
        apk_zip_close(z);
        return 0;
    }

    int eocd = -1;
    for (int i = (int)tail_sz - 22; i >= 0; i--) {
        if (tail[i] == 0x50 && tail[i + 1] == 0x4b &&
            tail[i + 2] == 0x05 && tail[i + 3] == 0x06) {
            uint16_t clen = rd16le(tail + i + 20);
            if ((size_t)(i + 22 + clen) == tail_sz) {
                eocd = i;
                break;
            }
        }
    }
    if (eocd < 0) {
        free(tail);
        apk_zip_close(z);
        return 0;
    }

    uint16_t total_entries = rd16le(tail + eocd + 10);
    uint32_t cd_sz = rd32le(tail + eocd + 12);
    uint32_t cd_off = rd32le(tail + eocd + 16);
    free(tail);

    if (total_entries == 0 || cd_sz > 32u * 1024u * 1024u) {
        apk_zip_close(z);
        return 0;
    }

    uint8_t *cd = (uint8_t *)malloc(cd_sz);
    if (!cd) { apk_zip_close(z); return 0; }
    _fseeki64(z->fp, (__int64)cd_off, SEEK_SET);
    if (fread(cd, 1, cd_sz, z->fp) != cd_sz) {
        free(cd);
        apk_zip_close(z);
        return 0;
    }

    z->entries = (ApkZipEntry *)calloc(total_entries, sizeof(ApkZipEntry));
    if (!z->entries) { free(cd); apk_zip_close(z); return 0; }

    size_t pos = 0;
    for (uint16_t i = 0; i < total_entries && pos + 46 <= cd_sz; i++) {
        if (rd32le(cd + pos) != 0x02014B50u) break;
        uint16_t method = rd16le(cd + pos + 10);
        uint32_t crc = rd32le(cd + pos + 16);
        uint32_t csz = rd32le(cd + pos + 20);
        uint32_t usz = rd32le(cd + pos + 24);
        uint16_t nlen = rd16le(cd + pos + 28);
        uint16_t xlen = rd16le(cd + pos + 30);
        uint16_t clen = rd16le(cd + pos + 32);
        uint32_t lfh = rd32le(cd + pos + 42);
        if (pos + 46u + nlen + xlen + clen > cd_sz) break;

        ApkZipEntry *e = &z->entries[z->count++];
        e->name = (char *)malloc((size_t)nlen + 1u);
        if (!e->name) { free(cd); apk_zip_close(z); return 0; }
        memcpy(e->name, cd + pos + 46, nlen);
        e->name[nlen] = '\0';
        e->method = method;
        e->crc32 = crc;
        e->comp_sz = csz;
        e->uncomp_sz = usz;
        e->lfh_off = lfh;
        pos += 46u + nlen + xlen + clen;
    }
    free(cd);
    return z->count > 0;
}

static int apk_zip_read(const ApkZip *z, const ApkZipEntry *e, uint8_t **out_buf, size_t *out_len) {
    uint8_t lfh[30];
    _fseeki64(z->fp, (__int64)e->lfh_off, SEEK_SET);
    if (fread(lfh, 1, 30, z->fp) != 30 || rd32le(lfh) != 0x04034B50u) return 0;
    uint16_t nlen = rd16le(lfh + 26);
    uint16_t xlen = rd16le(lfh + 28);
    if (_fseeki64(z->fp, (__int64)nlen + (__int64)xlen, SEEK_CUR) != 0) return 0;

    uint8_t *comp = (uint8_t *)malloc(e->comp_sz ? e->comp_sz : 1);
    uint8_t *out = (uint8_t *)malloc(e->uncomp_sz ? e->uncomp_sz : 1);
    if (!comp || !out) { free(comp); free(out); return 0; }
    if (e->comp_sz > 0 && fread(comp, 1, e->comp_sz, z->fp) != e->comp_sz) {
        free(comp);
        free(out);
        return 0;
    }

    int ok = 0;
    if (e->method == 0) {
        if (e->comp_sz == e->uncomp_sz) {
            memcpy(out, comp, e->uncomp_sz);
            ok = 1;
        }
    } else if (e->method == 8) {
        size_t got = 0;
        if (inflate_raw(comp, e->comp_sz, out, e->uncomp_sz, &got) == 0 && got == e->uncomp_sz) {
            ok = 1;
        }
    }
    free(comp);
    if (ok && crc32_update(0, out, e->uncomp_sz) != e->crc32) ok = 0;
    if (!ok) {
        free(out);
        return 0;
    }
    *out_buf = out;
    *out_len = e->uncomp_sz;
    return 1;
}

static const ApkZipEntry *apk_zip_find(const ApkZip *z, const char *name) {
    for (uint32_t i = 0; i < z->count; i++) {
        if (strcmp(z->entries[i].name, name) == 0) return &z->entries[i];
    }
    return NULL;
}

static void extract_support_from_apk(const ApkZip *z, const char *extract_dir) {
    for (uint32_t i = 0; i < z->count; i++) {
        const ApkZipEntry *e = &z->entries[i];
        int want = (strncmp(e->name, "res/raw/", 8) == 0) ||
                   (strcmp(e->name, "lib/armeabi/libasphalt5.so") == 0) ||
                   (strcmp(e->name, "classes.dex") == 0);
        if (!want) continue;
        char dst[MAX_PATH + 256];
        snprintf(dst, sizeof(dst), "%.250s/%.240s", extract_dir, e->name);
        if (file_exists_exact_size(dst, e->uncomp_sz)) continue;
        uint8_t *buf = NULL;
        size_t len = 0;
        if (apk_zip_read(z, e, &buf, &len)) {
            write_file_atomic(dst, buf, len);
            free(buf);
        }
    }
}

/* ---- Pure C11 Dalvik DEX Parser (extracts GameInstaller wA URL + wI/wJ manifest) ---- */
typedef struct {
    char name[128];
    uint32_t size;
} A5PackItem;

static uint32_t dex_uleb(const uint8_t *dex, size_t dex_len, size_t *pos) {
    uint32_t res = 0;
    int shift = 0;
    while (*pos < dex_len && shift < 35) {
        uint8_t b = dex[(*pos)++];
        res |= (uint32_t)(b & 0x7fu) << shift;
        if (!(b & 0x80u)) break;
        shift += 7;
    }
    return res;
}

static const char *dex_string(const uint8_t *dex, size_t dex_len,
                              uint32_t str_cnt, uint32_t str_off, uint32_t idx) {
    if (idx >= str_cnt) return "";
    size_t p = (size_t)str_off + (size_t)idx * 4u;
    if (p + 4u > dex_len) return "";
    uint32_t off = rd32le(dex + p);
    if (off >= dex_len) return "";
    size_t sp = off;
    (void)dex_uleb(dex, dex_len, &sp);
    if (sp >= dex_len) return "";
    if (!memchr(dex + sp, '\0', dex_len - sp)) return "";
    return (const char *)(dex + sp);
}

static const char *dex_type(const uint8_t *dex, size_t dex_len,
                            uint32_t str_cnt, uint32_t str_off,
                            uint32_t typ_cnt, uint32_t typ_off, uint32_t idx) {
    if (idx >= typ_cnt) return "";
    size_t p = (size_t)typ_off + (size_t)idx * 4u;
    if (p + 4u > dex_len) return "";
    return dex_string(dex, dex_len, str_cnt, str_off, rd32le(dex + p));
}

static const char *dex_field_name(const uint8_t *dex, size_t dex_len,
                                  uint32_t str_cnt, uint32_t str_off,
                                  uint32_t fld_cnt, uint32_t fld_off, uint32_t idx) {
    if (idx >= fld_cnt) return "";
    size_t p = (size_t)fld_off + (size_t)idx * 8u;
    if (p + 8u > dex_len) return "";
    return dex_string(dex, dex_len, str_cnt, str_off, rd32le(dex + p + 4u));
}

static const char *dex_method_name(const uint8_t *dex, size_t dex_len,
                                   uint32_t str_cnt, uint32_t str_off,
                                   uint32_t mth_cnt, uint32_t mth_off, uint32_t idx) {
    if (idx >= mth_cnt) return "";
    size_t p = (size_t)mth_off + (size_t)idx * 8u;
    if (p + 8u > dex_len) return "";
    return dex_string(dex, dex_len, str_cnt, str_off, rd32le(dex + p + 4u));
}

/* Standard Dalvik instruction width in 16-bit units for opcode 0x00..0xff. */
static uint32_t dex_insn_units(uint8_t op) {
    if (op <= 0x11) {
        if (op == 0x02 || op == 0x05 || op == 0x08) return 2u;
        if (op == 0x03 || op == 0x06 || op == 0x09) return 3u;
        return 1u;
    }
    if (op == 0x12) return 1u;
    if (op == 0x13 || op == 0x15 || op == 0x16 || op == 0x19 || op == 0x1a || op == 0x1c ||
        op == 0x1f || op == 0x20 || op == 0x22 || op == 0x23 || op == 0x29) return 2u;
    if (op == 0x14 || op == 0x17 || op == 0x1b ||
        op == 0x24 || op == 0x25 || op == 0x26 || op == 0x2a || op == 0x2b || op == 0x2c) return 3u;
    if (op == 0x18) return 5u;
    if (op == 0x28) return 1u;
    if (op >= 0x2d && op <= 0x6d) return 2u;
    if (op >= 0x6e && op <= 0x78) return 3u;
    if (op >= 0x90 && op <= 0xaf) return 2u;
    if (op >= 0xd0 && op <= 0xe2) return 2u;
    return 1u;
}

static int installer_load_datalink_url(const char *apk_path, const char *extract_dir,
                                       char *out_url, size_t cap) {
    uint8_t *buf = NULL;
    size_t len = 0;
    if (!installer_read_asset(apk_path, extract_dir, "res/raw/datalink.txt", &buf, &len)) {
        return 0;
    }
    char *txt = (char *)malloc(len + 1u);
    if (!txt) { free(buf); return 0; }
    memcpy(txt, buf, len);
    txt[len] = '\0';
    free(buf);

    size_t n = len;
    while (n > 0 && (txt[n - 1] == '\r' || txt[n - 1] == '\n' ||
                     txt[n - 1] == ' '  || txt[n - 1] == '\t')) {
        txt[--n] = '\0';
    }
    const char *q = strrchr(txt, '?');
    const char *cand = q ? (q + 1) : txt;
    while (*cand == ' ' || *cand == '\t') cand++;
    int ok = (strncmp(cand, "http://", 7) == 0 || strncmp(cand, "https://", 8) == 0);
    if (ok) snprintf(out_url, cap, "%s", cand);
    free(txt);
    return ok;
}

static int parse_dex_game_installer(const uint8_t *dex, size_t dex_len,
                                    char *out_url, size_t url_cap,
                                    A5PackItem **out_items, uint32_t *out_count,
                                    uint64_t *out_uncomp_total) {
    if (!dex || dex_len < 0x70 || memcmp(dex, "dex\n", 4) != 0) return 0;

    uint32_t str_cnt = rd32le(dex + 0x38);
    uint32_t str_off = rd32le(dex + 0x3c);
    uint32_t typ_cnt = rd32le(dex + 0x40);
    uint32_t typ_off = rd32le(dex + 0x44);
    uint32_t fld_cnt = rd32le(dex + 0x50);
    uint32_t fld_off = rd32le(dex + 0x54);
    uint32_t mth_cnt = rd32le(dex + 0x58);
    uint32_t mth_off = rd32le(dex + 0x5c);
    uint32_t cls_cnt = rd32le(dex + 0x60);
    uint32_t cls_off = rd32le(dex + 0x64);

    uint32_t clinit_off = 0, init_off = 0;
    for (uint32_t i = 0; i < cls_cnt; i++) {
        size_t co = (size_t)cls_off + (size_t)i * 32u;
        if (co + 32u > dex_len) break;
        const char *cname = dex_type(dex, dex_len, str_cnt, str_off,
                                     typ_cnt, typ_off, rd32le(dex + co));
        size_t clen = strlen(cname);
        if (clen >= 14 && strcmp(cname + clen - 14, "GameInstaller;") == 0) {
            uint32_t cdata = rd32le(dex + co + 24u);
            if (cdata == 0 || cdata >= dex_len) break;
            size_t p = cdata;
            uint32_t sf = dex_uleb(dex, dex_len, &p);
            uint32_t ifc = dex_uleb(dex, dex_len, &p);
            uint32_t dm = dex_uleb(dex, dex_len, &p);
            (void)dex_uleb(dex, dex_len, &p);
            for (uint32_t k = 0; k < sf + ifc; k++) {
                (void)dex_uleb(dex, dex_len, &p);
                (void)dex_uleb(dex, dex_len, &p);
            }
            uint32_t mid = 0;
            for (uint32_t k = 0; k < dm; k++) {
                mid += dex_uleb(dex, dex_len, &p);
                (void)dex_uleb(dex, dex_len, &p);
                uint32_t coff = dex_uleb(dex, dex_len, &p);
                const char *mn = dex_method_name(dex, dex_len, str_cnt, str_off,
                                                 mth_cnt, mth_off, mid);
                if (strcmp(mn, "<clinit>") == 0) clinit_off = coff;
                else if (strcmp(mn, "<init>") == 0) init_off = coff;
            }
            break;
        }
    }

    if (!init_off || init_off + 16u > dex_len) {
        return 0;
    }

    /* Extract wA CDN URL from <clinit> when present (3.3.7); 3.4.1 uses res/raw/datalink.txt */
    char found_url[512] = {0};
    if (clinit_off && clinit_off + 16u <= dex_len) {
        uint32_t ins_cnt = rd32le(dex + clinit_off + 12u);
        size_t base = (size_t)clinit_off + 16u;
        if (base + (size_t)ins_cnt * 2u > dex_len) return 0;
        const char *reg_str[256] = {0};
        uint32_t i = 0;
        while (i < ins_cnt) {
            uint16_t w = rd16le(dex + base + (size_t)i * 2u);
            uint8_t op = (uint8_t)(w & 0xffu);
            if (w == 0x0300 && i + 4u <= ins_cnt) {
                uint16_t ew = rd16le(dex + base + (size_t)(i + 1u) * 2u);
                uint32_t sz = rd32le(dex + base + (size_t)(i + 2u) * 2u);
                i += 4u + ((uint32_t)ew * sz + 1u) / 2u;
                continue;
            }
            if (op == 0x1a && i + 2u <= ins_cnt) {
                reg_str[(w >> 8) & 0xffu] = dex_string(dex, dex_len, str_cnt, str_off,
                                                       rd16le(dex + base + (size_t)(i + 1u) * 2u));
                i += 2u;
                continue;
            }
            if (op == 0x1b && i + 3u <= ins_cnt) {
                reg_str[(w >> 8) & 0xffu] = dex_string(dex, dex_len, str_cnt, str_off,
                                                       rd32le(dex + base + (size_t)(i + 1u) * 2u));
                i += 3u;
                continue;
            }
            if (op == 0x69 && i + 2u <= ins_cnt) {
                const char *fn = dex_field_name(dex, dex_len, str_cnt, str_off,
                                                fld_cnt, fld_off,
                                                rd16le(dex + base + (size_t)(i + 1u) * 2u));
                const char *s = reg_str[(w >> 8) & 0xffu];
                if (strcmp(fn, "wA") == 0 && s && strncmp(s, "http", 4) == 0) {
                    snprintf(found_url, sizeof(found_url), "%s", s);
                    break;
                }
            }
            i += dex_insn_units(op);
        }
    }

    /* Extract PVRT filenames (wI or mResourcesFiles_PVRT) + byte sizes from <init> */
    uint32_t ins_cnt = rd32le(dex + init_off + 12u);
    size_t base = (size_t)init_off + 16u;
    if (base + (size_t)ins_cnt * 2u > dex_len) return 0;

    uint32_t cap = 512u, count = 0;
    A5PackItem *items = (A5PackItem *)calloc(cap, sizeof(A5PackItem));
    if (!items) return 0;

    const char *reg_str[256] = {0};
    int in_wi = 0, got_wi = 0, got_wj = 0;
    uint32_t i = 0;
    while (i < ins_cnt) {
        uint16_t w = rd16le(dex + base + (size_t)i * 2u);
        uint8_t op = (uint8_t)(w & 0xffu);
        if (w == 0x0300 && i + 4u <= ins_cnt) {
            uint16_t ew = rd16le(dex + base + (size_t)(i + 1u) * 2u);
            uint32_t sz = rd32le(dex + base + (size_t)(i + 2u) * 2u);
            i += 4u + ((uint32_t)ew * sz + 1u) / 2u;
            continue;
        }
        if (op == 0x23 && !got_wi && count == 0) {
            in_wi = 1;
            i += 2u;
            continue;
        }
        if (in_wi && op == 0x1a && i + 2u <= ins_cnt) {
            reg_str[(w >> 8) & 0xffu] = dex_string(dex, dex_len, str_cnt, str_off,
                                                   rd16le(dex + base + (size_t)(i + 1u) * 2u));
            i += 2u;
            continue;
        }
        if (in_wi && op == 0x4d && i + 2u <= ins_cnt) {
            const char *s = reg_str[(w >> 8) & 0xffu];
            if (s && count < cap) {
                snprintf(items[count].name, sizeof(items[count].name), "%s", s);
                count++;
            }
            i += 2u;
            continue;
        }
        if (in_wi && op == 0x5b && i + 2u <= ins_cnt) {
            const char *fn = dex_field_name(dex, dex_len, str_cnt, str_off,
                                            fld_cnt, fld_off,
                                            rd16le(dex + base + (size_t)(i + 1u) * 2u));
            if (strcmp(fn, "wI") == 0 || strcmp(fn, "mResourcesFiles_PVRT") == 0) {
                in_wi = 0;
                got_wi = 1;
            }
            i += 2u;
            continue;
        }
        if (got_wi && !got_wj && op == 0x26 && i + 3u <= ins_cnt) {
            int32_t rel = (int32_t)rd32le(dex + base + (size_t)(i + 1u) * 2u);
            int64_t poff = (int64_t)base + ((int64_t)i + (int64_t)rel) * 2;
            if (poff >= 0 && (size_t)poff + 8u <= dex_len) {
                uint16_t ident = rd16le(dex + poff);
                uint16_t ew = rd16le(dex + poff + 2u);
                uint32_t sz = rd32le(dex + poff + 4u);
                if (ident == 0x0300 && ew == 4 && sz == count &&
                    (size_t)poff + 8u + (size_t)sz * 4u <= dex_len) {
                    for (uint32_t k = 0; k < sz; k++) {
                        items[k].size = rd32le(dex + poff + 8u + (size_t)k * 4u);
                    }
                    got_wj = 1;
                    break;
                }
            }
        }
        i += dex_insn_units(op);
    }

    if (!got_wi || !got_wj || count == 0) {
        free(items);
        return 0;
    }

    uint64_t total = 0;
    for (uint32_t k = 0; k < count; k++) total += (uint64_t)items[k].size;
    snprintf(out_url, url_cap, "%s", found_url);
    *out_items = items;
    *out_count = count;
    *out_uncomp_total = total;
    return 1;
}

/* ---- WinHTTP Helpers ---- */
static int winhttp_crack(const WinHttpApi *wh, const char *url,
                         wchar_t *host, size_t host_cap,
                         wchar_t *path, size_t path_cap,
                         WORD *port, DWORD *flags) {
    wchar_t wurl[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 1024)) return 0;

    INST_URL_COMPONENTS uc;
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host;
    uc.dwHostNameLength = (DWORD)host_cap;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = (DWORD)path_cap;

    if (!wh->CrackUrl(wurl, 0, 0, &uc)) return 0;
    *port = uc.nPort;
    *flags = (uc.nScheme == 2) ? INST_WINHTTP_FLAG_SECURE : 0u;
    return 1;
}

static uint64_t winhttp_head_length(const WinHttpApi *wh, HINTERNET hConnect,
                                    const wchar_t *wpath, DWORD flags) {
    HINTERNET hReq = wh->OpenRequest(hConnect, L"HEAD", wpath, NULL, NULL, NULL, flags);
    if (!hReq) return 0;
    uint64_t len = 0;
    if (wh->SendRequest(hReq, NULL, 0, NULL, 0, 0, 0) && wh->ReceiveResponse(hReq, NULL)) {
        DWORD status = 0, st_sz = sizeof(status);
        wh->QueryHeaders(hReq, INST_WINHTTP_QUERY_STATUS_CODE | INST_WINHTTP_QUERY_FLAG_NUMBER,
                         NULL, &status, &st_sz, NULL);
        if (status == 200) {
            wchar_t cl_buf[64] = {0};
            DWORD cl_sz = sizeof(cl_buf);
            if (wh->QueryHeaders(hReq, INST_WINHTTP_QUERY_CONTENT_LENGTH,
                                 NULL, cl_buf, &cl_sz, NULL)) {
                len = _wcstoui64(cl_buf, NULL, 10);
            }
        }
    }
    wh->CloseHandle(hReq);
    return len;
}

typedef int (*InstDownloadProgressFn)(void *ctx, uint64_t done, uint64_t total, double mibs);

static int winhttp_download_pack_cb(const WinHttpApi *wh, HINTERNET hConnect, const wchar_t *wpath,
                                    DWORD flags, const char *part_path, uint64_t *io_expected_total,
                                    InstDownloadProgressFn cb, void *ctx) {
    mkdirs_for_file(part_path);
    uint64_t expected_total = io_expected_total ? *io_expected_total : 0;
    if (expected_total == 0) {
        expected_total = winhttp_head_length(wh, hConnect, wpath, flags);
        if (io_expected_total && expected_total > 0) *io_expected_total = expected_total;
    }

    uint64_t existing = 0;
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExA(part_path, GetFileExInfoStandard, &fad)) {
        existing = ((uint64_t)fad.nFileSizeHigh << 32) | (uint64_t)fad.nFileSizeLow;
        if (expected_total > 0 && existing > expected_total) {
            DeleteFileA(part_path);
            existing = 0;
        }
    }
    if (expected_total > 0 && existing == expected_total) {
        return 1;
    }

    HINTERNET hReq = wh->OpenRequest(hConnect, L"GET", wpath, NULL, NULL, NULL, flags);
    if (!hReq) return 0;

    if (existing > 0) {
        wchar_t hdr[128];
        swprintf(hdr, 128, L"Range: bytes=%llu-\r\n", (unsigned long long)existing);
        wh->AddRequestHeaders(hReq, hdr, (DWORD)-1,
                              INST_WINHTTP_ADDREQ_FLAG_ADD | INST_WINHTTP_ADDREQ_FLAG_REPLACE);
    }

    int ok = 0;
    if (!wh->SendRequest(hReq, NULL, 0, NULL, 0, 0, 0) || !wh->ReceiveResponse(hReq, NULL)) {
        wh->CloseHandle(hReq);
        return 0;
    }

    DWORD status = 0, st_sz = sizeof(status);
    wh->QueryHeaders(hReq, INST_WINHTTP_QUERY_STATUS_CODE | INST_WINHTTP_QUERY_FLAG_NUMBER,
                     NULL, &status, &st_sz, NULL);
    if (status == 416 && existing > 0) {
        wh->CloseHandle(hReq);
        DeleteFileA(part_path);
        return winhttp_download_pack_cb(wh, hConnect, wpath, flags, part_path,
                                        io_expected_total, cb, ctx);
    }
    if (status != 200 && status != 206) {
        wh->CloseHandle(hReq);
        return 0;
    }
    if (status == 200) {
        wchar_t cl_buf[64] = {0};
        DWORD cl_sz = sizeof(cl_buf);
        if (expected_total == 0 &&
            wh->QueryHeaders(hReq, INST_WINHTTP_QUERY_CONTENT_LENGTH, NULL, cl_buf, &cl_sz, NULL)) {
            expected_total = _wcstoui64(cl_buf, NULL, 10);
            if (io_expected_total && expected_total > 0) *io_expected_total = expected_total;
        }
        existing = 0;
    }

    FILE *out = fopen(part_path, existing > 0 ? "ab" : "wb");
    if (!out) {
        wh->CloseHandle(hReq);
        return 0;
    }

    uint8_t *chunk = (uint8_t *)malloc(262144);
    if (!chunk) {
        fclose(out);
        wh->CloseHandle(hReq);
        return 0;
    }

    uint64_t downloaded = existing;
    DWORD t_start = GetTickCount();
    DWORD t_last = t_start;
    for (;;) {
        if (cb && !cb(ctx, downloaded, expected_total, 0.0)) goto done;
        DWORD avail = 0;
        if (!wh->QueryDataAvailable(hReq, &avail)) goto done;
        if (avail == 0) break;
        DWORD to_read = avail > 262144 ? 262144 : avail;
        DWORD rd = 0;
        if (!wh->ReadData(hReq, chunk, to_read, &rd)) goto done;
        if (rd == 0) break;
        if (fwrite(chunk, 1, rd, out) != rd) goto done;
        downloaded += rd;

        DWORD now = GetTickCount();
        if (cb && (now - t_last >= 100 || (expected_total > 0 && downloaded >= expected_total))) {
            double elapsed = (now - t_start) > 10 ? (double)(now - t_start) / 1000.0 : 0.01;
            double mibs = ((double)(downloaded - existing) / (1024.0 * 1024.0)) / elapsed;
            if (!cb(ctx, downloaded, expected_total, mibs)) goto done;
            t_last = now;
        }
    }
    ok = (expected_total == 0) ? (downloaded > existing) : (downloaded == expected_total);

done:
    free(chunk);
    fclose(out);
    wh->CloseHandle(hReq);
    return ok;
}

/* ---- APK Auto-Detection & Asset Lookup ---- */
int installer_find_default_apk(char *out_path, size_t cap) {
    static const char *const preferred[] = {
        EDITION_APK_NAME,
        EDITION_APK_PARENT,
    };
    for (size_t i = 0; i < sizeof(preferred) / sizeof(preferred[0]); i++) {
        DWORD attr = GetFileAttributesA(preferred[i]);
        if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
            snprintf(out_path, cap, "%s", preferred[i]);
            return 1;
        }
    }
    static const char *const globs[] = { EDITION_APK_GLOB, "*.apk" };
    for (size_t g = 0; g < 2; g++) {
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(globs[g], &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                    snprintf(out_path, cap, "%s", fd.cFileName);
                    FindClose(h);
                    return 1;
                }
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
    }
    return 0;
}

int installer_pick_apk_dialog(char *out_path, size_t cap) {
    HMODULE comdlg = LoadLibraryA("comdlg32.dll");
    if (!comdlg) return 0;
    pfn_GetOpenFileNameA pGetOpen = NULL;
    FARPROC fp = GetProcAddress(comdlg, "GetOpenFileNameA");
    if (!fp) { FreeLibrary(comdlg); return 0; }
    memcpy(&pGetOpen, &fp, sizeof(fp));

    out_path[0] = '\0';
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = "Android APK (*.apk)\0*.apk\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = out_path;
    ofn.nMaxFile = (DWORD)cap;
    ofn.lpstrTitle = "Select " EDITION_APK_LABEL " APK";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    int res = pGetOpen(&ofn) ? 1 : 0;
    FreeLibrary(comdlg);
    return res;
}

int installer_read_apk_asset(const char *apk_path, const char *entry_name,
                             uint8_t **out_buf, size_t *out_len) {
    if (!apk_path || !apk_path[0] || !entry_name) return 0;
    ApkZip apk;
    if (!apk_zip_open(apk_path, &apk)) return 0;
    const ApkZipEntry *e = apk_zip_find(&apk, entry_name);
    int ok = e ? apk_zip_read(&apk, e, out_buf, out_len) : 0;
    apk_zip_close(&apk);
    return ok;
}

static int read_whole_file_mem(const char *path, uint8_t **out_buf, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    if (_fseeki64(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    __int64 sz = _ftelli64(f);
    if (sz < 0 || sz > 64LL * 1024LL * 1024LL) { fclose(f); return 0; }
    _fseeki64(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)(sz ? sz : 1));
    if (!buf) { fclose(f); return 0; }
    if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return 0;
    }
    fclose(f);
    *out_buf = buf;
    *out_len = (size_t)sz;
    return 1;
}

int installer_read_asset(const char *apk_path, const char *extract_dir,
                         const char *entry_name, uint8_t **out_buf, size_t *out_len) {
    if (extract_dir && extract_dir[0] && entry_name) {
        char path[MAX_PATH + 256];
        snprintf(path, sizeof(path), "%.250s/%.240s", extract_dir, entry_name);
        if (read_whole_file_mem(path, out_buf, out_len)) return 1;
    }
    return installer_read_apk_asset(apk_path, entry_name, out_buf, out_len);
}

/* ---- Async Installer Session ---- */
struct InstallerSession {
    CRITICAL_SECTION lock;
    HANDLE thread;
    volatile LONG cancel_flag;
    InstallerSnapshot snap;
    char url[512];
    A5PackItem *items;
    uint32_t count;
    uint64_t uncomp_total;
    uint64_t dl_pack_total;
    uint8_t *is_missing;
    uint32_t missing_cnt;
};

static void sess_set(InstallerSession *s, const InstallerPhase *ph, const uint32_t *checked,
                     const uint32_t *done, const uint64_t *bytes_dl, const double *mibs,
                     const double *frac, const char *cur_file,
                     const char *status, const char *detail) {
    EnterCriticalSection(&s->lock);
    if (ph) s->snap.phase = *ph;
    if (checked) s->snap.checked_files = *checked;
    if (done) s->snap.done_files = *done;
    if (bytes_dl) s->snap.bytes_downloaded = *bytes_dl;
    if (mibs) s->snap.speed_mibs = *mibs;
    if (frac) s->snap.fraction = *frac;
    if (cur_file) snprintf(s->snap.current_file, sizeof(s->snap.current_file), "%.127s", cur_file);
    if (status) snprintf(s->snap.status, sizeof(s->snap.status), "%.159s", status);
    if (detail) snprintf(s->snap.detail, sizeof(s->snap.detail), "%.159s", detail);
    LeaveCriticalSection(&s->lock);
}

static int sess_dl_progress_cb(void *ctx, uint64_t done, uint64_t total, double mibs) {
    InstallerSession *s = (InstallerSession *)ctx;
    if (InterlockedCompareExchange(&s->cancel_flag, 0, 0) != 0) return 0;
    if (mibs > 0.0 || (total > 0 && done >= total)) {
        InstallerPhase ph = INST_PHASE_DOWNLOADING;
        double frac = total ? ((double)done / (double)total) * 0.80 : 0.40;
        char det[160];
        if (total > 0) {
            snprintf(det, sizeof(det), "%.1f / %.1f MB (%.0f%%)  -  %.1f MB/s",
                     (double)done / (1024.0 * 1024.0),
                     (double)total / (1024.0 * 1024.0),
                     100.0 * (double)done / (double)total,
                     mibs);
        } else {
            snprintf(det, sizeof(det), "%.1f MB downloaded  -  %.1f MB/s",
                     (double)done / (1024.0 * 1024.0), mibs);
        }
        sess_set(s, &ph, NULL, NULL, &done, &mibs, &frac, NULL,
                 "Downloading official game data from Gameloft...", det);
    }
    return 1;
}

typedef struct {
    InstallerSession *s;
    uint32_t idx;
    uint32_t item_off;
    FILE *cur_fp;
    char cur_target[MAX_PATH + 140];
    char cur_tmp[MAX_PATH + 156];
    uint32_t missing_done;
    uint64_t uncomp_done;
    DWORD last_ui;
} UnpackRouter;

static int unpack_finish_current(UnpackRouter *r) {
    if (!r->cur_fp) return 1;
    int err = ferror(r->cur_fp);
    if (fclose(r->cur_fp) != 0) err = 1;
    r->cur_fp = NULL;
    if (err || r->item_off != r->s->items[r->idx].size) {
        DeleteFileA(r->cur_tmp);
        return 0;
    }
    if (!MoveFileExA(r->cur_tmp, r->cur_target,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileA(r->cur_tmp);
        return 0;
    }
    r->missing_done++;
    return 1;
}

static int unpack_advance_zero_files(UnpackRouter *r) {
    InstallerSession *s = r->s;
    while (r->idx < s->count && s->items[r->idx].size == 0) {
        if (s->is_missing[r->idx]) {
            char target[MAX_PATH + 140];
            snprintf(target, sizeof(target), "%.250s/%.127s",
                     s->snap.out_dir, base_filename(s->items[r->idx].name));
            if (!write_file_atomic(target, (const uint8_t *)"", 0)) return 0;
            r->missing_done++;
        }
        r->idx++;
        r->item_off = 0;
    }
    return 1;
}

static int unpack_stream_write_cb(void *ctx, const uint8_t *data, size_t len) {
    UnpackRouter *r = (UnpackRouter *)ctx;
    InstallerSession *s = r->s;
    if (InterlockedCompareExchange(&s->cancel_flag, 0, 0) != 0) return 0;

    size_t pos = 0;
    while (pos < len) {
        if (!unpack_advance_zero_files(r)) return 0;
        if (r->idx >= s->count) return 0;

        const A5PackItem *it = &s->items[r->idx];
        if (!r->cur_fp && s->is_missing[r->idx] && r->item_off == 0) {
            snprintf(r->cur_target, sizeof(r->cur_target), "%.250s/%.127s",
                     s->snap.out_dir, base_filename(it->name));
            snprintf(r->cur_tmp, sizeof(r->cur_tmp), "%s.tmp", r->cur_target);
            mkdirs_for_file(r->cur_tmp);
            r->cur_fp = fopen(r->cur_tmp, "wb");
            if (!r->cur_fp) return 0;
        }

        uint32_t rem = it->size - r->item_off;
        size_t take = len - pos;
        if (take > rem) take = rem;

        if (r->cur_fp && take > 0) {
            if (fwrite(data + pos, 1, take, r->cur_fp) != take) return 0;
        }
        r->item_off += (uint32_t)take;
        r->uncomp_done += (uint64_t)take;
        pos += take;

        if (r->item_off == it->size) {
            if (!unpack_finish_current(r)) return 0;
            r->idx++;
            r->item_off = 0;
            if (!unpack_advance_zero_files(r)) return 0;
        }
    }

    DWORD now = GetTickCount();
    if (now - r->last_ui >= 60 || r->idx >= s->count) {
        InstallerPhase ph = INST_PHASE_VERIFYING;
        double ufrac = s->uncomp_total ? (double)r->uncomp_done / (double)s->uncomp_total : 1.0;
        double frac = 0.80 + 0.20 * ufrac;
        uint32_t disp_idx = r->idx < s->count ? r->idx + 1u : s->count;
        const char *cur_nm = r->idx < s->count ? s->items[r->idx].name : "";
        char det[160];
        snprintf(det, sizeof(det), "Installing file %u / %u: %s",
                 disp_idx, s->count, cur_nm);
        sess_set(s, &ph, NULL, &disp_idx, NULL, NULL, &frac, cur_nm,
                 "Installing & verifying game files...", det);
        r->last_ui = now;
    }
    return 1;
}

#ifdef EDITION_324
static int local_324_markers_ok(const char *gd) {
    if (!gd || !gd[0]) return 0;
    static const char *const marker_names[] = {
        "gamecfg.bar",
        "ia.bar",
        "oconf.bar",
        "shaderSettings.bar",
        "strings.bar",
        "package_general.bar_001.cnk",
        "textures",
        "window",
        "raw_000.ogg",
    };
    WIN32_FILE_ATTRIBUTE_DATA fad;
    for (size_t i = 0; i < sizeof(marker_names) / sizeof(marker_names[0]); i++) {
        char path[MAX_PATH + 140];
        snprintf(path, sizeof(path), "%.250s/%s", gd, marker_names[i]);
        if (!GetFileAttributesExA(path, GetFileExInfoStandard, &fad)) return 0;
    }
    return 1;
}
#endif

static DWORD WINAPI sess_check_thread(LPVOID param) {
    InstallerSession *s = (InstallerSession *)param;
    InstallerPhase ph = INST_PHASE_CHECKING;
    double zero = 0.0;
#ifdef EDITION_324
    sess_set(s, &ph, NULL, NULL, NULL, NULL, &zero, "",
             "Checking local files...", "Verifying " EDITION_GAMEDATA_DIR "/...");
    if (local_324_markers_ok(s->snap.out_dir) || local_324_markers_ok("gamedata_324")) {
        uint32_t done_cnt = 1u;
        uint64_t sz = 0;
        double one = 1.0;
        ph = INST_PHASE_DONE;
        sess_set(s, &ph, &done_cnt, &done_cnt, &sz, NULL, &one, "",
                 "Local 3.2.4 files verified.", "Touch OK to continue.");
    } else {
        ph = INST_PHASE_NO_MANIFEST;
        sess_set(s, &ph, NULL, NULL, NULL, NULL, &zero, "",
                 "Local 3.2.4 game data missing.",
                 "Copy GloftA5HD files into " EDITION_GAMEDATA_DIR "/.");
    }
    return 0;
#endif
    sess_set(s, &ph, NULL, NULL, NULL, NULL, &zero, "",
             "Checking required files...", "Reading APK manifest (classes.dex)...");

    uint8_t *dex_buf = NULL;
    size_t dex_len = 0;
    if (!installer_read_asset(s->snap.apk_path, s->snap.extract_dir, "classes.dex",
                              &dex_buf, &dex_len)) {
        ph = INST_PHASE_NO_MANIFEST;
        sess_set(s, &ph, NULL, NULL, NULL, NULL, &zero, "",
                 EDITION_APK_LABEL " APK not found.",
                 "Select " EDITION_APK_NAME " to download official data.");
        return 0;
    }

    A5PackItem *items = NULL;
    uint32_t count = 0;
    uint64_t uncomp_total = 0;
    char url[512] = {0};
    int parsed = parse_dex_game_installer(dex_buf, dex_len, url, sizeof(url),
                                          &items, &count, &uncomp_total);
    free(dex_buf);
    if (parsed && !url[0]) {
        installer_load_datalink_url(s->snap.apk_path, s->snap.extract_dir, url, sizeof(url));
    }
    if (!parsed || !url[0]) {
        free(items);
        ph = INST_PHASE_NO_MANIFEST;
        sess_set(s, &ph, NULL, NULL, NULL, NULL, &zero, "",
                 "Incompatible APK manifest.",
                 "Select " EDITION_APK_NAME " to download official data.");
        return 0;
    }

    if (s->snap.apk_path[0]) {
        ApkZip apk;
        if (apk_zip_open(s->snap.apk_path, &apk)) {
            extract_support_from_apk(&apk, s->snap.extract_dir);
            apk_zip_close(&apk);
        }
    }

    uint8_t *is_missing = (uint8_t *)calloc(count, 1);
    if (!is_missing) { free(items); return 0; }
    uint32_t missing_cnt = 0;

    EnterCriticalSection(&s->lock);
    free(s->items);
    free(s->is_missing);
    snprintf(s->url, sizeof(s->url), "%s", url);
    s->items = items;
    s->count = count;
    s->uncomp_total = uncomp_total;
    s->is_missing = is_missing;
    s->snap.total_files = count;
    LeaveCriticalSection(&s->lock);

    for (uint32_t i = 0; i < count; i++) {
        if (InterlockedCompareExchange(&s->cancel_flag, 0, 0) != 0) {
            ph = INST_PHASE_CANCELED;
            sess_set(s, &ph, NULL, NULL, NULL, NULL, NULL, "", "Canceled.", "");
            return 0;
        }
        char path[MAX_PATH + 140];
        snprintf(path, sizeof(path), "%.250s/%.127s", s->snap.out_dir, base_filename(items[i].name));
        if (!file_exists_exact_size(path, items[i].size)) {
            is_missing[i] = 1;
            missing_cnt++;
        }
        if ((i & 31u) == 0 || i + 1 == count) {
            uint32_t chk = i + 1;
            double f = (double)chk / (double)count;
            char det[160];
            snprintf(det, sizeof(det), "Verified %u / %u files...", chk, count);
            sess_set(s, NULL, &chk, NULL, NULL, NULL, &f, NULL, "Checking required files...", det);
        }
    }

    /* Optional quick HEAD query so prompt displays exact compressed download size (132.4 MB) */
    uint64_t dl_total = s->dl_pack_total;
    if (missing_cnt > 0 && dl_total == 0) {
        WinHttpApi wh;
        if (load_winhttp(&wh)) {
            wchar_t host[256] = {0}, wpath[512] = {0};
            WORD port = 80;
            DWORD req_flags = 0;
            if (winhttp_crack(&wh, url, host, 256, wpath, 512, &port, &req_flags)) {
                HINTERNET hs = wh.Open(L"Dalvik/1.4.0 (Linux; U; Android 2.2; GT-P1000 Build/FROYO)",
                                       INST_WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, NULL, NULL, 0);
                if (hs) {
                    wh.SetTimeouts(hs, 4000, 4000, 4000, 4000);
                    HINTERNET hc = wh.Connect(hs, host, port, 0);
                    if (hc) {
                        dl_total = winhttp_head_length(&wh, hc, wpath, req_flags);
                        wh.CloseHandle(hc);
                    }
                    wh.CloseHandle(hs);
                }
            }
        }
        if (dl_total == 0) {
#ifdef EDITION_341
            dl_total = 107213398ULL;
#else
            dl_total = 138863062ULL;
#endif
        }
    }

    EnterCriticalSection(&s->lock);
    s->missing_cnt = missing_cnt;
    s->dl_pack_total = dl_total;
    s->snap.missing_files = missing_cnt;
    s->snap.pack_total_bytes = dl_total;
    s->snap.missing_bytes = dl_total;
    LeaveCriticalSection(&s->lock);

    const char *force_env = getenv("ASPHALT5_FORCE_INSTALLER");
    if (missing_cnt == 0 && force_env && strcmp(force_env, "prompt") == 0) {
        EnterCriticalSection(&s->lock);
        s->snap.missing_files = count;
        s->snap.pack_total_bytes = dl_total ? dl_total : 138863062ULL;
        s->snap.missing_bytes = s->snap.pack_total_bytes;
        s->snap.phase = INST_PHASE_ASK_DOWNLOAD;
        snprintf(s->snap.status, sizeof(s->snap.status), "Download prompt preview");
        snprintf(s->snap.detail, sizeof(s->snap.detail), "%.1f MB (%u files)",
                 (double)s->snap.missing_bytes / (1024.0 * 1024.0), count);
        LeaveCriticalSection(&s->lock);
        return 0;
    }

    if (missing_cnt == 0) {
        double one = 1.0;
        ph = INST_PHASE_DONE;
        sess_set(s, &ph, &count, &count, &uncomp_total, NULL, &one, "",
                 "The files have been successfully downloaded.",
                 "Touch OK to continue.");
    } else {
        double z = 0.0;
        ph = INST_PHASE_ASK_DOWNLOAD;
        char det[160];
        snprintf(det, sizeof(det), "%.1f MB download (%u file%s needed)",
                 (double)dl_total / (1024.0 * 1024.0),
                 missing_cnt, missing_cnt == 1 ? "" : "s");
        sess_set(s, &ph, &count, NULL, NULL, NULL, &z, "",
                 "Additional data required", det);
    }
    return 0;
}

static DWORD WINAPI sess_dl_thread(LPVOID param) {
    InstallerSession *s = (InstallerSession *)param;
    const char *out_dir = s->snap.out_dir;
    mkdirs_dir(out_dir);

    WinHttpApi wh;
    if (!load_winhttp(&wh)) {
        InstallerPhase ph = INST_PHASE_ERROR;
        sess_set(s, &ph, NULL, NULL, NULL, NULL, NULL, "",
                 "Download failed", "Could not initialize winhttp.dll");
        return 0;
    }

    wchar_t host[256] = {0}, wpath[512] = {0};
    WORD port = 80;
    DWORD req_flags = 0;
    if (!winhttp_crack(&wh, s->url, host, 256, wpath, 512, &port, &req_flags)) {
        InstallerPhase ph = INST_PHASE_ERROR;
        sess_set(s, &ph, NULL, NULL, NULL, NULL, NULL, "",
                 "Download failed", "Invalid Gameloft server URL");
        return 0;
    }

    HINTERNET hSession = wh.Open(
        L"Dalvik/1.4.0 (Linux; U; Android 2.2; GT-P1000 Build/FROYO)",
        INST_WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, NULL, NULL, 0);
    if (!hSession) {
        InstallerPhase ph = INST_PHASE_ERROR;
        sess_set(s, &ph, NULL, NULL, NULL, NULL, NULL, "",
                 "Connection failed", "Unable to open network session");
        return 0;
    }
    wh.SetTimeouts(hSession, 15000, 15000, 30000, 60000);
    HINTERNET hConnect = wh.Connect(hSession, host, port, 0);
    if (!hConnect) {
        wh.CloseHandle(hSession);
        InstallerPhase ph = INST_PHASE_ERROR;
        sess_set(s, &ph, NULL, NULL, NULL, NULL, NULL, "",
                 "Connection failed", "Could not reach dl.gameloft.com");
        return 0;
    }

    char part_path[MAX_PATH + 64];
    if (GetFileAttributesA(EDITION_GUEST_BIN) != INVALID_FILE_ATTRIBUTES) {
        snprintf(part_path, sizeof(part_path), EDITION_PART_FILE);
    } else {
        char tp[MAX_PATH] = {0};
        if (GetTempPathA(MAX_PATH, tp) > 0) {
            snprintf(part_path, sizeof(part_path), "%.240s%s", tp, EDITION_PART_NAME);
        } else {
            snprintf(part_path, sizeof(part_path), "%s", EDITION_PART_NAME);
        }
    }

    uint64_t expected_dl = s->dl_pack_total;
    int dl_ok = winhttp_download_pack_cb(&wh, hConnect, wpath, req_flags, part_path,
                                         &expected_dl, sess_dl_progress_cb, s);
    wh.CloseHandle(hConnect);
    wh.CloseHandle(hSession);

    if (dl_ok) {
        InstallerPhase ph = INST_PHASE_VERIFYING;
        double f = 0.80;
        sess_set(s, &ph, NULL, NULL, &expected_dl, NULL, &f, "",
                 "Installing & verifying game files...",
                 "Extracting compressed game package...");

        UnpackRouter router;
        memset(&router, 0, sizeof(router));
        router.s = s;
        if (!inflate_zlib_file(part_path, unpack_stream_write_cb, &router) ||
            router.idx != s->count || router.uncomp_done != s->uncomp_total) {
            if (router.cur_fp) {
                fclose(router.cur_fp);
                DeleteFileA(router.cur_tmp);
            }
            dl_ok = 0;
        } else {
            const char *keep = getenv("ASPHALT5_KEEP_PART");
            if (!keep || keep[0] != '1') DeleteFileA(part_path);
        }
    }

    if (InterlockedCompareExchange(&s->cancel_flag, 0, 0) != 0) {
        InstallerPhase ph = INST_PHASE_CANCELED;
        sess_set(s, &ph, NULL, NULL, NULL, NULL, NULL, "",
                 "Download canceled", "Partial download saved for resume.");
    } else if (!dl_ok) {
        InstallerPhase ph = INST_PHASE_ERROR;
        sess_set(s, &ph, NULL, NULL, NULL, NULL, NULL, "",
                 "An error has occurred installing the files.",
                 "Check your internet connection and retry.");
    } else {
        double one = 1.0;
        uint32_t total_f = s->count;
        InstallerPhase ph = INST_PHASE_DONE;
        sess_set(s, &ph, NULL, &total_f, NULL, NULL, &one, "",
                 "The files have been successfully downloaded.",
                 "Touch OK to continue.");
    }
    return 0;
}

InstallerSession *installer_session_open(const char *apk_path, const char *out_dir,
                                         const char *extract_dir) {
    InstallerSession *s = (InstallerSession *)calloc(1, sizeof(InstallerSession));
    if (!s) return NULL;
    InitializeCriticalSection(&s->lock);
    s->snap.phase = INST_PHASE_CHECKING;
    if (apk_path) snprintf(s->snap.apk_path, sizeof(s->snap.apk_path), "%s", apk_path);
    snprintf(s->snap.out_dir, sizeof(s->snap.out_dir), "%s", out_dir ? out_dir : EDITION_GAMEDATA_DIR);
    snprintf(s->snap.extract_dir, sizeof(s->snap.extract_dir), "%s",
             extract_dir ? extract_dir : EDITION_EXTRACT_DIR);
    return s;
}

void installer_session_set_apk(InstallerSession *s, const char *apk_path) {
    if (!s) return;
    EnterCriticalSection(&s->lock);
    snprintf(s->snap.apk_path, sizeof(s->snap.apk_path), "%s", apk_path ? apk_path : "");
    LeaveCriticalSection(&s->lock);
}

void installer_session_start_check(InstallerSession *s) {
    if (!s) return;
    if (s->thread) {
        WaitForSingleObject(s->thread, INFINITE);
        CloseHandle(s->thread);
        s->thread = NULL;
    }
    InterlockedExchange(&s->cancel_flag, 0);
    s->thread = CreateThread(NULL, 0, sess_check_thread, s, 0, NULL);
}

void installer_session_start_download(InstallerSession *s) {
    if (!s) return;
    if (s->thread) {
        WaitForSingleObject(s->thread, INFINITE);
        CloseHandle(s->thread);
        s->thread = NULL;
    }
    InterlockedExchange(&s->cancel_flag, 0);
    InstallerPhase ph = INST_PHASE_DOWNLOADING;
    double z = 0.0;
    sess_set(s, &ph, NULL, NULL, NULL, NULL, &z, "",
             "Connecting to Gameloft server...", "");
    s->thread = CreateThread(NULL, 0, sess_dl_thread, s, 0, NULL);
}

void installer_session_snapshot(InstallerSession *s, InstallerSnapshot *out) {
    if (!s || !out) return;
    EnterCriticalSection(&s->lock);
    *out = s->snap;
    LeaveCriticalSection(&s->lock);
}

void installer_session_cancel(InstallerSession *s) {
    if (!s) return;
    InterlockedExchange(&s->cancel_flag, 1);
}

void installer_session_close(InstallerSession *s) {
    if (!s) return;
    InterlockedExchange(&s->cancel_flag, 1);
    if (s->thread) {
        WaitForSingleObject(s->thread, INFINITE);
        CloseHandle(s->thread);
    }
    DeleteCriticalSection(&s->lock);
    free(s->items);
    free(s->is_missing);
    free(s);
}

int installer_quick_verify_gamedata(const char *apk_path, const char *extract_dir, const char *out_dir) {
    const char *gd = (out_dir && out_dir[0]) ? out_dir : EDITION_GAMEDATA_DIR;
#ifdef EDITION_324
    (void)apk_path; (void)extract_dir;
    if (local_324_markers_ok(gd)) return 1;
    if (local_324_markers_ok("gamedata_324")) return 1;
    return 0;
#else
    uint8_t *dex_buf = NULL;
    size_t dex_len = 0;
    if (installer_read_asset(apk_path, extract_dir, "classes.dex", &dex_buf, &dex_len)) {
        A5PackItem *items = NULL;
        uint32_t count = 0;
        uint64_t uncomp_total = 0;
        char url[512] = {0};
        int ok = parse_dex_game_installer(dex_buf, dex_len, url, sizeof(url),
                                          &items, &count, &uncomp_total);
        free(dex_buf);
        if (ok) {
            int all_good = 1;
            for (uint32_t i = 0; i < count; i++) {
                char path[MAX_PATH + 140];
                snprintf(path, sizeof(path), "%.250s/%.127s",
                         gd, base_filename(items[i].name));
                if (!file_exists_exact_size(path, items[i].size)) {
                    all_good = 0;
                    break;
                }
            }
            free(items);
            return all_good;
        }
    }
    /* No APK / DEX available: check core game data markers so standalone gamedata/ boots */
    static const char *const marker_names[] = {
        "gamecfg.bar",
        "ia.bar",
        "oconf.bar",
        "LOGO.mp4",
        "package_general.bar_001.cnk",
        "Ultimate_Music_A101_H264.mp4",
    };
    WIN32_FILE_ATTRIBUTE_DATA fad;
    for (size_t i = 0; i < sizeof(marker_names) / sizeof(marker_names[0]); i++) {
        char path[MAX_PATH + 140];
        snprintf(path, sizeof(path), "%.250s/%s", gd, marker_names[i]);
        if (!GetFileAttributesExA(path, GetFileExInfoStandard, &fad)) return 0;
    }
    return 1;
#endif
}

int installer_ensure_gamedata(void) {
    const char *skip = getenv("ASPHALT5_NO_INSTALLER");
    if (skip && skip[0] == '1') return 1;
#ifdef EDITION_324
    if (installer_quick_verify_gamedata(NULL, NULL, EDITION_GAMEDATA_DIR)) return 1;
    MessageBoxA(NULL,
                EDITION_APK_LABEL " local game data is missing.\n\n"
                "Place the GloftA5HD data files inside " EDITION_GAMEDATA_DIR "/ (or gamedata_324/).",
                EDITION_INSTALLER_DLG, MB_OK | MB_ICONERROR);
    return 0;
#endif

    char apk_path[MAX_PATH] = {0};
    int have_apk = installer_find_default_apk(apk_path, sizeof(apk_path));
    if (!have_apk && !installer_pick_apk_dialog(apk_path, sizeof(apk_path))) {
        MessageBoxA(NULL,
                    EDITION_APK_LABEL " game data is missing and no APK was selected.\n\n"
                    "Place " EDITION_APK_NAME " next to the executable or run tools/download_gamedata.py.",
                    EDITION_INSTALLER_DLG, MB_OK | MB_ICONERROR);
        return 0;
    }

    InstallerSession *s = installer_session_open(apk_path, EDITION_GAMEDATA_DIR, EDITION_EXTRACT_DIR);
    if (!s) return 0;
    installer_session_start_check(s);
    InstallerSnapshot snap;
    for (;;) {
        installer_session_snapshot(s, &snap);
        if (snap.phase != INST_PHASE_CHECKING) break;
        Sleep(40);
    }
    if (snap.phase == INST_PHASE_DONE) {
        installer_session_close(s);
        return 1;
    }
    if (snap.phase == INST_PHASE_ASK_DOWNLOAD) {
        char msg[512];
        snprintf(msg, sizeof(msg),
                 "This game requires additional data (%.1f MB download, %u files) to run.\n"
                 "Do you want to launch the download from Gameloft servers now?",
                 (double)snap.missing_bytes / (1024.0 * 1024.0), snap.missing_files);
        if (MessageBoxA(NULL, msg, EDITION_INSTALLER_DLG,
                        MB_YESNO | MB_ICONQUESTION) == IDYES) {
            installer_session_start_download(s);
            for (;;) {
                installer_session_snapshot(s, &snap);
                if (snap.phase == INST_PHASE_DONE || snap.phase == INST_PHASE_ERROR ||
                    snap.phase == INST_PHASE_CANCELED) break;
                Sleep(80);
            }
        }
    }
    int ok = (snap.phase == INST_PHASE_DONE);
    installer_session_close(s);
    return ok;
}
