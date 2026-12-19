/* No game or SDL. Each poll advances the fake clock by 20 milliseconds. */
#pragma once
#include "win32hle.h"
#include "ogb_gui.h"

int ogb_gui_run_setup(ogb_config_t *cfg, int cc, const char *image) {
    (void)cfg; (void)cc; (void)image;
    abort();  /* Agent mode must never reach a file picker. */
}

static void recomp_host_init(void) { puts("synthetic guest log"); }
static int recomp_host_boot_permissive(const char *exe) { return !*exe; }
static uint32_t recomp_host_entry(void) { return 0; }
static uint32_t recomp_host_run(void) {
    int stalled = getenv("OGB_TEST_STALL") != NULL;
    while (ticks < 60000000) {
        ticks += 20;
        if (!stalled) hle_screen_frame_hook(pixels, 8, 4, 8, 8);
        hle_screen_poll_hook();
    }
    return 99;  /* Lost quit or EOF. */
}
