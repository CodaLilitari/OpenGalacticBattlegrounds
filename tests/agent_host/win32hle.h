/* Synthetic screen and input callbacks for the native host tests. */
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static void (*hle_screen_frame_hook)(const uint8_t *, int, int, int, int);
static void (*hle_screen_poll_hook)(void);
static int (*hle_screen_cursor_hook)(void);
static void (*hle_proc_hook)(uint32_t, uint32_t, uint32_t, uint32_t);

static uint32_t ticks;
static int x, y, confined = 1;
static const uint8_t pixels[8 * 4] = {1, 2};
static const uint32_t colors[256] = {0, 0x332211, 0x665544};

static uint32_t hle_ticks_ms(void) { return ticks; }
static uint32_t hle_first_hwnd(void) { return 1; }
static uint32_t hle_focus_window(void) { return 2; }
static int hle_cursor_shown(void) { return 1; }
static uint32_t hle_current_cursor(void) { return 3; }
static void hle_input_position(int *px, int *py) { *px = x; *py = y; }
static void hle_input_mouse(uint32_t msg, int a, int b) {
    x = a;
    y = b;
    fprintf(stderr, "mouse %x %d %d\n", msg, x, y);
}
static void hle_input_wheel(int delta) { fprintf(stderr, "wheel %d\n", delta); }
static void hle_input_key(int down, uint32_t vk, uint32_t scan) {
    (void)scan;
    fprintf(stderr, "key %d %u\n", down, vk);
}
static void hle_screen_confine(int on) { confined = on; }
static int hle_screen_open(const char *title, int full, int headless) {
    (void)title;
    return full || !headless || confined;
}
static void hle_dd_mode(int *w, int *h, int *bpp) { *w = 8; *h = 4; *bpp = 8; }
static int hle_dd_frame(const uint8_t **px, int *w, int *h, int *pitch, int *bpp,
                        const uint32_t **pal, unsigned *seq) {
    hle_dd_mode(w, h, bpp);
    *px = pixels;
    *pitch = 8;
    *pal = colors;
    *seq = ticks / 20;
    return 1;
}
#define hle_gdi_window_frame(...) 0
#define hle_set_cdrom(...) ((void)0)
#define hle_reg_load(...) ((void)0)
#define hle_set_command_line(...) ((void)0)
#define hle_post_message(...) ((void)0)
