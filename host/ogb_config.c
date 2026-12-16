/*
 * ogb_config.c - Portable INI config persistence and user directories.
 */
#define _GNU_SOURCE
#include "ogb_config.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define OGB_MKDIR(p) _mkdir(p)
#define OGB_SEP '\\'
#else
#include <limits.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#define OGB_MKDIR(p) mkdir((p), 0755)
#define OGB_SEP '/'
#endif

void ogb_config_defaults(ogb_config_t *cfg) {
    memset(cfg, 0, sizeof *cfg);
    cfg->dplay_port = 47700;
    cfg->fullscreen = 0;
    cfg->last_variant = 0;
}

int ogb_mkdir_p(const char *path) {
    if (!path || !*path) return -1;
    char tmp[1024];
    size_t len = strlen(path);
    if (len >= sizeof tmp) return -1;
    memcpy(tmp, path, len + 1);
    while (len > 1 && (tmp[len - 1] == '/' || tmp[len - 1] == '\\')) {
#ifdef _WIN32
        if (len == 3 && isalpha((unsigned char)tmp[0]) && tmp[1] == ':') break;
#endif
        tmp[--len] = '\0';
    }

    size_t start = 1;
#ifdef _WIN32
    if (len >= 2 && isalpha((unsigned char)tmp[0]) && tmp[1] == ':') {
        start = 3;
    } else if (len >= 2 && (tmp[0] == '/' || tmp[0] == '\\') && (tmp[1] == '/' || tmp[1] == '\\')) {
        /* UNC //server/share: skip server and share */
        start = 2;
        while (tmp[start] && tmp[start] != '/' && tmp[start] != '\\') start++;
        if (tmp[start]) start++;
        while (tmp[start] && tmp[start] != '/' && tmp[start] != '\\') start++;
    }
#endif
    for (size_t i = start; i < len; i++) {
        if (tmp[i] == '/' || tmp[i] == '\\') {
            char saved = tmp[i];
            tmp[i] = '\0';
            if (tmp[0] && OGB_MKDIR(tmp) != 0 && errno != EEXIST) {
                struct stat st;
                if (stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
            }
            tmp[i] = saved;
        }
    }
    if (OGB_MKDIR(tmp) != 0 && errno != EEXIST) {
        struct stat st;
        if (stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
    }
    return 0;
}

int ogb_self_dir(char *out, size_t out_sz) {
    if (!out || out_sz < 4) return -1;
    char buf[1024];
#ifdef _WIN32
    DWORD n = GetModuleFileNameA(NULL, buf, (DWORD)(sizeof buf - 1));
    if (n == 0 || n >= sizeof buf - 1) return -1;
    buf[n] = '\0';
#elif defined(__APPLE__)
    uint32_t sz = (uint32_t)sizeof buf;
    if (_NSGetExecutablePath(buf, &sz) != 0) return -1;
#else
    ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n <= 0) return -1;
    buf[n] = '\0';
#endif
    char *sl = strrchr(buf, '/');
    char *bs = strrchr(buf, '\\');
    if (bs && (!sl || bs > sl)) sl = bs;
    if (!sl) {
        snprintf(out, out_sz, ".");
        return 0;
    }
    *sl = '\0';
    snprintf(out, out_sz, "%s", buf[0] ? buf : "/");
    return 0;
}

int ogb_config_path(char *out, size_t out_sz) {
    const char *env = getenv("OGB_CONFIG");
    if (env && *env) {
        snprintf(out, out_sz, "%s", env);
        return 0;
    }
#ifdef _WIN32
    const char *appdata = getenv("APPDATA");
    if (appdata && *appdata) {
        snprintf(out, out_sz, "%s\\OpenGalacticBattlegrounds\\config.ini", appdata);
        return 0;
    }
    snprintf(out, out_sz, "ogb_config.ini");
    return 0;
#else
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) {
        snprintf(out, out_sz, "%s/OpenGalacticBattlegrounds/config.ini", xdg);
        return 0;
    }
    const char *home = getenv("HOME");
    if (home && *home) {
        snprintf(out, out_sz, "%s/.config/OpenGalacticBattlegrounds/config.ini", home);
        return 0;
    }
    snprintf(out, out_sz, "ogb_config.ini");
    return 0;
#endif
}

int ogb_default_data_dir(char *out, size_t out_sz) {
    const char *env = getenv("OGB_DATA_DIR");
    if (env && *env) {
        snprintf(out, out_sz, "%s", env);
        return 0;
    }
#ifdef _WIN32
    const char *local = getenv("LOCALAPPDATA");
    if (!local || !*local) local = getenv("APPDATA");
    if (local && *local) {
        snprintf(out, out_sz, "%s\\OpenGalacticBattlegrounds\\Game", local);
        return 0;
    }
    snprintf(out, out_sz, "Game");
    return 0;
#else
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && *xdg) {
        snprintf(out, out_sz, "%s/OpenGalacticBattlegrounds/Game", xdg);
        return 0;
    }
    const char *home = getenv("HOME");
    if (home && *home) {
        snprintf(out, out_sz, "%s/.local/share/OpenGalacticBattlegrounds/Game", home);
        return 0;
    }
    snprintf(out, out_sz, "Game");
    return 0;
#endif
}

static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    return s;
}

int ogb_config_load(ogb_config_t *cfg, const char *path_override) {
    if (!cfg) return -1;
    ogb_config_defaults(cfg);
    char path[1024];
    if (path_override && *path_override) snprintf(path, sizeof path, "%s", path_override);
    else ogb_config_path(path, sizeof path);

    FILE *f = fopen(path, "r");
    if (!f) return 0; /* absent config is normal on first run */

    char line[1400];
    while (fgets(line, sizeof line, f)) {
        char *p = trim(line);
        if (!*p || *p == '#' || *p == ';' || *p == '[') continue;
        char *eq = strchr(p, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = trim(p);
        char *v = trim(eq + 1);
        if (!strcmp(k, "game_dir")) snprintf(cfg->game_dir, sizeof cfg->game_dir, "%s", v);
        else if (!strcmp(k, "base_exe")) snprintf(cfg->base_exe, sizeof cfg->base_exe, "%s", v);
        else if (!strcmp(k, "cc_exe")) snprintf(cfg->cc_exe, sizeof cfg->cc_exe, "%s", v);
        else if (!strcmp(k, "cd_cue")) snprintf(cfg->cd_cue, sizeof cfg->cd_cue, "%s", v);
        else if (!strcmp(k, "pcrecomp_dir")) snprintf(cfg->pcrecomp_dir, sizeof cfg->pcrecomp_dir, "%s", v);
        else if (!strcmp(k, "repo_dir")) snprintf(cfg->repo_dir, sizeof cfg->repo_dir, "%s", v);
        else if (!strcmp(k, "base_bin")) snprintf(cfg->base_bin, sizeof cfg->base_bin, "%s", v);
        else if (!strcmp(k, "cc_bin")) snprintf(cfg->cc_bin, sizeof cfg->cc_bin, "%s", v);
        else if (!strcmp(k, "dplay_host")) snprintf(cfg->dplay_host, sizeof cfg->dplay_host, "%s", v);
        else if (!strcmp(k, "dplay_port")) { int port = atoi(v); if (port > 0 && port < 65536) cfg->dplay_port = port; }
        else if (!strcmp(k, "fullscreen")) cfg->fullscreen = atoi(v) ? 1 : 0;
        else if (!strcmp(k, "last_variant")) cfg->last_variant = atoi(v) ? 1 : 0;
    }
    fclose(f);
    return 0;
}

int ogb_config_save(const ogb_config_t *cfg, const char *path_override) {
    if (!cfg) return -1;
    char path[1024];
    if (path_override && *path_override) snprintf(path, sizeof path, "%s", path_override);
    else ogb_config_path(path, sizeof path);

    char parent[1024];
    snprintf(parent, sizeof parent, "%s", path);
    char *sl = strrchr(parent, '/');
    char *bs = strrchr(parent, '\\');
    if (bs && (!sl || bs > sl)) sl = bs;
    if (sl) {
        *sl = '\0';
        if (parent[0]) ogb_mkdir_p(parent);
    }

    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "# OpenGalacticBattlegrounds user configuration\n");
    fprintf(f, "[ogb]\n");
    fprintf(f, "game_dir=%s\n", cfg->game_dir);
    fprintf(f, "base_exe=%s\n", cfg->base_exe);
    fprintf(f, "cc_exe=%s\n", cfg->cc_exe);
    fprintf(f, "cd_cue=%s\n", cfg->cd_cue);
    fprintf(f, "pcrecomp_dir=%s\n", cfg->pcrecomp_dir);
    fprintf(f, "repo_dir=%s\n", cfg->repo_dir);
    fprintf(f, "base_bin=%s\n", cfg->base_bin);
    fprintf(f, "cc_bin=%s\n", cfg->cc_bin);
    fprintf(f, "dplay_host=%s\n", cfg->dplay_host);
    fprintf(f, "dplay_port=%d\n", cfg->dplay_port > 0 ? cfg->dplay_port : 47700);
    fprintf(f, "fullscreen=%d\n", cfg->fullscreen ? 1 : 0);
    fprintf(f, "last_variant=%d\n", cfg->last_variant ? 1 : 0);
    fclose(f);
    return 0;
}
