/*
 * ogb_launcher.c - Clean-room standalone GUI Setup, Asset/ISO Importer,
 * Builder, and Launcher for OpenGalacticBattlegrounds.
 *
 * Contains zero game code or assets; ships safely as a public binary release.
 */
#define _GNU_SOURCE
#include "ogb_assets.h"
#include "ogb_config.h"
#include "ogb_gui.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(const char *argv0) {
    fprintf(stderr,
        "Usage: %s [options]\n"
        "Clean-room OpenGalacticBattlegrounds Setup, Asset Importer & Launcher.\n\n"
        "Options:\n"
        "  --config <file>              Use explicit config INI path\n"
        "  --game-dir <dir>             Pre-fill game directory\n"
        "  --inspect <dir>              Inspect an install folder and print report\n"
        "  --import-iso <iso|cue|bin>   Extract game assets from a retail disc image\n"
        "                               (once per disc, in order, if the installer spans discs)\n"
        "  --import-folder <dir>        Copy/extract retail folder or CABs\n"
        "  --dest <dir>                 New or empty output folder (default: fresh user folder)\n"
        "  --merge                      Allow replacing files in an explicit --dest\n"
        "  --dump-ui <file.ppm>         Render one headless launcher GUI frame to PPM\n"
        "  -h, --help                   Show this help\n",
        argv0);
}

static void cli_progress(int done, int total, const char *msg, void *ud) {
    (void)ud;
    if (total > 0) fprintf(stderr, "[import] (%d/%d) %s\n", done, total, msg);
    else fprintf(stderr, "[import] (%d) %s\n", done, msg);
}

static void print_report(const ogb_asset_report_t *rep) {
    printf("resolved_dir: %s\n", rep->resolved_dir);
    printf("base_data:    %s\n", rep->has_base_data ? "yes" : "no");
    printf("cc_data:      %s\n", rep->has_cc_data ? "yes" : "no");
    printf("sound:        %s\n", rep->has_sound ? "yes" : "no");
    printf("music:        %s\n", rep->music_note);
    printf("is_cab:       %s\n", rep->has_installshield_cab ? "yes" : "no");
    printf("base_exe:     %s (%s)\n", ogb_exe_status_str(rep->base_exe.status), rep->base_exe.note);
    printf("cc_exe:       %s (%s)\n", ogb_exe_status_str(rep->cc_exe.status), rep->cc_exe.note);
}

static int empty_or_absent(const char *path) {
    DIR *d = opendir(path);
    if (!d) return errno == ENOENT;
    struct dirent *e;
    errno = 0;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) break;
    }
    int empty = !e && !errno;
#ifdef _WIN32
    if (!e && errno == ENOENT) empty = 1; /* MinGW end of directory */
#endif
    closedir(d);
    return empty;
}

int main(int argc, char **argv) {
    const char *cfg_override = NULL;
    const char *game_dir_arg = NULL;
    const char *inspect_dir = NULL;
    const char *discs[OGB_MAX_DISCS];
    int disc_count = 0;
    const char *import_folder = NULL;
    const char *dest_dir = NULL;
    int merge = 0;
    const char *dump_ui = NULL;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--config") && i + 1 < argc) cfg_override = argv[++i];
        else if (!strcmp(argv[i], "--game-dir") && i + 1 < argc) game_dir_arg = argv[++i];
        else if (!strcmp(argv[i], "--inspect") && i + 1 < argc) inspect_dir = argv[++i];
        else if (!strcmp(argv[i], "--import-iso") && i + 1 < argc && disc_count < OGB_MAX_DISCS)
            discs[disc_count++] = argv[++i];
        else if (!strcmp(argv[i], "--import-folder") && i + 1 < argc) import_folder = argv[++i];
        else if (!strcmp(argv[i], "--merge")) merge = 1;
        else if (!strcmp(argv[i], "--dest") && i + 1 < argc) dest_dir = argv[++i];
        else if (!strcmp(argv[i], "--dump-ui") && i + 1 < argc) dump_ui = argv[++i];
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) { usage(argv[0]); return 0; }
        else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            usage(argv[0]);
            return 2;
        }
    }

    if ((merge && (!dest_dir || (!disc_count && !import_folder))) ||
        (disc_count && import_folder)) {
        usage(argv[0]);
        return 2;
    }

    ogb_config_t cfg;
    if (ogb_config_load(&cfg, cfg_override) != 0) {
        fprintf(stderr, "Unable to load configuration\n");
        return 1;
    }
    if (game_dir_arg) snprintf(cfg.game_dir, sizeof cfg.game_dir, "%s", game_dir_arg);

    if (inspect_dir) {
        ogb_asset_report_t rep;
        ogb_inspect_dir(inspect_dir, cfg.cd_cue, &rep);
        print_report(&rep);
        return rep.dir_exists ? 0 : 1;
    }

    if (disc_count || import_folder) {
        char dst[1024], cue[1024] = "", err[256] = "";
        if (dest_dir) {
            if (ogb_abspath(dest_dir, dst, sizeof dst) != 0) {
                fprintf(stderr, "[import] Invalid destination\n");
                return 1;
            }
            if (!merge && !empty_or_absent(dst)) {
                fprintf(stderr, "[import] Choose an empty destination or explicitly allow replacement with --merge\n");
                return 1;
            }
        } else if (ogb_new_import_dir(dst, sizeof dst) != 0) {
            fprintf(stderr, "[import] Unable to reserve a fresh user data directory\n");
            return 1;
        }
        int n = disc_count
            ? ogb_import_discs(discs, disc_count, dst, cue, sizeof cue, cli_progress, NULL, err, sizeof err)
            : ogb_import_folder(import_folder, dst, cli_progress, NULL, err, sizeof err);
        if (n < 0) {
            fprintf(stderr, "[import] failed: %s\n", err);
            return 1;
        }

        /* Keep a working base installation selected when staging extra media. */
        ogb_asset_report_t rep;
        ogb_inspect_dir(dst, NULL, &rep);
        if (rep.has_base_data || (!cfg.game_dir[0] && n > 0)) {
            snprintf(cfg.game_dir, sizeof cfg.game_dir, "%s", dst);
        }
        if (cue[0]) snprintf(cfg.cd_cue, sizeof cfg.cd_cue, "%s", cue);
        if (ogb_config_save_absolute(&cfg, cfg_override) != 0) {
            fprintf(stderr, "[import] Files saved in %s, but could not save configuration\n", dst);
            return 1;
        }
        printf("Imported %d files into %s\n", n, dst);
        if (cue[0]) printf("CD-Audio CUE: %s\n", cue);
        return 0;
    }

    return ogb_gui_run_launcher(&cfg, dump_ui, cfg_override);
}
