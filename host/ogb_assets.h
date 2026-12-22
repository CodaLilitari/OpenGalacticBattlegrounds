/*
 * ogb_assets.h - Retail install folder, ISO9660/Joliet, BIN/CUE, and
 * InstallShield CAB inspector and importer for OpenGalacticBattlegrounds.
 *
 * Clean-room, zero external dependencies (uses host/ogb_inflate.c).
 */
#ifndef OGB_ASSETS_H
#define OGB_ASSETS_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    OGB_EXE_MISSING = 0,
    OGB_EXE_READY_V11 = 1,     /* Unwrapped PC v1.1 exe matching known timestamp */
    OGB_EXE_STEAMSTUB = 2,     /* Wrapped in SteamStub (.bind section present) */
    OGB_EXE_OTHER_VERSION = 3, /* Unwrapped PE, different timestamp (e.g. retail v1.0) */
    OGB_EXE_INVALID = 4        /* Not a valid 32-bit PE executable */
} ogb_exe_status_t;

typedef struct {
    ogb_exe_status_t status;
    uint32_t timestamp;
    uint32_t size;
    int has_bind_section;
    char path[1024];
    char note[256];
} ogb_exe_info_t;

typedef struct {
    char resolved_dir[1024];   /* Resolved Game/ root directory */
    int dir_exists;
    int has_base_data;         /* Data/GENIE.DAT + language.dll */
    int has_cc_data;           /* Data/genie_x1.dat + language_x1.dll */
    int has_sound;             /* Sound/ directory present */
    int has_music_ogg;         /* MUSIC/Track*.ogg present */
    int has_cd_cue;            /* Red Book CD-Audio .cue present/configured */
    int has_installshield_cab; /* Unextracted data1.hdr/data1.cab found */
    char music_note[256];
    ogb_exe_info_t base_exe;
    ogb_exe_info_t cc_exe;
} ogb_asset_report_t;

typedef void (*ogb_progress_fn)(int done, int total, const char *msg, void *ud);

/* Inspect a single PC executable (PE32 header, timestamp, SteamStub .bind).
 * `expected_variant`: 0 = base (Battlegrounds.exe), 1 = CC (battlegrounds_x1.exe). */
void ogb_inspect_exe(const char *path, int expected_variant, ogb_exe_info_t *out);

/* Inspect a retail / Steam / GOG install directory (auto-descends into Game/
 * if needed). `optional_cue` may be NULL or a configured BIN/CUE path. */
void ogb_inspect_dir(const char *dir, const char *optional_cue, ogb_asset_report_t *out);

/* Locate a file or subdirectory case-insensitively under `root` (e.g.
 * "Data/GENIE.DAT"). Returns 1 and writes host path to `out` if found. */
int ogb_find_ci(const char *root, const char *rel_path, char *out, size_t out_sz);

/* Auto-detect common Steam / GOG / Retail installation directories on the host.
 * Returns 1 and writes resolved directory to `out` if a valid install is found. */
int ogb_autodetect_install(char *out, size_t out_sz);

/* Reserve a fresh user-data destination without reusing an existing install. */
int ogb_new_import_dir(char *out, size_t out_sz);

/* Returned by the imports below when an InstallShield set goes on in a
 * cabinet that was not given, which is how sets span discs. Nothing from the
 * set has been written. Import again with the next disc as well. */
#define OGB_NEED_DISC (-2)
#define OGB_MAX_DISCS 8

/* Copy or stage game assets from an existing folder (e.g. optical drive or
 * retail install) into `dest_dir`. If the folder holds an InstallShield set
 * (data1.hdr and its data*.cab files), unpacks that too. Returns number of
 * files written (>= 0), or negative on error (details in `err_buf`). */
int ogb_import_folder(const char *src_dir, const char *dest_dir,
                      ogb_progress_fn cb, void *ud,
                      char *err_buf, size_t err_sz);

/* Import game assets from retail `.iso`, raw `.bin`, or `.cue` disc images
 * into `dest_dir`: one disc, or all the discs of a set in order. Reads
 * ISO9660 + Joliet (2048-byte ISO, 2352-byte Mode 1 and Mode 2/XA Form 1
 * BIN/CUE) and unpacks the InstallShield sets on them. If a `.cue` lists Red
 * Book CD-Audio tracks, writes the first such path to `out_cue` (when
 * non-NULL). Returns extracted file count (>= 0), or negative on error. */
int ogb_import_discs(const char *const *images, int count, const char *dest_dir,
                     char *out_cue, size_t out_cue_sz,
                     ogb_progress_fn cb, void *ud,
                     char *err_buf, size_t err_sz);

/* Unpack an InstallShield set (`hdr_path` + sibling `data*.cab`) directly
 * into `dest_dir`. Exposed for direct testing and CLI tools. */
int ogb_extract_installshield(const char *hdr_path, const char *dest_dir,
                              ogb_progress_fn cb, void *ud,
                              char *err_buf, size_t err_sz);

/* Human-readable one-line status label for an executable status enum. */
const char *ogb_exe_status_str(ogb_exe_status_t st);

#endif /* OGB_ASSETS_H */
