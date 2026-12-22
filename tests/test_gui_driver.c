/* Drive the real GUI for a single frame. No native dialogs or game required. */
#define main launcher_main
#include "../host/ogb_launcher.c"
#undef main
#include "ogb_dialog.h"
#include <SDL2/SDL.h>

ogb_pick_result_t ogb_pick_folder(const char *title, const char *dir, char *out, size_t n) {
    (void)title; (void)dir;
    snprintf(out, n, "Cab");
    return OGB_PICK_OK;
}

ogb_pick_result_t ogb_pick_disc_image(const char *title, const char *dir, char *out, size_t n) {
    static int asked;
    (void)title; (void)dir;
    if (asked++) snprintf(out, n, "disc%d.iso", asked);
    else snprintf(out, n, "disc.iso");
    return OGB_PICK_OK;
}

ogb_pick_result_t ogb_pick_exe(const char *title, const char *dir, char *out, size_t n) {
    (void)title; (void)dir; (void)out; (void)n;
    return OGB_PICK_CANCELLED;
}

int main(int argc, char **argv) {
    /* The Play test points base_bin back at this driver. Writing relative to
     * the child's working directory also tests where it was launched. */
    if (argc > 1 && (!strcmp(argv[1], "--cdrom") || !strcmp(argv[1], "--fullscreen"))) {
        const char *cue = getenv("HLE_CDAUDIO_PATH");
        FILE *out = fopen("record.tmp", "w");
        if (!out) return 6;
        fprintf(out, "%s\n%s\n", argv[argc - 1], cue ? cue : "");
        if (fclose(out)) return 7;
        return rename("record.tmp", "record.txt") != 0;
    }

    const char *action = getenv("OGB_TEST_ACTION");
    int setup = getenv("OGB_TEST_SETUP") != NULL;
    if (!action) return 2;
    if (!strcmp(action, "dump")) {
        if (!setup) return launcher_main(argc, argv);
        ogb_config_t cfg;
        ogb_config_load(&cfg, "alternate.ini");
        return ogb_gui_run_setup(&cfg, 0, argv[argc - 1]) < 0;
    }
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) return 3;
    SDL_Event event = {0};
    event.type = SDL_MOUSEBUTTONDOWN;
    event.button.button = SDL_BUTTON_LEFT;
    if (!strcmp(action, "iso") || !strcmp(action, "folder")) {
        event.button.x = !strcmp(action, "iso") ? 315 : 80;
        event.button.y = setup ? 183 : 151;
    } else if (!strcmp(action, "display")) {
        event.button.x = 535;
        event.button.y = 520;
    } else {
        event.button.x = !strcmp(action, "play") ? 82 : 835;
        event.button.y = 565;
    }
    if (SDL_PushEvent(&event) != 1) return 4;
    event.type = SDL_QUIT;
    if (SDL_PushEvent(&event) != 1) return 5;
    if (!setup) return launcher_main(argc, argv);
    ogb_config_t cfg;
    ogb_config_load(&cfg, "alternate.ini");
    int rc = ogb_gui_run_setup(&cfg, 0, NULL);
    /* A cancelled first-run picker has no on-disk side effects on config. */
    printf("%s\n", cfg.game_dir);
    return rc;
}
