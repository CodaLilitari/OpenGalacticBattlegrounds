/*
 * ogb_assets.c - Clean-room retail folder, ISO9660/Joliet, BIN/CUE, and
 * InstallShield v5/v6/v7 CAB asset inspector and importer.
 */
#define _GNU_SOURCE
#include "ogb_assets.h"
#include "ogb_config.h"
#include "ogb_inflate.h"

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
#include <sys/wait.h>
#include <unistd.h>
#define OGB_FSEEK64 fseeko
#define OGB_FTELL64 ftello
#define OGB_STRCASECMP strcasecmp
#define OGB_STRNCASECMP strncasecmp
#endif

#define TS_BASE_V11 0x3C03FD69u
#define TS_CC_V11   0x3CF57142u
#define IS_MAGIC    0x28635349u /* "ISc(" */

static uint16_t rd16le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64le(const uint8_t *p) {
    return (uint64_t)rd32le(p) | ((uint64_t)rd32le(p + 4) << 32);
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

    if (ogb_find_ci(dir, "data1.hdr", tmp, sizeof tmp) ||
        ogb_find_ci(resolved, "data1.hdr", tmp, sizeof tmp) ||
        ogb_find_ci(dir, "Setup/data1.hdr", tmp, sizeof tmp) ||
        ogb_find_ci(dir, "Install/data1.hdr", tmp, sizeof tmp)) {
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

/* ============================================================================
 * InstallShield v5 / v6 / v7+ CAB Extractor (clean-room pure C)
 * ============================================================================ */

static int is_major_version(uint32_t ver) {
    uint32_t top = ver >> 24;
    if (top == 1) {
        int m = (int)((ver >> 12) & 0x0Fu);
        return m ? m : 5;
    }
    if (top == 2 || top == 4) {
        int m = (int)((ver & 0xFFFFu) / 100u);
        return m ? m : 6;
    }
    if ((ver >> 16) == 0x0100u) return 5;
    return 6;
}

static int inflate_is_buffer(const uint8_t *comp, size_t comp_len,
                             uint8_t *out, size_t exp_len, int is_v6_chunked) {
    if (exp_len == 0) return 0;

    /* InstallShield 6+ stores compressed files as {uint16_t chunk_len, raw_deflate[chunk_len]} blocks. */
    if (is_v6_chunked) {
        size_t pos = 0, out_pos = 0;
        int ok = 1;
        while (pos + 2 <= comp_len && out_pos < exp_len) {
            uint16_t clen = rd16le(comp + pos);
            pos += 2;
            if (clen == 0 || pos + clen > comp_len) { ok = 0; break; }
            size_t got = 0;
            if (ogb_inflate_raw(comp + pos, clen, out + out_pos, exp_len - out_pos, &got, NULL) != 0) {
                ok = 0;
                break;
            }
            pos += clen;
            out_pos += got;
        }
        if (ok && out_pos == exp_len) return 0;
    }

    /* Fallback / IS 5: single continuous raw-deflate stream (or zlib stream). */
    size_t got = 0;
    if (ogb_inflate_raw(comp, comp_len, out, exp_len, &got, NULL) == 0 && got == exp_len) return 0;
    if (ogb_inflate_zlib(comp, comp_len, out, exp_len, &got) == 0 && got == exp_len) return 0;
    return -1;
}

static void is_deobfuscate(uint8_t *buf, size_t len) {
    for (size_t i = 0; i < len; i++) {
        uint8_t b = buf[i];
        buf[i] = (uint8_t)(~(((uint8_t)(b << 4)) | ((uint8_t)(b >> 4))));
    }
}

/* Optional fallback to external `unshield` binary if installed on PATH and
 * built-in parser hits an exotic/multi-disc split InstallShield variant. */
static int try_external_unshield(const char *hdr_path, const char *dest_dir) {
#ifdef _WIN32
    (void)hdr_path;
    (void)dest_dir;
    return -1;
#else
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        execlp("unshield", "unshield", "-d", dest_dir, "x", hdr_path, (char *)NULL);
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : -1;
#endif
}

int ogb_extract_installshield(const char *hdr_path, const char *dest_dir,
                              ogb_progress_fn cb, void *ud,
                              char *err_buf, size_t err_sz) {
    FILE *hf = fopen(hdr_path, "rb");
    if (!hf) {
        set_err(err_buf, err_sz, "Unable to open InstallShield header (.hdr/.cab)");
        return -1;
    }
    OGB_FSEEK64(hf, 0, SEEK_END);
    int64_t hlen64 = OGB_FTELL64(hf);
    OGB_FSEEK64(hf, 0, SEEK_SET);
    if (hlen64 < 64 || hlen64 > 64 * 1024 * 1024) {
        fclose(hf);
        set_err(err_buf, err_sz, "InstallShield header size out of bounds");
        return -1;
    }
    size_t hlen = (size_t)hlen64;
    uint8_t *hdr = (uint8_t *)malloc(hlen);
    if (!hdr) { fclose(hf); set_err(err_buf, err_sz, "Out of memory"); return -1; }
    if (fread(hdr, 1, hlen, hf) != hlen) {
        free(hdr); fclose(hf);
        set_err(err_buf, err_sz, "Failed reading InstallShield header");
        return -1;
    }
    fclose(hf);

    if (rd32le(hdr) != IS_MAGIC) {
        free(hdr);
        set_err(err_buf, err_sz, "Not an InstallShield CAB (missing ISc( signature)");
        return -1;
    }

    uint32_t ver = rd32le(hdr + 4);
    int major = is_major_version(ver);
    uint32_t cab_desc_off = rd32le(hdr + 12);
    if (cab_desc_off + 0x38u > hlen) {
        free(hdr);
        set_err(err_buf, err_sz, "Truncated InstallShield CAB descriptor");
        return -1;
    }

    const uint8_t *desc = hdr + cab_desc_off;
    uint32_t ft_rel = rd32le(desc + 0x0C);
    uint32_t dir_count = rd32le(desc + 0x1C);
    uint32_t file_count = rd32le(desc + 0x28);
    uint32_t ft_off2 = rd32le(desc + 0x2C);

    if ((uint64_t)cab_desc_off + ft_rel >= hlen || dir_count > 65536u || file_count > 200000u) {
        free(hdr);
        if (try_external_unshield(hdr_path, dest_dir) == 0) return 1;
        set_err(err_buf, err_sz, "Unsupported InstallShield CAB layout");
        return -1;
    }

    const uint8_t *ft = hdr + cab_desc_off + ft_rel;
    size_t ft_max = hlen - (size_t)(cab_desc_off + ft_rel);

    char base_dir[1024];
    path_dirname(hdr_path, base_dir, sizeof base_dir);

    int extracted = 0;
    int split_errors = 0;
    int failed = 0;
    FILE *cab_files[16];
    memset(cab_files, 0, sizeof cab_files);

    for (uint32_t i = 0; i < file_count; i++) {
        uint16_t flags = 0;
        uint64_t exp_sz = 0, comp_sz = 0, data_off = 0;
        uint32_t name_off = 0, dir_idx = 0;
        uint16_t vol = 1;

        if (major >= 6) {
            size_t ent_off = (size_t)ft_off2 + (size_t)i * 0x57u;
            if (ent_off + 0x57u > ft_max) { failed = 1; break; }
            const uint8_t *e = ft + ent_off;
            flags    = rd16le(e + 0x00);
            exp_sz   = rd64le(e + 0x02);
            comp_sz  = rd64le(e + 0x0A);
            data_off = rd64le(e + 0x12);
            name_off = rd32le(e + 0x3A);
            dir_idx  = rd16le(e + 0x3E);
            vol      = rd16le(e + 0x55);
            if (vol == 0) vol = 1;
        } else {
            size_t ptr_off = (size_t)(dir_count + i) * 4u;
            if (ptr_off + 4u > ft_max) { failed = 1; break; }
            uint32_t ent_off = rd32le(ft + ptr_off);
            if (ent_off + 0x1Eu > ft_max) { failed = 1; break; }
            const uint8_t *e = ft + ent_off;
            name_off = rd32le(e + 0x00);
            dir_idx  = rd32le(e + 0x04);
            flags    = rd16le(e + 0x08);
            exp_sz   = rd32le(e + 0x0A);
            comp_sz  = rd32le(e + 0x0E);
            data_off = rd32le(e + 0x16);
            vol      = 1;
        }

        if (flags & 0x0008u) continue; /* invalid / deleted slot */
        if (name_off == 0 || name_off >= ft_max) { failed = 1; break; }
        const char *fname = (const char *)(ft + name_off);
        if (!*fname) { failed = 1; break; }

        const char *dname = "";
        if (dir_idx < dir_count && (size_t)dir_idx * 4u + 4u <= ft_max) {
            uint32_t doff = rd32le(ft + (size_t)dir_idx * 4u);
            if (doff < ft_max) dname = (const char *)(ft + doff);
        }

        char rel[1024];
        int len = snprintf(rel, sizeof rel, "%s%s%s", dname, *dname ? "/" : "", fname);
        if (len < 0 || (size_t)len >= sizeof rel) { failed = 1; break; }

        if (cb) cb((int)i + 1, (int)file_count, rel, ud);

        if (flags & 0x0001u) {
            /* Split across volumes: mark for external unshield fallback if needed */
            split_errors++;
            continue;
        }
        if (exp_sz > 256ULL * 1024 * 1024 || comp_sz > 256ULL * 1024 * 1024) { failed = 1; break; }

        /* Open data<vol>.cab (or hdr_path itself if single-file IS5 .cab) */
        int vslot = (vol < 16) ? (int)vol : 0;
        if (!cab_files[vslot]) {
            char cab_name[64], cab_path[1024];
            snprintf(cab_name, sizeof cab_name, "data%u.cab", (unsigned)vol);
            if (ogb_find_ci(base_dir, cab_name, cab_path, sizeof cab_path)) {
                cab_files[vslot] = fopen(cab_path, "rb");
            } else if (vol == 1 && ends_with_ci(hdr_path, ".cab")) {
                cab_files[vslot] = fopen(hdr_path, "rb");
            }
        }
        FILE *cf = cab_files[vslot];
        if (!cf) { split_errors++; continue; }

        int compressed = (flags & 0x0004u) != 0;
        size_t rsz = compressed ? (size_t)comp_sz : (size_t)exp_sz;
        uint8_t *raw = (uint8_t *)malloc(rsz > 0 ? rsz : 1);
        if (!raw) { failed = 1; break; }
        if (rsz > 0) {
            if (OGB_FSEEK64(cf, (int64_t)data_off, SEEK_SET) != 0 ||
                fread(raw, 1, rsz, cf) != rsz) {
                free(raw);
                failed = 1;
                break;
            }
        }
        if (flags & 0x0002u) is_deobfuscate(raw, rsz);

        uint8_t *data = raw;
        if (compressed) {
            data = (uint8_t *)malloc(exp_sz ? (size_t)exp_sz : 1);
            if (!data || inflate_is_buffer(raw, rsz, data, (size_t)exp_sz, major >= 6) != 0)
                failed = 1;
            free(raw);
        }
        if (!failed && write_file_bytes(dest_dir, rel, data, (size_t)exp_sz) != 0)
            failed = 1;
        free(data);
        if (failed) break;
        extracted++;
    }

    for (int i = 0; i < 16; i++) {
        if (cab_files[i]) fclose(cab_files[i]);
    }
    free(hdr);

    if (failed) {
        set_err(err_buf, err_sz, "Failed to read, decompress or save an InstallShield file");
        return -1;
    }
    if (split_errors > 0) {
        if (!extracted && try_external_unshield(hdr_path, dest_dir) == 0) return 1;
        set_err(err_buf, err_sz, "InstallShield CAB extraction failed (missing data*.cab volume or split file)");
        return -1;
    }
    return extracted;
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
static int is_installshield_file(const char *rel) {
    const char *base = strrchr(rel, '/');
    base = base ? base + 1 : rel;
    return OGB_STRNCASECMP(base, "data", 4) == 0 &&
           (ends_with_ci(base, ".hdr") || ends_with_ci(base, ".cab"));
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

int ogb_import_iso(const char *image_path, const char *dest_dir,
                   char *out_cue, size_t out_cue_sz,
                   ogb_progress_fn cb, void *ud,
                   char *err_buf, size_t err_sz) {
    if (!image_path || !*image_path || !dest_dir || !*dest_dir) {
        set_err(err_buf, err_sz, "Missing disc image or destination directory");
        return -1;
    }
    if (ogb_mkdir_p(dest_dir) != 0) {
        set_err(err_buf, err_sz, "Unable to create destination directory");
        return -1;
    }

    iso_disc_t disc;
    if (iso_open(&disc, image_path, out_cue, out_cue_sz, err_buf, err_sz) != 0) {
        return -1;
    }

    iso_list_t list;
    memset(&list, 0, sizeof list);
    if (iso_walk_dir(&disc, disc.root_lba, disc.root_size, "", &list, 0) != 0) {
        fclose(disc.f);
        free(list.items);
        set_err(err_buf, err_sz, "Failed reading ISO9660 directory tree");
        return -1;
    }

    int extracted = 0;
    int result = -1;
    char cab_tmp_dir[1024] = "";
    char hdr_staged[1200] = "";
    size_t staged_through = 0;

    /* Pass 1: extract loose game files & stage any InstallShield data*.hdr/cab */
    for (size_t i = 0; i < list.count; i++) {
        const iso_entry_t *e = &list.items[i];
        if (cb) cb((int)i + 1, (int)list.count, e->rel, ud);

        char dst[1200];
        if (is_installshield_file(e->rel)) {
            if (!cab_tmp_dir[0]) {
                char base_dir[1200];
                path_join(base_dir, sizeof base_dir, dest_dir, ".ogb_cab_tmp");
                if (reserve_dir(base_dir, cab_tmp_dir, sizeof cab_tmp_dir) != 0) {
                    cab_tmp_dir[0] = '\0';
                    set_err(err_buf, err_sz, "Unable to reserve a CAB staging folder");
                    goto cleanup;
                }
            }
            const char *base = strrchr(e->rel, '/');
            base = base ? base + 1 : e->rel;
            if (strlen(cab_tmp_dir) + strlen(base) + 2 > sizeof dst) {
                set_err(err_buf, err_sz, "CAB staging path too long");
                goto cleanup;
            }
            path_join(dst, sizeof dst, cab_tmp_dir, base);
            if (OGB_STRCASECMP(base, "data1.hdr") == 0 ||
                (!hdr_staged[0] && OGB_STRCASECMP(base, "data1.cab") == 0))
                snprintf(hdr_staged, sizeof hdr_staged, "%s", dst);
        } else {
            char clean[1024];
            if (sanitize_rel_path(e->rel, clean, sizeof clean) != 0) {
                set_err(err_buf, err_sz, "Invalid disc entry path");
                goto cleanup;
            }
            if (!is_game_asset_rel(clean)) continue;
            if (strlen(dest_dir) + strlen(clean) + 2 > sizeof dst) {
                set_err(err_buf, err_sz, "Disc output path too long");
                goto cleanup;
            }
            path_join(dst, sizeof dst, dest_dir, clean);
        }

        if (iso_extract_entry(&disc, e, dst) != 0) {
            if (err_buf && err_sz) snprintf(err_buf, err_sz, "Cannot extract %.180s", e->rel);
            goto cleanup;
        }
        if (is_installshield_file(e->rel)) staged_through = i + 1;
        else extracted++;
    }

    if (staged_through) {
        if (!hdr_staged[0]) {
            set_err(err_buf, err_sz, "Missing InstallShield header or first volume");
            goto cleanup;
        }
        int n = ogb_extract_installshield(hdr_staged, dest_dir, cb, ud, err_buf, err_sz);
        if (n < 0) goto cleanup;
        if (!n) {
            set_err(err_buf, err_sz, "InstallShield archive contained no usable files");
            goto cleanup;
        }
        extracted += n;
    }

    if (!extracted && !disc.has_audio_tracks) {
        set_err(err_buf, err_sz, "No Galactic Battlegrounds game assets or CAB archives found on disc");
        goto cleanup;
    }
    result = extracted;

cleanup:
    fclose(disc.f);
    /* Clean only entries we actually wrote into our exclusive directory. */
    for (size_t i = 0; i < staged_through; ++i) {
        const char *rel = list.items[i].rel;
        if (!is_installshield_file(rel)) continue;
        const char *base = strrchr(rel, '/');
        char staged[1200];
        path_join(staged, sizeof staged, cab_tmp_dir, base ? base + 1 : rel);
        remove(staged);
    }
    if (cab_tmp_dir[0]) rmdir(cab_tmp_dir);
    free(list.items);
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
    if (ogb_find_ci(src_dir, "data1.hdr", hdr, sizeof hdr) ||
        ogb_find_ci(src_dir, "Setup/data1.hdr", hdr, sizeof hdr) ||
        ogb_find_ci(src_dir, "Install/data1.hdr", hdr, sizeof hdr) ||
        ogb_find_ci(rep.resolved_dir, "data1.hdr", hdr, sizeof hdr)) {
        char cab_err[256] = "";
        int n = ogb_extract_installshield(hdr, dest_dir, cb, ud, cab_err, sizeof cab_err);
        if (n > 0) copied += n;
        else {
            set_err(err_buf, err_sz, cab_err[0] ? cab_err : "InstallShield CAB extraction failed");
            return -1;
        }
    }

    if (copied == 0) {
        set_err(err_buf, err_sz, "No Galactic Battlegrounds game assets found in selected folder");
        return -1;
    }
    return copied;
}
