/*
 * ogb_config.h - Portable user configuration and data directory helpers for
 * OpenGalacticBattlegrounds (used by both ogb-launcher and swgb_host).
 */
#ifndef OGB_CONFIG_H
#define OGB_CONFIG_H

#include <stddef.h>
#include <stdio.h>

typedef struct {
    char game_dir[1024];     /* Staged or retail Game/ directory */
    char base_exe[1024];     /* Optional explicit unwrapped Battlegrounds.exe */
    char cc_exe[1024];       /* Optional explicit unwrapped battlegrounds_x1.exe */
    char cd_cue[1024];       /* Optional BIN/CUE path for Red Book CD-Audio */
    char pcrecomp_dir[1024]; /* Path to CodaLilitari/pcrecomp (pef-tools) */
    char repo_dir[1024];     /* Path to OpenGalacticBattlegrounds repo/tools */
    char base_bin[1024];     /* Optional explicit path to built swgb[.exe] */
    char cc_bin[1024];       /* Optional explicit path to built swgb_cc[.exe] */
    char dplay_host[256];    /* Optional LAN/Direct-IP host for multiplayer */
    int  dplay_port;         /* DirectPlay TCP/UDP port (default 47700) */
    int  fullscreen;         /* 0 = windowed, 1 = fullscreen */
    int  last_variant;       /* 0 = base game, 1 = Clone Campaigns */
} ogb_config_t;

/* Initialize config struct with clean defaults. */
void ogb_config_defaults(ogb_config_t *cfg);

/* Resolve user config file path (honors OGB_CONFIG env override). */
int ogb_config_path(char *out, size_t out_sz);

/* Resolve default writable data dir for extracted ISO / staged retail assets. */
int ogb_default_data_dir(char *out, size_t out_sz);

/* Load config from default path (or explicit path if non-NULL). Missing file
 * leaves defaults intact and returns 0; I/O error returns -1. */
int ogb_config_load(ogb_config_t *cfg, const char *path_override);

/* Save config (creates parent directories as needed). Returns 0 on success,
 * -1 on error. The launcher saves absolute paths so profiles can be reused
 * from other working directories. */
int ogb_config_save(const ogb_config_t *cfg, const char *path_override);
int ogb_config_save_absolute(const ogb_config_t *cfg, const char *path_override);

/* Make a path absolute relative to the current working directory, even for
 * a future output file. Does not resolve symlinks. Returns 0 or -1 on error. */
int ogb_abspath(const char *path, char *out, size_t out_sz);

/* Open a fresh sibling file, then replace dst only after a successful close.
 * Call finish exactly once after a successful start, even on write errors. */
FILE *ogb_start_output(const char *dst, char *temp, size_t temp_sz);
int ogb_finish_output(FILE *f, const char *temp, const char *dst, int failed);

/* Create directory and any missing parents (like mkdir -p). Returns 0 on ok. */
int ogb_mkdir_p(const char *path);

/* Directory containing the current running executable. Returns 0 on ok. */
int ogb_self_dir(char *out, size_t out_sz);

#endif /* OGB_CONFIG_H */
