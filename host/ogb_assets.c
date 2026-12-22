/*
 * ogb_assets.c - Clean-room retail folder, ISO9660/Joliet and BIN/CUE asset
 * inspector and importer. ogb_cab.c reads the InstallShield sets it finds.
 */
#define _GNU_SOURCE
#include "ogb_assets.h"
#include "ogb_cab.h"
#include "ogb_config.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#define OGB_FSEEK64 _fseeki64
#define OGB_FTELL64 _ftelli64
#define OGB_STRCASECMP _stricmp
#define OGB_STRNCASECMP _strnicmp
#else
#include <strings.h>
#include <sys/types.h>
#include <unistd.h>
#define OGB_FSEEK64 fseeko
#define OGB_FTELL64 ftello
#define OGB_STRCASECMP strcasecmp
#define OGB_STRNCASECMP strncasecmp
#endif

#define TS_BASE_V11 0x3C03FD69u
#define TS_CC_V11   0x3CF57142u

static uint16_t rd16le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int is_dir_path(const char *p) {
    struct stat st;
    return p && *p && stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static int is_file_path(const char *p) {
    struct stat st;
    return p && *p && stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static void set_err(char *buf, size_t sz, const char *msg) {
    if (buf && sz > 0) snprintf(buf, sz, "%s", msg ? msg : "unknown error");
}

static int ends_with_ci(const char *s, const char *suffix) {
    size_t ls = strlen(s), lf = strlen(suffix);
    if (ls < lf) return 0;
    return OGB_STRCASECMP(s + ls - lf, suffix) == 0;
}

static void path_dirname(const char *path, char *out, size_t out_sz) {
    snprintf(out, out_sz, "%s", path ? path : "");
    char *sl = strrchr(out, '/');
    char *bs = strrchr(out, '\\');
    if (bs && (!sl || bs > sl)) sl = bs;
    if (sl) *sl = '\0';
    else snprintf(out, out_sz, ".");
}

static void path_join(char *out, size_t out_sz, const char *a, const char *b) {
    size_t la = strlen(a);
    while (la > 1 && (a[la - 1] == '/' || a[la - 1] == '\\')) la--;
    while (*b == '/' || *b == '\\') b++;
    snprintf(out, out_sz, "%.*s/%s", (int)la, a, b);
}

int ogb_find_ci(const char *root, const char *rel_path, char *out, size_t out_sz) {
    if (!root || !*root || !rel_path || !*rel_path) return 0;
    char cur[1024];
    snprintf(cur, sizeof cur, "%s", root);
    size_t lc = strlen(cur);
    while (lc > 1 && (cur[lc - 1] == '/' || cur[lc - 1] == '\\')) cur[--lc] = '\0';

    char rel[1024];
    snprintf(rel, sizeof rel, "%s", rel_path);
    char *p = rel;
    while (*p == '/' || *p == '\\') p++;

    while (*p) {
        char *sep = p;
        while (*sep && *sep != '/' && *sep != '\\') sep++;
        char saved = *sep;
        *sep = '\0';

        /* Fast exact check first */
        char exact[2048];
        size_t clen = strlen(cur), plen = strlen(p);
        if (clen + 1 + plen >= sizeof cur) return 0;
        memcpy(exact, cur, clen);
        exact[clen] = '/';
        memcpy(exact + clen + 1, p, plen + 1);
        struct stat st;
        if (stat(exact, &st) == 0) {
            memcpy(cur, exact, clen + 1 + plen + 1);
        } else {
            DIR *d = opendir(cur);
            if (!d) return 0;
            struct dirent *de;
            int found = 0;
            while ((de = readdir(d)) != NULL) {
                if (OGB_STRCASECMP(de->d_name, p) == 0) {
                    size_t dlen = strlen(de->d_name);
                    if (clen + 1 + dlen >= sizeof cur) break;
                    cur[clen] = '/';
                    memcpy(cur + clen + 1, de->d_name, dlen + 1);
                    found = 1;
                    break;
                }
            }
            closedir(d);
            if (!found) return 0;
        }
        if (!saved) break;
        p = sep + 1;
        while (*p == '/' || *p == '\\') p++;
    }
    if (out && out_sz > 0) snprintf(out, out_sz, "%s", cur);
    return 1;
}

const char *ogb_exe_status_str(ogb_exe_status_t st) {
    switch (st) {
    case OGB_EXE_READY_V11:     return "Ready (v1.1 unwrapped)";
    case OGB_EXE_STEAMSTUB:     return "SteamStub DRM (.bind) - unwrap required";
    case OGB_EXE_OTHER_VERSION: return "Unwrapped (non-v1.1 timestamp)";
    case OGB_EXE_INVALID:       return "Invalid PE file";
    default:                    return "Not found";
    }
}

void ogb_inspect_exe(const char *path, int expected_variant, ogb_exe_info_t *out) {
    memset(out, 0, sizeof *out);
    if (!path || !*path) {
        out->status = OGB_EXE_MISSING;
        snprintf(out->note, sizeof out->note, "Not found");
        return;
    }
    snprintf(out->path, sizeof out->path, "%s", path);
    FILE *f = fopen(path, "rb");
    if (!f) {
        out->status = OGB_EXE_MISSING;
        snprintf(out->note, sizeof out->note, "File not found");
        return;
    }
    OGB_FSEEK64(f, 0, SEEK_END);
    int64_t fsz = OGB_FTELL64(f);
    OGB_FSEEK64(f, 0, SEEK_SET);
    out->size = (fsz > 0 && fsz < 0xFFFFFFFFLL) ? (uint32_t)fsz : 0;

    uint8_t dos[64];
    if (fread(dos, 1, sizeof dos, f) != sizeof dos || dos[0] != 'M' || dos[1] != 'Z') {
        fclose(f);
        out->status = OGB_EXE_INVALID;
        snprintf(out->note, sizeof out->note, "Not an MZ/PE executable");
        return;
    }
    uint32_t pe_off = rd32le(dos + 0x3C);
    if (pe_off + 24 > out->size || OGB_FSEEK64(f, pe_off, SEEK_SET) != 0) {
        fclose(f);
        out->status = OGB_EXE_INVALID;
        snprintf(out->note, sizeof out->note, "Truncated PE header");
        return;
    }
    uint8_t pe[24];
    if (fread(pe, 1, sizeof pe, f) != sizeof pe || memcmp(pe, "PE\0\0", 4) != 0) {
        fclose(f);
        out->status = OGB_EXE_INVALID;
        snprintf(out->note, sizeof out->note, "Missing PE signature");
        return;
    }
    uint16_t machine = rd16le(pe + 4);
    uint16_t nsec = rd16le(pe + 6);
    uint32_t ts = rd32le(pe + 8);
    uint16_t opt_sz = rd16le(pe + 20);
    out->timestamp = ts;

    if (machine != 0x014Cu) {
        fclose(f);
        out->status = OGB_EXE_INVALID;
        snprintf(out->note, sizeof out->note, "Not a 32-bit x86 PE (machine 0x%04X)", machine);
        return;
    }

    if (OGB_FSEEK64(f, (int64_t)pe_off + 24 + opt_sz, SEEK_SET) == 0) {
        for (uint16_t i = 0; i < nsec && i < 96; i++) {
            uint8_t sh[40];
            if (fread(sh, 1, sizeof sh, f) != sizeof sh) break;
            if (memcmp(sh, ".bind\0", 6) == 0 || memcmp(sh, ".bind", 5) == 0) {
                out->has_bind_section = 1;
            }
        }
    }
    fclose(f);

    uint32_t want_ts = expected_variant ? TS_CC_V11 : TS_BASE_V11;
    if (out->has_bind_section) {
        out->status = OGB_EXE_STEAMSTUB;
        snprintf(out->note, sizeof out->note,
                 "SteamStub DRM (.bind) present; unwrap your copy before lifting");
    } else if (ts == want_ts) {
        out->status = OGB_EXE_READY_V11;
        snprintf(out->note, sizeof out->note,
                 "v1.1 unwrapped (timestamp 0x%08X, %u bytes)", ts, out->size);
    } else {
        out->status = OGB_EXE_OTHER_VERSION;
        snprintf(out->note, sizeof out->note,
                 "Unwrapped PE (timestamp 0x%08X; expected v1.1 0x%08X)", ts, want_ts);
    }
}

static int dir_has_ogg_music(const char *game_dir) {
    char mdir[1024];
    if (!ogb_find_ci(game_dir, "MUSIC", mdir, sizeof mdir) || !is_dir_path(mdir)) return 0;
    DIR *d = opendir(mdir);
    if (!d) return 0;
    struct dirent *de;
    int found = 0;
    while ((de = readdir(d)) != NULL) {
        if (ends_with_ci(de->d_name, ".ogg") || ends_with_ci(de->d_name, ".wav")) {
            found = 1;
            break;
        }
    }
    closedir(d);
    return found;
}

static int dir_has_cue_file(const char *dir, char *out, size_t out_sz) {
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *de;
    int found = 0;
    while ((de = readdir(d)) != NULL) {
        if (ends_with_ci(de->d_name, ".cue")) {
            if (out && out_sz > 0) path_join(out, out_sz, dir, de->d_name);
            found = 1;
            break;
        }
    }
    closedir(d);
    return found;
}

static int has_required_file(const char *dir, const char *rel) {
    char path[1024];
    struct stat st;
    return ogb_find_ci(dir, rel, path, sizeof path) && stat(path, &st) == 0 &&
           S_ISREG(st.st_mode) && st.st_size > 0;
}

/* An InstallShield set in a folder: its header, or its first cabinet when it has none. */
static int find_cab_header(const char *dir, char *out, size_t out_sz) {
    static const char *const names[] = {
        "data1.hdr", "Setup/data1.hdr", "Install/data1.hdr",
        "data1.cab", "Setup/data1.cab", "Install/data1.cab",
    };
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if (ogb_find_ci(dir, names[i], out, out_sz)) return 1;
    return 0;
}

void ogb_inspect_dir(const char *dir, const char *optional_cue, ogb_asset_report_t *out) {
    memset(out, 0, sizeof *out);
    if (!dir || !*dir || !is_dir_path(dir)) {
        out->dir_exists = 0;
        snprintf(out->music_note, sizeof out->music_note, "Select an install folder or import an ISO");
        return;
    }
    out->dir_exists = 1;

    /* Auto-descend into Game/ or GameData/ when the user picks the top-level Steam/Retail folder. */
    char resolved[1024];
    snprintf(resolved, sizeof resolved, "%s", dir);
    char tmp[1024];
    if (!ogb_find_ci(resolved, "Data/GENIE.DAT", tmp, sizeof tmp) &&
        !ogb_find_ci(resolved, "Battlegrounds.exe", tmp, sizeof tmp)) {
        if (ogb_find_ci(dir, "Game", tmp, sizeof tmp) && is_dir_path(tmp)) {
            snprintf(resolved, sizeof resolved, "%s", tmp);
        } else if (ogb_find_ci(dir, "GameData", tmp, sizeof tmp) && is_dir_path(tmp)) {
            snprintf(resolved, sizeof resolved, "%s", tmp);
        }
    }
    snprintf(out->resolved_dir, sizeof out->resolved_dir, "%s", resolved);

    out->has_base_data = has_required_file(resolved, "Data/GENIE.DAT") &&
                         has_required_file(resolved, "language.dll");
    out->has_cc_data = has_required_file(resolved, "Data/genie_x1.dat") &&
                       has_required_file(resolved, "language_x1.dll");

    out->has_sound = ogb_find_ci(resolved, "Sound", tmp, sizeof tmp) && is_dir_path(tmp);
    out->has_music_ogg = dir_has_ogg_music(resolved);

    if (optional_cue && *optional_cue && is_file_path(optional_cue)) {
        out->has_cd_cue = 1;
    } else if (dir_has_cue_file(resolved, NULL, 0) || dir_has_cue_file(dir, NULL, 0)) {
        out->has_cd_cue = 1;
    }

    if (out->has_music_ogg && out->has_cd_cue) {
        snprintf(out->music_note, sizeof out->music_note, "MUSIC/Track*.ogg + Red Book CUE");
    } else if (out->has_music_ogg) {
        snprintf(out->music_note, sizeof out->music_note, "MUSIC/Track*.ogg (Steam/GOG)");
    } else if (out->has_cd_cue) {
        snprintf(out->music_note, sizeof out->music_note, "Red Book CD-Audio (.cue)");
    } else {
        snprintf(out->music_note, sizeof out->music_note, "No music tracks detected");
    }

    if (find_cab_header(dir, tmp, sizeof tmp) || find_cab_header(resolved, tmp, sizeof tmp)) {
        out->has_installshield_cab = 1;
    }

    if (ogb_find_ci(resolved, "Battlegrounds.exe", tmp, sizeof tmp)) {
        ogb_inspect_exe(tmp, 0, &out->base_exe);
    } else {
        ogb_inspect_exe(NULL, 0, &out->base_exe);
    }
    if (ogb_find_ci(resolved, "battlegrounds_x1.exe", tmp, sizeof tmp)) {
        ogb_inspect_exe(tmp, 1, &out->cc_exe);
    } else {
        ogb_inspect_exe(NULL, 1, &out->cc_exe);
    }
}

int ogb_autodetect_install(char *out, size_t out_sz) {
    static const char *const candidates[] = {
#ifdef _WIN32
        "C:\\Program Files (x86)\\Steam\\steamapps\\common\\STAR WARS - Galactic Battlegrounds Saga\\Game",
        "C:\\Program Files\\Steam\\steamapps\\common\\STAR WARS - Galactic Battlegrounds Saga\\Game",
        "D:\\SteamLibrary\\steamapps\\common\\STAR WARS - Galactic Battlegrounds Saga\\Game",
        "E:\\SteamLibrary\\steamapps\\common\\STAR WARS - Galactic Battlegrounds Saga\\Game",
        "C:\\GOG Games\\Star Wars - Galactic Battlegrounds Saga\\Game",
        "C:\\Program Files (x86)\\GOG Galaxy\\Games\\Star Wars - Galactic Battlegrounds Saga\\Game",
        "C:\\Program Files (x86)\\LucasArts\\Star Wars Galactic Battlegrounds\\Game",
        "C:\\Program Files\\LucasArts\\Star Wars Galactic Battlegrounds\\Game",
#else
        "/mnt/e/SteamLibrary/steamapps/common/STAR WARS - Galactic Battlegrounds Saga/Game",
        "/mnt/d/SteamLibrary/steamapps/common/STAR WARS - Galactic Battlegrounds Saga/Game",
        "/mnt/c/Program Files (x86)/Steam/steamapps/common/STAR WARS - Galactic Battlegrounds Saga/Game",
        "/mnt/c/GOG Games/Star Wars - Galactic Battlegrounds Saga/Game",
        "/mnt/c/Program Files (x86)/LucasArts/Star Wars Galactic Battlegrounds/Game",
#endif
    };

#ifndef _WIN32
    const char *home = getenv("HOME");
    if (home && *home) {
        static const char *const home_rel[] = {
            ".local/share/Steam/steamapps/common/STAR WARS - Galactic Battlegrounds Saga/Game",
            ".steam/steam/steamapps/common/STAR WARS - Galactic Battlegrounds Saga/Game",
            "GOG Games/Star Wars - Galactic Battlegrounds Saga/Game",
        };
        for (size_t i = 0; i < sizeof home_rel / sizeof *home_rel; i++) {
            char cand[1024];
            snprintf(cand, sizeof cand, "%s/%s", home, home_rel[i]);
            ogb_asset_report_t rep;
            ogb_inspect_dir(cand, NULL, &rep);
            if (rep.has_base_data || rep.has_cc_data) {
                snprintf(out, out_sz, "%s", rep.resolved_dir);
                return 1;
            }
        }
    }
#endif

    for (size_t i = 0; i < sizeof candidates / sizeof *candidates; i++) {
        ogb_asset_report_t rep;
        ogb_inspect_dir(candidates[i], NULL, &rep);
        if (rep.has_base_data || rep.has_cc_data) {
            snprintf(out, out_sz, "%s", rep.resolved_dir);
            return 1;
        }
    }
    return 0;
}

/* ---- Safe relative path normalization ---- */
static int sanitize_rel_path(const char *raw, char *out, size_t out_sz) {
    char tmp[1024];
    if (!raw || strlen(raw) >= sizeof tmp) return -1;
    size_t o = 0;
    for (size_t i = 0; raw[i]; i++) {
        char c = raw[i];
        if (c == '\\') c = '/';
        if ((unsigned char)c < 0x20u) continue;
        if (c == ':' && o <= 2) { o = 0; continue; } /* strip drive letter if any */
        tmp[o++] = c;
    }
    tmp[o] = '\0';

    /* Strip leading slashes and InstallShield placeholder roots (<TARGETDIR>/, Game/, GameData/) */
    char *p = tmp;
    while (*p == '/') p++;
    if (*p == '<') {
        char *gt = strchr(p, '>');
        if (gt) {
            p = gt + 1;
            while (*p == '/') p++;
        }
    }
    if (OGB_STRNCASECMP(p, "Game/", 5) == 0) p += 5;
    else if (OGB_STRNCASECMP(p, "GameData/", 9) == 0) p += 9;
    while (*p == '/') p++;

    /* Reject path traversal ("..") */
    char clean[1024];
    size_t co = 0;
    const char *s = p;
    while (*s) {
        const char *seg = s;
        while (*s && *s != '/') s++;
        size_t slen = (size_t)(s - seg);
        if (slen == 0 || (slen == 1 && seg[0] == '.')) {
            /* skip */
        } else if (slen == 2 && seg[0] == '.' && seg[1] == '.') {
            return -1;
        } else {
            if (co > 0 && co + 1 < sizeof clean) clean[co++] = '/';
            if (co + slen + 1 >= sizeof clean) return -1;
            memcpy(clean + co, seg, slen);
            co += slen;
        }
        if (*s == '/') s++;
    }
    clean[co] = '\0';
    if (co == 0) return -1;
    if (co >= out_sz) return -1;
    memcpy(out, clean, co + 1);
    return 0;
}

/* Only use directories this import created. Never empty or reuse a shared
 * work directory from an earlier import. */
static int reserve_dir(const char *base, char *out, size_t out_sz) {
    for (int i = 0; i < 10000; ++i) {
        int n = i ? snprintf(out, out_sz, "%s-%d", base, i)
                  : snprintf(out, out_sz, "%s", base);
        if (n < 0 || (size_t)n >= out_sz) return -1;
#ifdef _WIN32
        if (_mkdir(out) == 0) return 0;
#else
        if (mkdir(out, 0700) == 0) return 0;
#endif
        if (errno != EEXIST) return -1;
    }
    return -1;
}

int ogb_new_import_dir(char *out, size_t out_sz) {
    char base[1024], parent[1024];
    if (ogb_default_data_dir(base, sizeof base) != 0 ||
        ogb_abspath(base, base, sizeof base) != 0) return -1;
    size_t n = strlen(base);
    while (n > 1 && (base[n-1] == '/' || base[n-1] == '\\')) base[--n] = '\0';
    path_dirname(base, parent, sizeof parent);
    if (!*parent || ogb_mkdir_p(parent) != 0) return -1;
    return reserve_dir(base, out, out_sz);
}

static int write_file_bytes(const char *dest_root, const char *rel_path,
                            const uint8_t *data, size_t len) {
    char clean[1024];
    if (sanitize_rel_path(rel_path, clean, sizeof clean) != 0 ||
        strlen(dest_root) + strlen(clean) + 2 > 1200) return -1;
    char full[1200];
    path_join(full, sizeof full, dest_root, clean);
    char parent[1200];
    path_dirname(full, parent, sizeof parent);
    if (ogb_mkdir_p(parent) != 0) return -1;

    char temp[1300];
    FILE *f = ogb_start_output(full, temp, sizeof temp);
    if (!f) return -1;
    int failed = len && fwrite(data, 1, len, f) != len;
    return ogb_finish_output(f, temp, full, failed);
}

#ifdef _WIN32
static HANDLE open_for_identity(const char *path) {
    return CreateFileA(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
}
#endif

/* Distinct names can still refer to the same file through hard links. */
static int same_file_path(const char *src, const char *dst) {
#ifdef _WIN32
    HANDLE b = open_for_identity(dst);
    if (b == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ? 0 : -1;
    }
    HANDLE a = open_for_identity(src);
    BY_HANDLE_FILE_INFORMATION x, y;
    int ok = a != INVALID_HANDLE_VALUE && GetFileInformationByHandle(a, &x) &&
             GetFileInformationByHandle(b, &y);
    if (a != INVALID_HANDLE_VALUE) CloseHandle(a);
    CloseHandle(b);
    if (!ok) return -1;
    return x.dwVolumeSerialNumber == y.dwVolumeSerialNumber &&
           x.nFileIndexHigh == y.nFileIndexHigh && x.nFileIndexLow == y.nFileIndexLow;
#else
    struct stat a, b;
    if (stat(dst, &b) != 0) return errno == ENOENT ? 0 : -1;
    if (stat(src, &a) != 0) return -1;
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
#endif
}

static int copy_file_path(const char *src, const char *dst) {
    char parent[1200];
    path_dirname(dst, parent, sizeof parent);
    if (ogb_mkdir_p(parent) != 0 || same_file_path(src, dst) != 0) return -1;
    FILE *in = fopen(src, "rb");
    if (!in) return -1;
    char temp[1300];
    FILE *out = ogb_start_output(dst, temp, sizeof temp);
    if (!out) { fclose(in); return -1; }
    uint8_t buf[65536];
    size_t n;
    int err = 0;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) { err = -1; break; }
    }
    if (ferror(in)) err = -1;
    if (fclose(in) != 0) err = -1;
    return ogb_finish_output(out, temp, dst, err);
}

/* ---- InstallShield sets (ogb_cab.c) ---- */
typedef struct {
    const char *dest;
    ogb_progress_fn cb;
    void *ud;
} cab_dest_t;

static int save_cab_file(void *ud, const char *name, const uint8_t *data, size_t size,
                         int number, int total) {
    const cab_dest_t *d = (const cab_dest_t *)ud;
    if (d->cb) d->cb(number, total, name, d->ud);
    return write_file_bytes(d->dest, name, data, size);
}

int ogb_extract_installshield(const char *hdr_path, const char *dest_dir,
                              ogb_progress_fn cb, void *ud,
                              char *err_buf, size_t err_sz) {
    cab_dest_t dest = { dest_dir, cb, ud };
    int n = ogb_cab_read(hdr_path, save_cab_file, &dest, err_buf, err_sz);
    return n == OGB_CAB_PART_MISSING ? OGB_NEED_DISC : n;
}

/* ============================================================================
 * ISO9660 + Joliet + BIN/CUE Disc Image Reader (clean-room pure C)
 * ============================================================================ */

typedef struct {
    FILE *f;
    uint32_t sector_stride; /* 2048 or 2352 */
    uint32_t data_offset;   /* 0 (ISO), 16 (Mode 1), 24 (Mode 2 XA Form 1) */
    uint32_t base_lba;      /* Track 1 LBA offset (usually 0) */
    int has_audio_tracks;
    int joliet;
    uint32_t root_lba;
    uint32_t root_size;
    char volume_id[64];
} iso_disc_t;

static int iso_read_sector(const iso_disc_t *d, uint32_t lba, uint8_t out[2048]) {
    int64_t off = ((int64_t)d->base_lba + lba) * (int64_t)d->sector_stride + (int64_t)d->data_offset;
    if (OGB_FSEEK64(d->f, off, SEEK_SET) != 0) return -1;
    return fread(out, 1, 2048, d->f) == 2048 ? 0 : -1;
}

static int parse_cue_sheet(const char *cue_path, char *bin_out, size_t bin_sz,
                           iso_disc_t *disc) {
    FILE *f = fopen(cue_path, "r");
    if (!f) return -1;
    char cue_dir[1024];
    path_dirname(cue_path, cue_dir, sizeof cue_dir);

    char line[1024];
    char current_file[1024] = "";
    int reading_data = 0;
    uint32_t first_sector = 0;
    uint32_t stride = 2352, doff = 16;
    int has_audio = 0, got_data_mode = 0;

    while (fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (OGB_STRNCASECMP(p, "FILE ", 5) == 0) {
            reading_data = 0;
            char *q = p + 5;
            while (*q && isspace((unsigned char)*q)) q++;
            char name[512] = "";
            if (*q == '"') {
                q++;
                char *end = strchr(q, '"');
                if (end) {
                    size_t n = (size_t)(end - q);
                    if (n >= sizeof name) n = sizeof name - 1;
                    memcpy(name, q, n);
                    name[n] = '\0';
                }
            } else {
                size_t n = 0;
                while (q[n] && !isspace((unsigned char)q[n]) && n + 1 < sizeof name) {
                    name[n] = q[n];
                    n++;
                }
                name[n] = '\0';
            }
            if (!name[0]) { fclose(f); return -1; }
            if (!ogb_find_ci(cue_dir, name, current_file, sizeof current_file))
                path_join(current_file, sizeof current_file, cue_dir, name);
        } else if (OGB_STRNCASECMP(p, "TRACK ", 6) == 0) {
            reading_data = 0;
            char mode[32];
            if (sscanf(p + 6, "%*u %31s", mode) != 1) continue;
            if (OGB_STRCASECMP(mode, "AUDIO") == 0) {
                has_audio = 1;
            } else if (!got_data_mode) {
                if (OGB_STRCASECMP(mode, "MODE1/2048") == 0) {
                    stride = 2048; doff = 0;
                } else if (OGB_STRCASECMP(mode, "MODE2/2352") == 0) {
                    stride = 2352; doff = 24;
                } else if (OGB_STRCASECMP(mode, "MODE1/2352") != 0) {
                    continue;
                }
                if (!current_file[0] || strlen(current_file) >= bin_sz) {
                    fclose(f);
                    return -1;
                }
                strcpy(bin_out, current_file);
                got_data_mode = reading_data = 1;
            }
        } else if (reading_data && OGB_STRNCASECMP(p, "INDEX ", 6) == 0) {
            /* INDEX is relative to this FILE. PREGAP does not consume bytes. */
            unsigned index, mm, ss, ff;
            if (sscanf(p + 6, "%u %u:%u:%u", &index, &mm, &ss, &ff) != 4 ||
                mm > 999 || ss >= 60 || ff >= 75) {
                fclose(f);
                return -1;
            }
            if (index == 1) {
                first_sector = (mm * 60 + ss) * 75 + ff;
                reading_data = 0;
            }
        }
    }
    fclose(f);
    if (!got_data_mode) return -1;
    disc->sector_stride = stride;
    disc->data_offset = doff;
    disc->base_lba = first_sector;
    disc->has_audio_tracks = has_audio;
    return 0;
}

static int iso_open(iso_disc_t *d, const char *image_path, char *out_cue, size_t out_cue_sz,
                    char *err_buf, size_t err_sz) {
    memset(d, 0, sizeof *d);
    char bin_path[1024];
    snprintf(bin_path, sizeof bin_path, "%s", image_path);

    if (ends_with_ci(image_path, ".cue")) {
        if (parse_cue_sheet(image_path, bin_path, sizeof bin_path, d) != 0) {
            set_err(err_buf, err_sz, "Failed to parse CUE sheet or locate referenced BIN file");
            return -1;
        }
        if (out_cue && out_cue_sz > 0 && d->has_audio_tracks) {
            snprintf(out_cue, out_cue_sz, "%s", image_path);
        }
    } else if (ends_with_ci(image_path, ".bin")) {
        /* Check for sibling .cue sheet with same basename */
        char sib_cue[1024];
        snprintf(sib_cue, sizeof sib_cue, "%.1019s", image_path);
        size_t len = strlen(sib_cue);
        if (len >= 4) strcpy(sib_cue + len - 4, ".cue");
        if (is_file_path(sib_cue)) {
            char referenced[1024];
            iso_disc_t layout = {0};
            if (parse_cue_sheet(sib_cue, referenced, sizeof referenced, &layout) == 0 &&
                same_file_path(image_path, referenced) == 1) {
                *d = layout;
                if (out_cue && out_cue_sz > 0 && d->has_audio_tracks)
                    snprintf(out_cue, out_cue_sz, "%s", sib_cue);
            }
        }
    }

    d->f = fopen(bin_path, "rb");
    if (!d->f) {
        set_err(err_buf, err_sz, "Unable to open disc image file");
        return -1;
    }

    /* Auto-detect sector layout (2048 ISO, 2352 Mode 1, 2352 Mode 2 XA Form 1) */
    static const struct { uint32_t stride, off; } probes[3] = {
        { 2048, 0 },
        { 2352, 16 },
        { 2352, 24 },
    };
    int matched = 0;
    uint8_t sec[2048];
    if (d->sector_stride > 0 && iso_read_sector(d, 16, sec) == 0 &&
        sec[0] == 1 && memcmp(sec + 1, "CD001", 5) == 0) {
        matched = 1;
    } else {
        for (int i = 0; i < 3; i++) {
            d->sector_stride = probes[i].stride;
            d->data_offset = probes[i].off;
            if (iso_read_sector(d, 16, sec) == 0 &&
                sec[0] == 1 && memcmp(sec + 1, "CD001", 5) == 0) {
                matched = 1;
                break;
            }
        }
    }
    if (!matched) {
        fclose(d->f);
        d->f = NULL;
        set_err(err_buf, err_sz, "Not a valid ISO9660/BIN disc image (CD001 PVD not found at LBA 16)");
        return -1;
    }

    /* Scan Volume Descriptors starting at LBA 16: prefer Joliet SVD over PVD */
    int has_pvd = 0;
    for (uint32_t lba = 16; lba < 48; lba++) {
        if (iso_read_sector(d, lba, sec) != 0) break;
        if (memcmp(sec + 1, "CD001", 5) != 0) break;
        uint8_t type = sec[0];
        if (type == 0xFFu) break;
        if (type == 1 && !has_pvd) {
            has_pvd = 1;
            d->root_lba  = rd32le(sec + 156 + 2);
            d->root_size = rd32le(sec + 156 + 10);
            memcpy(d->volume_id, sec + 40, 32);
            d->volume_id[32] = '\0';
            for (int k = 31; k >= 0 && d->volume_id[k] == ' '; k--) d->volume_id[k] = '\0';
        } else if (type == 2) {
            /* Joliet escape sequences at offset 88: %/@, %/C, %/E */
            if (sec[88] == 0x25 && sec[89] == 0x2F &&
                (sec[90] == 0x40 || sec[90] == 0x43 || sec[90] == 0x45)) {
                d->joliet    = 1;
                d->root_lba  = rd32le(sec + 156 + 2);
                d->root_size = rd32le(sec + 156 + 10);
            }
        }
    }
    if (!has_pvd || d->root_lba == 0) {
        fclose(d->f);
        d->f = NULL;
        set_err(err_buf, err_sz, "ISO9660 Primary Volume Descriptor missing root directory");
        return -1;
    }
    return 0;
}

static void decode_iso_name(const uint8_t *id, uint8_t id_len, int joliet,
                            char *out, size_t out_sz) {
    size_t o = 0;
    if (joliet) {
        for (uint8_t i = 0; i + 1 < id_len && o + 4 < out_sz; i += 2) {
            uint16_t ch = ((uint16_t)id[i] << 8) | id[i + 1];
            if (ch == 0) break;
            if (ch < 0x80u) {
                out[o++] = (char)ch;
            } else if (ch < 0x800u) {
                out[o++] = (char)(0xC0u | (ch >> 6));
                out[o++] = (char)(0x80u | (ch & 0x3Fu));
            } else {
                out[o++] = (char)(0xE0u | (ch >> 12));
                out[o++] = (char)(0x80u | ((ch >> 6) & 0x3Fu));
                out[o++] = (char)(0x80u | (ch & 0x3Fu));
            }
        }
    } else {
        for (uint8_t i = 0; i < id_len && o + 1 < out_sz; i++) {
            out[o++] = (char)id[i];
        }
    }
    out[o] = '\0';
    /* Strip ISO9660 ";1" version suffix and trailing '.' on extensionless names */
    char *semi = strchr(out, ';');
    if (semi) *semi = '\0';
    size_t n = strlen(out);
    if (n > 1 && out[n - 1] == '.') out[n - 1] = '\0';
}

typedef struct {
    char rel[1024];
    uint32_t lba;
    uint32_t size;
    int is_dir;
} iso_entry_t;

typedef struct {
    iso_entry_t *items;
    size_t count;
    size_t cap;
} iso_list_t;

static int iso_list_push(iso_list_t *list, const char *rel, uint32_t lba, uint32_t size, int is_dir) {
    if (list->count >= list->cap) {
        size_t nc = list->cap ? list->cap * 2 : 256;
        iso_entry_t *ni = (iso_entry_t *)realloc(list->items, nc * sizeof *ni);
        if (!ni) return -1;
        list->items = ni;
        list->cap = nc;
    }
    iso_entry_t *e = &list->items[list->count++];
    snprintf(e->rel, sizeof e->rel, "%s", rel);
    e->lba = lba;
    e->size = size;
    e->is_dir = is_dir;
    return 0;
}

static int iso_walk_dir(const iso_disc_t *d, uint32_t dir_lba, uint32_t dir_size,
                        const char *prefix, iso_list_t *out, int depth) {
    if (!dir_size) return 0;
    if (depth > 16 || dir_size > 16 * 1024 * 1024) return -1;
    uint32_t nsec = (dir_size + 2047u) / 2048u;
    uint8_t *buf = (uint8_t *)malloc((size_t)nsec * 2048u);
    if (!buf) return -1;
    for (uint32_t s = 0; s < nsec; s++) {
        if (iso_read_sector(d, dir_lba + s, buf + (size_t)s * 2048u) != 0) {
            free(buf);
            return -1;
        }
    }

    size_t pos = 0;
    while (pos < dir_size) {
        uint8_t rlen = buf[pos];
        if (rlen == 0) {
            /* Advance to next 2048-byte sector boundary */
            pos = ((pos / 2048u) + 1u) * 2048u;
            continue;
        }
        if (pos + rlen > dir_size || rlen < 34) { free(buf); return -1; }
        const uint8_t *rec = buf + pos;
        uint32_t elba  = rd32le(rec + 2);
        uint32_t esize = rd32le(rec + 10);
        uint8_t flags  = rec[25];
        uint8_t id_len = rec[32];
        const uint8_t *id = rec + 33;
        pos += rlen;

        if (id_len == 1 && (id[0] == 0x00 || id[0] == 0x01)) continue; /* '.' and '..' */
        if (33u + id_len > rlen) { free(buf); return -1; }

        char name[256];
        decode_iso_name(id, id_len, d->joliet, name, sizeof name);
        if (!name[0]) continue;

        char child[1024];
        int len = snprintf(child, sizeof child, "%s%s%s", prefix, *prefix ? "/" : "", name);
        if (len < 0 || (size_t)len >= sizeof child) { free(buf); return -1; }

        int rc = (flags & 0x02u)
               ? iso_walk_dir(d, elba, esize, child, out, depth + 1)
               : iso_list_push(out, child, elba, esize, 0);
        if (rc != 0) { free(buf); return -1; }
    }
    free(buf);
    return 0;
}

static int iso_extract_entry(const iso_disc_t *d, const iso_entry_t *e, const char *dest_path) {
    char parent[1200];
    path_dirname(dest_path, parent, sizeof parent);
    if (ogb_mkdir_p(parent) != 0) return -1;

    char temp[1300];
    FILE *out = ogb_start_output(dest_path, temp, sizeof temp);
    if (!out) return -1;
    uint32_t rem = e->size;
    uint32_t lba = e->lba;
    uint8_t sec[2048];
    while (rem > 0) {
        uint32_t take = rem > 2048u ? 2048u : rem;
        if (iso_read_sector(d, lba++, sec) != 0 || fwrite(sec, 1, take, out) != take)
            return ogb_finish_output(out, temp, dest_path, 1);
        rem -= take;
    }
    return ogb_finish_output(out, temp, dest_path, 0);
}

/* Decide whether an ISO file is a relevant game asset vs InstallShield CAB vs installer junk. */
static const char *base_name(const char *rel) {
    const char *base = strrchr(rel, '/');
    return base ? base + 1 : rel;
}

/* The number in data12.cab or data12.hdr, or 0 for any other name. */
static int cabinet_number(const char *rel, int *is_header) {
    const char *base = base_name(rel);
    if (OGB_STRNCASECMP(base, "data", 4) != 0 || !isdigit((unsigned char)base[4])) return 0;
    char *end;
    long n = strtol(base + 4, &end, 10);
    *is_header = OGB_STRCASECMP(end, ".hdr") == 0;
    if (!*is_header && OGB_STRCASECMP(end, ".cab") != 0) return 0;
    return n <= OGB_CAB_MAX_PARTS ? (int)n : 0;
}

static int is_game_asset_rel(const char *clean) {
    /* Extract all standard SWGB / Clone Campaigns directories & root game files. */
    static const char *const dirs[] = {
        "Data/", "Sound/", "Campaign/", "Scenario/", "Random/",
        "AI/", "Taunt/", "History/", "MUSIC/", "Extras/", "SaveGame/", "avi/",
    };
    for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
        if (OGB_STRNCASECMP(clean, dirs[i], strlen(dirs[i])) == 0) return 1;
    }
    if (ends_with_ci(clean, ".dat") || ends_with_ci(clean, ".drs") ||
        ends_with_ci(clean, ".dll") || ends_with_ci(clean, ".exe") ||
        ends_with_ci(clean, ".cpx") || ends_with_ci(clean, ".scx") ||
        ends_with_ci(clean, ".ogg") || ends_with_ci(clean, ".mp3") ||
        ends_with_ci(clean, ".wav") || ends_with_ci(clean, ".slp") ||
        ends_with_ci(clean, ".rms") || ends_with_ci(clean, ".per") ||
        ends_with_ci(clean, ".ai")  || ends_with_ci(clean, ".sdb")) {
        /* Skip obvious Windows autorun/DirectX redistributable installers */
        if (OGB_STRNCASECMP(clean, "DirectX/", 8) == 0 ||
            OGB_STRNCASECMP(clean, "Setup/", 6) == 0 ||
            OGB_STRNCASECMP(clean, "Install/", 8) == 0 ||
            OGB_STRCASECMP(clean, "setup.exe") == 0 ||
            OGB_STRCASECMP(clean, "autorun.exe") == 0) {
            return 0;
        }
        return 1;
    }
    return 0;
}

/* InstallShield sets copied off the discs, each to a staging folder of its
 * own. Only what we put there is removed afterwards. */
enum { MAX_SETS = 16 };

typedef struct {
    char dir[1024];
    char first[1024];         /* its data1.cab on the disc it began on */
    int disc;
    uint64_t staged[2];       /* which data*.cab and data*.hdr are there, a bit each */
} cab_set_t;

typedef struct {
    cab_set_t set[MAX_SETS];
    int count;
    int orphan;               /* a later cabinet that came without its set's first */
} staging_t;

static int same_folder(const char *a, const char *b) {
    size_t n = (size_t)(base_name(a) - a);
    return n == (size_t)(base_name(b) - b) && OGB_STRNCASECMP(a, b, n) == 0;
}

/* The set a cabinet belongs to is the newest one that began in its folder.
 * On a later disc the folder can differ; then it goes on with the last set. */
static cab_set_t *find_set(staging_t *st, const char *rel, int disc) {
    for (int i = st->count - 1; i >= 0; i--)
        if (same_folder(rel, st->set[i].first)) return &st->set[i];
    for (int i = st->count - 1; i >= 0; i--)
        if (st->set[i].disc < disc) return &st->set[i];
    return NULL;
}

static int begin_set(staging_t *st, const char *first, int disc, const char *dest_dir) {
    char base[1200];
    if (st->count == MAX_SETS || strlen(first) >= sizeof st->set[0].first) return -1;
    cab_set_t *set = &st->set[st->count];
    path_join(base, sizeof base, dest_dir, ".ogb_cab_tmp");
    if (reserve_dir(base, set->dir, sizeof set->dir) != 0) return -1;
    strcpy(set->first, first);
    set->disc = disc;
    st->count++;
    return 0;
}

static void staged_path(const cab_set_t *set, int number, int is_header, char *out, size_t out_sz) {
    char name[32];
    snprintf(name, sizeof name, "data%d%s", number, is_header ? ".hdr" : ".cab");
    path_join(out, out_sz, set->dir, name);
}

static void clear_staging(const staging_t *st) {
    for (int i = 0; i < st->count; i++) {
        for (int bit = 0; bit < 2 * OGB_CAB_MAX_PARTS; bit++) {
            char path[1200];
            if (!(st->set[i].staged[bit & 1] >> (bit >> 1) & 1)) continue;
            staged_path(&st->set[i], (bit >> 1) + 1, bit & 1, path, sizeof path);
            remove(path);
        }
        rmdir(st->set[i].dir);
    }
}

/* Copy one disc's loose game files to dest_dir and its cabinets to staging. */
static int import_disc(const iso_disc_t *disc, const iso_list_t *list, int number,
                       const char *dest_dir, staging_t *st,
                       ogb_progress_fn cb, void *ud, char *err_buf, size_t err_sz) {
    int copied = 0;
    for (size_t i = 0; i < list->count; i++) {
        if (OGB_STRCASECMP(base_name(list->items[i].rel), "data1.cab") == 0 &&
            begin_set(st, list->items[i].rel, number, dest_dir) != 0) {
            set_err(err_buf, err_sz, "Unable to reserve a CAB staging folder");
            return -1;
        }
    }
    for (size_t i = 0; i < list->count; i++) {
        const iso_entry_t *e = &list->items[i];
        if (cb) cb((int)i + 1, (int)list->count, e->rel, ud);

        char dst[1200];
        int is_header = 0, part = cabinet_number(e->rel, &is_header);
        if (part) {
            cab_set_t *set = find_set(st, e->rel, number);
            if (!set) {
                st->orphan = part;
                continue;
            }
            staged_path(set, part, is_header, dst, sizeof dst);
            set->staged[is_header] |= 1ull << (part - 1);
        } else {
            char clean[1024];
            if (sanitize_rel_path(e->rel, clean, sizeof clean) != 0) {
                set_err(err_buf, err_sz, "Invalid disc entry path");
                return -1;
            }
            if (!is_game_asset_rel(clean)) continue;
            if (strlen(dest_dir) + strlen(clean) + 2 > sizeof dst) {
                set_err(err_buf, err_sz, "Disc output path too long");
                return -1;
            }
            path_join(dst, sizeof dst, dest_dir, clean);
            copied++;
        }
        if (iso_extract_entry(disc, e, dst) != 0) {
            if (err_buf && err_sz) snprintf(err_buf, err_sz, "Cannot extract %.180s", e->rel);
            return -1;
        }
    }
    return copied;
}

int ogb_import_discs(const char *const *images, int count, const char *dest_dir,
                     char *out_cue, size_t out_cue_sz,
                     ogb_progress_fn cb, void *ud,
                     char *err_buf, size_t err_sz) {
    if (count < 1 || !dest_dir || !*dest_dir) {
        set_err(err_buf, err_sz, "Missing disc image or destination directory");
        return -1;
    }
    if (ogb_mkdir_p(dest_dir) != 0) {
        set_err(err_buf, err_sz, "Unable to create destination directory");
        return -1;
    }

    staging_t *st = (staging_t *)calloc(1, sizeof *st);
    if (!st) { set_err(err_buf, err_sz, "Out of memory"); return -1; }
    int result = 0, has_audio = 0;
    for (int i = 0; i < count && result >= 0; i++) {
        iso_disc_t disc;
        iso_list_t list;
        char cue[1024] = "";
        memset(&list, 0, sizeof list);
        if (!images[i] || !*images[i]) {
            set_err(err_buf, err_sz, "Missing disc image or destination directory");
            result = -1;
            break;
        }
        if (iso_open(&disc, images[i], cue, sizeof cue, err_buf, err_sz) != 0) {
            result = -1;
            break;
        }
        int n = -1;
        if (iso_walk_dir(&disc, disc.root_lba, disc.root_size, "", &list, 0) != 0)
            set_err(err_buf, err_sz, "Failed reading ISO9660 directory tree");
        else
            n = import_disc(&disc, &list, i, dest_dir, st, cb, ud, err_buf, err_sz);
        /* The first disc with music is the one the game plays from. */
        if (cue[0] && !has_audio && out_cue && out_cue_sz > 0) snprintf(out_cue, out_cue_sz, "%s", cue);
        has_audio |= disc.has_audio_tracks;
        fclose(disc.f);
        free(list.items);
        result = n < 0 ? n : result + n;
    }

    for (int i = 0; i < st->count && result >= 0; i++) {
        char header[1200];
        staged_path(&st->set[i], 1, st->set[i].staged[1] & 1, header, sizeof header);
        int n = ogb_extract_installshield(header, dest_dir, cb, ud, err_buf, err_sz);
        if (n == 0) {
            set_err(err_buf, err_sz, "InstallShield archive contained no usable files");
            n = -1;
        }
        result = n < 0 ? n : result + n;
    }
    clear_staging(st);
    if (result == 0 && !has_audio) {
        if (!st->orphan)
            set_err(err_buf, err_sz, "No Galactic Battlegrounds game assets or CAB archives found on disc");
        else if (err_buf && err_sz)
            snprintf(err_buf, err_sz, "This disc only has a later part of the installer (data%d.cab). "
                     "Import it together with the first disc", st->orphan);
        result = -1;
    }
    free(st);
    return result;
}

/* ============================================================================
 * Recursive Retail / Optical Folder Import
 * ============================================================================ */

/* Resolve symlinks and junctions before comparing whole directory components. */
static int canonical_dir(const char *path, char *out, size_t cap) {
#ifdef _WIN32
    HANDLE h = open_for_identity(path);
    if (h == INVALID_HANDLE_VALUE) return -1;
    DWORD n = GetFinalPathNameByHandleA(h, out, (DWORD)cap, 0);
    CloseHandle(h);
    return n && n < cap ? 0 : -1;
#else
    char *resolved = realpath(path, NULL);
    if (!resolved) return -1;
    size_t n = strlen(resolved);
    if (n < cap) memcpy(out, resolved, n + 1);
    free(resolved);
    return n < cap ? 0 : -1;
#endif
}

static int at_or_below(const char *path, const char *root) {
    size_t n = strlen(root);
#ifdef _WIN32
    const char sep = '\\';
    if (OGB_STRNCASECMP(path, root, n) != 0) return 0;
#else
    const char sep = '/';
    if (strncmp(path, root, n) != 0) return 0;
#endif
    return path[n] == '\0' || path[n] == sep || (n && root[n - 1] == sep);
}

/* Check the nearest existing ancestor before creating a new destination.
 * Recheck its final location after mkdir in case the path contained "..". */
static int prepare_folder_destination(const char *src, const char *dst,
                                      char *err_buf, size_t err_sz) {
    char source[4096], target[4096], probe[1024];
    if (strlen(dst) >= sizeof probe || canonical_dir(src, source, sizeof source) != 0)
        goto fail;
    snprintf(probe, sizeof probe, "%s", dst);
    struct stat st;
    int missing = 0;
    while (stat(probe, &st) != 0) {
        if (errno != ENOENT) goto fail;
        char parent[1024];
        path_dirname(probe, parent, sizeof parent);
        if (!parent[0]) strcpy(parent, "/");
#ifdef _WIN32
        if (strlen(parent) == 2 && parent[1] == ':') strcat(parent, "\\");
#endif
        if (!strcmp(parent, probe)) goto fail;
        strcpy(probe, parent);
        missing = 1;
    }
    if (!S_ISDIR(st.st_mode) || canonical_dir(probe, target, sizeof target) != 0)
        goto fail;
    if (at_or_below(target, source)) goto overlap;
    if (missing) {
        if (ogb_mkdir_p(dst) != 0 || canonical_dir(dst, target, sizeof target) != 0)
            goto fail;
    }
    if (at_or_below(target, source) || at_or_below(source, target)) goto overlap;
    int same = same_file_path(src, dst);
    if (same < 0) goto fail;
    if (same) goto overlap;
    return 0;

overlap:
    set_err(err_buf, err_sz, "Source and destination folders overlap; select a separate destination");
    return -1;
fail:
    set_err(err_buf, err_sz, "Unable to resolve source or create destination folder");
    return -1;
}

static int copy_tree_recursive(const char *src_root, const char *rel, const char *dest_root,
                               int *count, ogb_progress_fn cb, void *ud, int depth,
                               char *err, size_t err_sz) {
    if (depth > 16) return -1;
    char cur[1200];
    if (strlen(src_root) + strlen(rel) + 2 > sizeof cur) return -1;
    if (rel && *rel) path_join(cur, sizeof cur, src_root, rel);
    else snprintf(cur, sizeof cur, "%s", src_root);

    DIR *d = opendir(cur);
    if (!d) return -1;
    int rc = -1;
    for (;;) {
        errno = 0;
        struct dirent *de = readdir(d);
        if (!de) {
            if (errno == 0) rc = 0;
#ifdef _WIN32
            /* MinGW's _findnext can leave ENOENT at end of enumeration. */
            if (errno == ENOENT) rc = 0;
#endif
            break;
        }
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char child_rel[1024];
        int n = snprintf(child_rel, sizeof child_rel, "%s%s%s", rel, *rel ? "/" : "", de->d_name);
        if (n < 0 || (size_t)n >= sizeof child_rel) break;

        char child_src[1200];
        if (strlen(src_root) + strlen(child_rel) + 2 > sizeof child_src) break;
        path_join(child_src, sizeof child_src, src_root, child_rel);
        struct stat st;
        if (stat(child_src, &st) != 0) break;
        if (S_ISDIR(st.st_mode)) {
            if (copy_tree_recursive(src_root, child_rel, dest_root, count, cb, ud, depth + 1, err, err_sz) != 0)
                break;
        } else if (S_ISREG(st.st_mode)) {
            char clean[1024];
            if (sanitize_rel_path(child_rel, clean, sizeof clean) != 0) break;
            if (!is_game_asset_rel(clean)) continue;
            char dst[1200];
            if (strlen(dest_root) + strlen(clean) + 2 > sizeof dst) break;
            path_join(dst, sizeof dst, dest_root, clean);
            if (cb) cb(*count + 1, 0, clean, ud);
            if (copy_file_path(child_src, dst) != 0) {
                if (err && err_sz) snprintf(err, err_sz, "Failed to copy %.180s", clean);
                break;
            }
            (*count)++;
        }
    }
    if (closedir(d) != 0) rc = -1;
    return rc;
}

int ogb_import_folder(const char *src_dir, const char *dest_dir,
                      ogb_progress_fn cb, void *ud,
                      char *err_buf, size_t err_sz) {
    if (!src_dir || !*src_dir || strlen(src_dir) >= 1024 || !is_dir_path(src_dir)) {
        set_err(err_buf, err_sz, "Source folder does not exist");
        return -1;
    }
    if (!dest_dir || !*dest_dir) {
        set_err(err_buf, err_sz, "Missing destination folder");
        return -1;
    }

    ogb_asset_report_t rep;
    ogb_inspect_dir(src_dir, NULL, &rep);
    if (prepare_folder_destination(rep.resolved_dir, dest_dir, err_buf, err_sz) != 0)
        return -1;
    int copied = 0;

    if (rep.has_base_data || rep.has_cc_data || rep.base_exe.status != OGB_EXE_MISSING) {
        char reason[224] = "";
        if (copy_tree_recursive(rep.resolved_dir, "", dest_dir, &copied, cb, ud, 0, reason, sizeof reason) != 0) {
            set_err(err_buf, err_sz, reason[0] ? reason : "Failed to copy assets: check paths and permissions");
            return -1;
        }
    }

    /* Also extract InstallShield CAB if present in src_dir */
    char hdr[1024] = "";
    if (find_cab_header(src_dir, hdr, sizeof hdr) || find_cab_header(rep.resolved_dir, hdr, sizeof hdr)) {
        char cab_err[256] = "";
        int n = ogb_extract_installshield(hdr, dest_dir, cb, ud, cab_err, sizeof cab_err);
        if (n <= 0) {
            set_err(err_buf, err_sz, cab_err[0] ? cab_err : "InstallShield archive contained no usable files");
            return n < 0 ? n : -1;
        }
        copied += n;
    }

    if (copied == 0) {
        set_err(err_buf, err_sz, "No Galactic Battlegrounds game assets found in selected folder");
        return -1;
    }
    return copied;
}
