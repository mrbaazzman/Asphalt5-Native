#ifndef ASPHALT5_INSTALLER_H
#define ASPHALT5_INSTALLER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    INST_PHASE_NO_MANIFEST = 0,
    INST_PHASE_CHECKING,
    INST_PHASE_ASK_DOWNLOAD,
    INST_PHASE_DOWNLOADING,
    INST_PHASE_VERIFYING,
    INST_PHASE_DONE,
    INST_PHASE_ERROR,
    INST_PHASE_CANCELED
} InstallerPhase;

typedef struct {
    InstallerPhase phase;
    uint32_t total_files;
    uint32_t checked_files;
    uint32_t missing_files;
    uint32_t done_files;
    uint64_t pack_total_bytes;
    uint64_t missing_bytes;
    uint64_t bytes_downloaded;
    double speed_mibs;
    double fraction;
    char current_file[128];
    char status[160];
    char detail[160];
    char apk_path[260];
    char out_dir[260];
    char extract_dir[260];
} InstallerSnapshot;

typedef struct InstallerSession InstallerSession;

/* Fast synchronous startup check: returns 1 if all manifest files (or core files if no APK/DEX) exist with expected sizes. */
int installer_quick_verify_gamedata(const char *apk_path, const char *extract_dir, const char *out_dir);

/* Standalone Win32 message-box fallback check & install. Returns 1 on success. */
int installer_ensure_gamedata(void);

/* In-game OpenGL ES first-launch installer UI (uses platform_* window/input/GLES2). */
int installer_ensure_gamedata_gl(void);

/* Shared APK / Disk / PNG helpers. */
int installer_find_default_apk(char *out_path, size_t cap);
int installer_pick_apk_dialog(char *out_path, size_t cap);
int installer_read_apk_asset(const char *apk_path, const char *entry_name,
                             uint8_t **out_buf, size_t *out_len);
int installer_read_asset(const char *apk_path, const char *extract_dir,
                         const char *entry_name, uint8_t **out_buf, size_t *out_len);
int installer_decode_png_mem(const uint8_t *png, size_t png_len,
                             uint8_t **out_rgba, int *out_w, int *out_h);

InstallerSession *installer_session_open(const char *apk_path, const char *out_dir,
                                         const char *extract_dir);
void installer_session_set_apk(InstallerSession *s, const char *apk_path);
void installer_session_start_check(InstallerSession *s);
void installer_session_start_download(InstallerSession *s);
void installer_session_snapshot(InstallerSession *s, InstallerSnapshot *out);
void installer_session_cancel(InstallerSession *s);
void installer_session_close(InstallerSession *s);

#ifdef __cplusplus
}
#endif

#endif
