/*
 * swgb_host.c - Playable SDL2 windowed and deterministic scripted-input host
 * for OpenGalacticBattlegrounds (win32hle).
 *
 * Interactive mode (default): opens an SDL2 window (hle_screen_open(..., 0, 0))
 * and forwards mouse, keyboard, and cursor state to the lifted game.
 * Headless / scripted mode (--headless, --script <file> or SWGB_SCRIPT): drives
 * deterministic input actions and captures PPM frames for automated testing.
 * Agent mode (--agent): accept one live action at a time over a local pipe.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#define OGB_CHDIR _chdir
#else
#include <poll.h>
#include <unistd.h>
#define OGB_CHDIR chdir
#endif
#ifdef _MSC_VER
#define strcasecmp _stricmp
#else
#include <strings.h>
#endif
#include "win32hle.h"
#include "host.h"
#include "ogb_assets.h"
#include "ogb_config.h"
#include "ogb_gui.h"

#ifndef WM_CLOSE
#define WM_CLOSE         0x0010u
#define WM_KEYDOWN       0x0100u
#define WM_KEYUP         0x0101u
#define WM_CHAR          0x0102u
#define WM_SYSKEYDOWN    0x0104u
#define WM_SYSKEYUP      0x0105u
#define WM_SYSCHAR       0x0106u
#define WM_MOUSEMOVE     0x0200u
#define WM_LBUTTONDOWN   0x0201u
#define WM_LBUTTONUP     0x0202u
#define WM_LBUTTONDBLCLK 0x0203u
#define WM_RBUTTONDOWN   0x0204u
#define WM_RBUTTONUP     0x0205u
#define WM_RBUTTONDBLCLK 0x0206u
#define WM_MBUTTONDOWN   0x0207u
#define WM_MBUTTONUP     0x0208u
#define WM_MOUSEWHEEL    0x020Au
#endif

static char g_frames_dir[1024] = ".";
static int g_dump_all = 0;
static int g_max_frames = 0;
static int g_frame_count = 0;
static int g_trace_input = 0;
/* 0 = auto (show system arrow when guest has cursor visible & non-NULL),
 * 1 = game draws its own cursor, 2 = always show system/resource cursor */
static int g_cursor_mode = 0;

/* Write pixels as binary PPM (P6) using PALETTEENTRY byte order for 8bpp
 * surfaces (peRed = bits 0..7, peGreen = bits 8..15, peBlue = bits 16..23). */
static int write_ppm(const char *path, const uint8_t *px, int w, int h, int pitch, int bpp, const uint32_t *palette) {
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "[host] failed to open %s for writing\n", path);
        return -1;
    }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    int bytespp = bpp >= 8 ? bpp / 8 : 1;
    uint8_t *rowbuf = (uint8_t *)malloc((size_t)w * 3u);
    if (!rowbuf) { fclose(f); return -1; }
    for (int y = 0; y < h; y++) {
        const uint8_t *row = px + (size_t)y * (size_t)pitch;
        for (int x = 0; x < w; x++) {
            uint8_t *rgb = rowbuf + x * 3;
            if (bytespp == 4) {
                rgb[0] = row[x * 4 + 2];
                rgb[1] = row[x * 4 + 1];
                rgb[2] = row[x * 4 + 0];
            } else if (bytespp == 2) {
                uint16_t v = (uint16_t)(row[x * 2] | (row[x * 2 + 1] << 8));
                rgb[0] = (uint8_t)(((v >> 11) & 31) * 255 / 31);
                rgb[1] = (uint8_t)(((v >> 5) & 63) * 255 / 63);
                rgb[2] = (uint8_t)((v & 31) * 255 / 31);
            } else if (palette) {
                uint32_t c = palette[row[x]];
                rgb[0] = (uint8_t)(c & 0xFFu);         /* peRed */
                rgb[1] = (uint8_t)((c >> 8) & 0xFFu);  /* peGreen */
                rgb[2] = (uint8_t)((c >> 16) & 0xFFu); /* peBlue */
            } else {
                rgb[0] = rgb[1] = rgb[2] = row[x];
            }
        }
        if (fwrite(rowbuf, 1, (size_t)w * 3u, f) != (size_t)w * 3u) break;
    }
    free(rowbuf);
    int failed = ferror(f);
    return (fclose(f) || failed) ? -1 : 0;
}

static int is_abs_path(const char *p) {
    if (!p || !*p) return 0;
    if (p[0] == '/' || p[0] == '\\') return 1;
    return isalpha((unsigned char)p[0]) && p[1] == ':';
}

static int snap_current(const char *name) {
    const uint8_t *px = NULL;
    const uint32_t *pal = NULL;
    int w = 0, h = 0, pitch = 0, bpp = 0;
    unsigned seq = 0;
    if (!hle_dd_frame(&px, &w, &h, &pitch, &bpp, &pal, &seq)) {
        if (!hle_gdi_window_frame(&px, &w, &h, &pitch, &bpp, &seq)) {
            fprintf(stderr, "[script] snap %s: no active frame yet\n", name);
            return -1;
        }
    }
    char path[1200];
    if (is_abs_path(name)) snprintf(path, sizeof path, "%s", name);
    else snprintf(path, sizeof path, "%s/%s", g_frames_dir, name);
    if (write_ppm(path, px, w, h, pitch, bpp, pal) == 0) {
        fprintf(stderr, "[script] snap %dx%d bpp=%d seq=%u frame=%d -> %s\n",
                w, h, bpp, seq, g_frame_count, path);
        return 0;
    }
    return -1;
}

static void on_frame(const uint8_t *px, int w, int h, int pitch, int bpp) {
    if (g_dump_all) {
        char path[1200];
        snprintf(path, sizeof path, "%s/frame_%04d.ppm", g_frames_dir, g_frame_count);
        const uint8_t *ppx = NULL; int pw = 0, ph = 0, ppitch = 0, pbpp = 0;
        const uint32_t *pal = NULL; unsigned seq = 0;
        if (bpp == 8) hle_dd_frame(&ppx, &pw, &ph, &ppitch, &pbpp, &pal, &seq);
        write_ppm(path, px, w, h, pitch, bpp, pal);
        fprintf(stderr, "[host] frame %d: %dx%d bpp=%d -> %s\n", g_frame_count, w, h, bpp, path);
    }
    g_frame_count++;
    if (g_max_frames > 0 && g_frame_count >= g_max_frames) {
        fprintf(stderr, "[host] frame limit %d reached, exiting\n", g_max_frames);
        exit(0);
    }
}

static int cursor_hook(void) {
    if (g_cursor_mode == 1) return 0;
    if (g_cursor_mode == 2) return 1;
    return hle_cursor_shown() && hle_current_cursor() != 0;
}

static void on_proc_msg(uint32_t hwnd, uint32_t msg, uint32_t wParam, uint32_t lParam) {
    if (!g_trace_input) return;
    switch (msg) {
    case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN: case WM_MBUTTONUP: case WM_MOUSEWHEEL:
    case WM_KEYDOWN: case WM_KEYUP: case WM_CHAR:
    case WM_SYSKEYDOWN: case WM_SYSKEYUP: case WM_SYSCHAR:
    case WM_CLOSE:
        fprintf(stderr, "[trace] hwnd=0x%X msg=0x%04X w=0x%X l=0x%X (x=%d,y=%d)\n",
                hwnd, msg, wParam, lParam, (int16_t)(lParam & 0xFFFF), (int16_t)((lParam >> 16) & 0xFFFF));
        break;
    case WM_MOUSEMOVE: {
        static uint32_t last_log;
        uint32_t now = hle_ticks_ms();
        if (now - last_log >= 250) {
            last_log = now;
            fprintf(stderr, "[trace] hwnd=0x%X MOUSEMOVE (%d,%d) w=0x%X cur_shown=%d cur=0x%X\n",
                    hwnd, (int16_t)(lParam & 0xFFFF), (int16_t)((lParam >> 16) & 0xFFFF),
                    wParam, hle_cursor_shown(), hle_current_cursor());
        }
        break;
    }
    default: break;
    }
}

/* ---- Deterministic scripted input engine ---- */
enum {
    OP_WAIT_FRAMES = 1,
    OP_WAIT_MS,
    OP_MOVE,
    OP_LDOWN,
    OP_LUP,
    OP_RDOWN,
    OP_RUP,
    OP_WHEEL,
    OP_KEYDOWN,
    OP_KEYUP,
    OP_SNAP,
    OP_LOG_STATE,
    OP_CLOSE,
    OP_QUIT,
};

typedef struct {
    int op;
    int a, b;
    char text[256];
} step_t;

#define MAX_STEPS 4096
static step_t g_steps[MAX_STEPS];
static int g_nsteps = 0;
static int g_step_idx = 0;
static int g_step_started = 0;
static uint32_t g_step_t0 = 0;
static int g_step_f0 = 0;

static void push_step(int op, int a, int b, const char *text) {
    if (g_nsteps >= MAX_STEPS) {
        fprintf(stderr, "[script] too many steps (max %d)\n", MAX_STEPS);
        return;
    }
    step_t *s = &g_steps[g_nsteps++];
    s->op = op; s->a = a; s->b = b;
    if (text) snprintf(s->text, sizeof s->text, "%s", text);
    else s->text[0] = 0;
}

static int parse_key(const char *tok, uint32_t *vk_out, uint32_t *scan_out) {
    *scan_out = 0;
    if (!strcasecmp(tok, "ENTER") || !strcasecmp(tok, "RETURN")) { *vk_out = 0x0D; *scan_out = 0x1C; return 1; }
    if (!strcasecmp(tok, "ESC") || !strcasecmp(tok, "ESCAPE"))   { *vk_out = 0x1B; *scan_out = 0x01; return 1; }
    if (!strcasecmp(tok, "TAB"))       { *vk_out = 0x09; *scan_out = 0x0F; return 1; }
    if (!strcasecmp(tok, "SPACE"))     { *vk_out = 0x20; *scan_out = 0x39; return 1; }
    if (!strcasecmp(tok, "BACKSPACE") || !strcasecmp(tok, "BS")) { *vk_out = 0x08; *scan_out = 0x0E; return 1; }
    if (!strcasecmp(tok, "DELETE") || !strcasecmp(tok, "DEL"))   { *vk_out = 0x2E; *scan_out = 0x53; return 1; }
    if (!strcasecmp(tok, "INSERT"))    { *vk_out = 0x2D; *scan_out = 0x52; return 1; }
    if (!strcasecmp(tok, "HOME"))      { *vk_out = 0x24; *scan_out = 0x47; return 1; }
    if (!strcasecmp(tok, "END"))       { *vk_out = 0x23; *scan_out = 0x4F; return 1; }
    if (!strcasecmp(tok, "PGUP"))      { *vk_out = 0x21; *scan_out = 0x49; return 1; }
    if (!strcasecmp(tok, "PGDN"))      { *vk_out = 0x22; *scan_out = 0x51; return 1; }
    if (!strcasecmp(tok, "LEFT"))      { *vk_out = 0x25; *scan_out = 0x4B; return 1; }
    if (!strcasecmp(tok, "UP"))        { *vk_out = 0x26; *scan_out = 0x48; return 1; }
    if (!strcasecmp(tok, "RIGHT"))     { *vk_out = 0x27; *scan_out = 0x4D; return 1; }
    if (!strcasecmp(tok, "DOWN"))      { *vk_out = 0x28; *scan_out = 0x50; return 1; }
    if (!strcasecmp(tok, "SHIFT"))     { *vk_out = 0x10; *scan_out = 0x2A; return 1; }
    if (!strcasecmp(tok, "CTRL"))      { *vk_out = 0x11; *scan_out = 0x1D; return 1; }
    if (!strcasecmp(tok, "ALT"))       { *vk_out = 0x12; *scan_out = 0x38; return 1; }
    if ((tok[0] == 'F' || tok[0] == 'f') && isdigit((unsigned char)tok[1])) {
        int fn = atoi(tok + 1);
        if (fn >= 1 && fn <= 12) {
            *vk_out = (uint32_t)(0x70 + fn - 1);
            *scan_out = fn <= 10 ? (uint32_t)(0x3B + fn - 1) : (fn == 11 ? 0x57u : 0x58u);
            return 1;
        }
    }
    if (tok[0] && !tok[1]) {
        unsigned char c = (unsigned char)tok[0];
        if (isalpha(c)) { *vk_out = (uint32_t)toupper(c); return 1; }
        if (isdigit(c)) { *vk_out = (uint32_t)c; return 1; }
    }
    if (tok[0] == '0' && (tok[1] == 'x' || tok[1] == 'X')) {
        *vk_out = (uint32_t)strtoul(tok, NULL, 16);
        return 1;
    }
    if (isdigit((unsigned char)tok[0])) {
        *vk_out = (uint32_t)strtoul(tok, NULL, 10);
        return 1;
    }
    return 0;
}

static int push_ascii_char(char c) {
    uint32_t vk = 0, scan = 0;
    int shift = 0;
    if (c >= 'a' && c <= 'z') { vk = (uint32_t)(c - 'a' + 'A'); }
    else if (c >= 'A' && c <= 'Z') { vk = (uint32_t)c; shift = 1; }
    else if (c >= '0' && c <= '9') { vk = (uint32_t)c; }
    else if (c == ' ') { vk = 0x20; scan = 0x39; }
    else if (c == '-') { vk = 0xBD; scan = 0x0C; }
    else if (c == '_') { vk = 0xBD; scan = 0x0C; shift = 1; }
    else if (c == '=') { vk = 0xBB; scan = 0x0D; }
    else if (c == '+') { vk = 0xBB; scan = 0x0D; shift = 1; }
    else if (c == '.') { vk = 0xBE; scan = 0x34; }
    else if (c == ',') { vk = 0xBC; scan = 0x33; }
    else if (c == '/') { vk = 0xBF; scan = 0x35; }
    else if (c == ';') { vk = 0xBA; scan = 0x27; }
    else if (c == ':') { vk = 0xBA; scan = 0x27; shift = 1; }
    else if (c == '\'') { vk = 0xDE; scan = 0x28; }
    else if (c == '"') { vk = 0xDE; scan = 0x28; shift = 1; }
    else if (c == '!') { vk = '1'; shift = 1; }
    else if (c == '@') { vk = '2'; shift = 1; }
    else if (c == '#') { vk = '3'; shift = 1; }
    else if (c == '$') { vk = '4'; shift = 1; }
    else if (c == '%') { vk = '5'; shift = 1; }
    else if (c == '^') { vk = '6'; shift = 1; }
    else if (c == '&') { vk = '7'; shift = 1; }
    else if (c == '*') { vk = '8'; shift = 1; }
    else if (c == '(') { vk = '9'; shift = 1; }
    else if (c == ')') { vk = '0'; shift = 1; }
    else if (c == '?') { vk = 0xBF; scan = 0x35; shift = 1; }
    else if (c == '<') { vk = 0xBC; scan = 0x33; shift = 1; }
    else if (c == '>') { vk = 0xBE; scan = 0x34; shift = 1; }
    else if (c == '[' || c == '{') { vk = 0xDB; scan = 0x1A; shift = c == '{'; }
    else if (c == ']' || c == '}') { vk = 0xDD; scan = 0x1B; shift = c == '}'; }
    else if (c == '\\' || c == '|') { vk = 0xDC; scan = 0x2B; shift = c == '|'; }
    else if (c == '`' || c == '~') { vk = 0xC0; scan = 0x29; shift = c == '~'; }
    else return 0;

    if (shift) { push_step(OP_KEYDOWN, 0x10, 0x2A, NULL); push_step(OP_WAIT_MS, 15, 0, NULL); }
    push_step(OP_KEYDOWN, (int)vk, (int)scan, NULL);
    push_step(OP_WAIT_MS, 25, 0, NULL);
    push_step(OP_KEYUP, (int)vk, (int)scan, NULL);
    if (shift) { push_step(OP_WAIT_MS, 15, 0, NULL); push_step(OP_KEYUP, 0x10, 0x2A, NULL); }
    push_step(OP_WAIT_MS, 25, 0, NULL);
    return 1;
}

/* Same guest events and spacing for offline scripts and live requests. */
static void push_click(int x, int y, int right, int twice) {
    push_step(OP_MOVE, x, y, NULL);
    push_step(OP_WAIT_MS, twice ? 40 : 50, 0, NULL);
    for (int i = 0; i <= twice; i++) {
        if (i) push_step(OP_WAIT_MS, 40, 0, NULL);
        push_step(right ? OP_RDOWN : OP_LDOWN, x, y, NULL);
        push_step(OP_WAIT_MS, twice ? 40 : 70, 0, NULL);
        push_step(right ? OP_RUP : OP_LUP, x, y, NULL);
    }
    push_step(OP_WAIT_MS, 50, 0, NULL);
}

static void push_drag(int x1, int y1, int x2, int y2, int steps) {
    push_step(OP_MOVE, x1, y1, NULL);
    push_step(OP_WAIT_MS, 40, 0, NULL);
    push_step(OP_LDOWN, x1, y1, NULL);
    push_step(OP_WAIT_MS, 40, 0, NULL);
    for (int i = 1; i <= steps; i++) {
        int xi = x1 + (x2 - x1) * i / steps;
        int yi = y1 + (y2 - y1) * i / steps;
        push_step(OP_MOVE, xi, yi, NULL);
        push_step(OP_WAIT_MS, 30, 0, NULL);
    }
    push_step(OP_LUP, x2, y2, NULL);
    push_step(OP_WAIT_MS, 50, 0, NULL);
}

static void push_key(int vk, int scan) {
    push_step(OP_KEYDOWN, vk, scan, NULL);
    push_step(OP_WAIT_MS, 40, 0, NULL);
    push_step(OP_KEYUP, vk, scan, NULL);
    push_step(OP_WAIT_MS, 40, 0, NULL);
}

static int load_script(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "[script] cannot open %s\n", path); return -1; }
    char line[512];
    int lineno = 0;
    while (fgets(line, sizeof line, f)) {
        lineno++;
        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p || *p == '#') continue;
        size_t len = strlen(p);
        while (len > 0 && (p[len - 1] == '\n' || p[len - 1] == '\r')) p[--len] = 0;

        char cmd[64] = {0};
        int n = 0;
        if (sscanf(p, "%63s%n", cmd, &n) < 1) continue;
        char *rest = p + n;
        while (*rest && isspace((unsigned char)*rest)) rest++;

        if (!strcasecmp(cmd, "wait_frames")) {
            int rel = (rest[0] == '+');
            int v = atoi(rel ? rest + 1 : rest);
            push_step(OP_WAIT_FRAMES, v, rel, NULL);
        } else if (!strcasecmp(cmd, "wait_ms")) {
            push_step(OP_WAIT_MS, atoi(rest), 0, NULL);
        } else if (!strcasecmp(cmd, "move")) {
            int x = 0, y = 0;
            if (sscanf(rest, "%d %d", &x, &y) == 2) push_step(OP_MOVE, x, y, NULL);
        } else if (!strcasecmp(cmd, "ldown")) {
            int x = 0, y = 0;
            if (sscanf(rest, "%d %d", &x, &y) == 2) push_step(OP_LDOWN, x, y, NULL);
        } else if (!strcasecmp(cmd, "lup")) {
            int x = 0, y = 0;
            if (sscanf(rest, "%d %d", &x, &y) == 2) push_step(OP_LUP, x, y, NULL);
        } else if (!strcasecmp(cmd, "lclick") || !strcasecmp(cmd, "rclick") ||
                   !strcasecmp(cmd, "dblclick")) {
            int x = 0, y = 0;
            if (sscanf(rest, "%d %d", &x, &y) == 2)
                push_click(x, y, !strcasecmp(cmd, "rclick"), !strcasecmp(cmd, "dblclick"));
        } else if (!strcasecmp(cmd, "drag")) {
            int x1 = 0, y1 = 0, x2 = 0, y2 = 0, steps = 5;
            if (sscanf(rest, "%d %d %d %d %d", &x1, &y1, &x2, &y2, &steps) >= 4)
                push_drag(x1, y1, x2, y2, steps < 1 ? 1 : steps);
        } else if (!strcasecmp(cmd, "wheel")) {
            push_step(OP_WHEEL, atoi(rest), 0, NULL);
        } else if (!strcasecmp(cmd, "keydown") || !strcasecmp(cmd, "keyup") || !strcasecmp(cmd, "key")) {
            char ktok[64] = {0};
            uint32_t vk = 0, scan = 0;
            if (sscanf(rest, "%63s %u", ktok, &scan) >= 1) {
                uint32_t pscan = 0;
                if (parse_key(ktok, &vk, &pscan)) {
                    if (!scan) scan = pscan;
                    if (!strcasecmp(cmd, "keydown")) push_step(OP_KEYDOWN, (int)vk, (int)scan, NULL);
                    else if (!strcasecmp(cmd, "keyup")) push_step(OP_KEYUP, (int)vk, (int)scan, NULL);
                    else push_key((int)vk, (int)scan);
                } else {
                    fprintf(stderr, "[script:%d] unknown key '%s'\n", lineno, ktok);
                }
            }
        } else if (!strcasecmp(cmd, "type")) {
            for (const char *c = rest; *c; c++) push_ascii_char(*c);
        } else if (!strcasecmp(cmd, "snap")) {
            if (*rest) push_step(OP_SNAP, 0, 0, rest);
        } else if (!strcasecmp(cmd, "log_state")) {
            push_step(OP_LOG_STATE, 0, 0, rest);
        } else if (!strcasecmp(cmd, "close")) {
            push_step(OP_CLOSE, 0, 0, NULL);
        } else if (!strcasecmp(cmd, "quit")) {
            push_step(OP_QUIT, 0, 0, NULL);
        } else {
            fprintf(stderr, "[script:%d] unknown command '%s'\n", lineno, cmd);
        }
    }
    fclose(f);
    fprintf(stderr, "[script] loaded %d expanded steps from %s\n", g_nsteps, path);
    return 0;
}

static void on_poll(void) {
    while (g_step_idx < g_nsteps) {
        step_t *s = &g_steps[g_step_idx];
        uint32_t now = hle_ticks_ms();
        if (!g_step_started) {
            g_step_started = 1;
            g_step_t0 = now;
            g_step_f0 = g_frame_count;
        }
        switch (s->op) {
        case OP_WAIT_FRAMES: {
            int target = s->b ? (g_step_f0 + s->a) : s->a;
            if (g_frame_count < target) return;
            break;
        }
        case OP_WAIT_MS:
            if ((int32_t)(now - g_step_t0) < s->a) return;
            break;
        case OP_MOVE:
            fprintf(stderr, "[script] move (%d,%d)\n", s->a, s->b);
            hle_input_mouse(WM_MOUSEMOVE, s->a, s->b);
            break;
        case OP_LDOWN:
            fprintf(stderr, "[script] ldown (%d,%d)\n", s->a, s->b);
            hle_input_mouse(WM_LBUTTONDOWN, s->a, s->b);
            break;
        case OP_LUP:
            fprintf(stderr, "[script] lup (%d,%d)\n", s->a, s->b);
            hle_input_mouse(WM_LBUTTONUP, s->a, s->b);
            break;
        case OP_RDOWN:
            fprintf(stderr, "[script] rdown (%d,%d)\n", s->a, s->b);
            hle_input_mouse(WM_RBUTTONDOWN, s->a, s->b);
            break;
        case OP_RUP:
            fprintf(stderr, "[script] rup (%d,%d)\n", s->a, s->b);
            hle_input_mouse(WM_RBUTTONUP, s->a, s->b);
            break;
        case OP_WHEEL:
            hle_input_wheel(s->a);
            break;
        case OP_KEYDOWN:
            hle_input_key(1, (uint32_t)s->a, (uint32_t)s->b);
            break;
        case OP_KEYUP:
            hle_input_key(0, (uint32_t)s->a, (uint32_t)s->b);
            break;
        case OP_SNAP:
            snap_current(s->text);
            break;
        case OP_LOG_STATE: {
            int cx = 0, cy = 0, dw = 0, dh = 0, dbpp = 0;
            hle_input_position(&cx, &cy);
            hle_dd_mode(&dw, &dh, &dbpp);
            fprintf(stderr, "[script] state(%s): frames=%d mode=%dx%dx%d cursor=(%d,%d) shown=%d cur_handle=0x%X first_hwnd=0x%X focus=0x%X\n",
                    s->text, g_frame_count, dw, dh, dbpp, cx, cy,
                    hle_cursor_shown(), hle_current_cursor(), hle_first_hwnd(), hle_focus_window());
            break;
        }
        case OP_CLOSE: {
            uint32_t h = hle_first_hwnd();
            fprintf(stderr, "[script] close hwnd=0x%X\n", h);
            if (h) hle_post_message(h, WM_CLOSE, 0, 0);
            break;
        }
        case OP_QUIT:
            fprintf(stderr, "[script] quit after %d frames\n", g_frame_count);
            exit(0);
        }
        g_step_idx++;
        g_step_started = 0;
        if (s->op == OP_MOVE || s->op == OP_LDOWN || s->op == OP_LUP ||
            s->op == OP_RDOWN || s->op == OP_RUP || s->op == OP_KEYDOWN ||
            s->op == OP_KEYUP || s->op == OP_WHEEL || s->op == OP_CLOSE) {
            return;
        }
    }
}

#include "ogb_agent.h"

static void usage(const char *argv0) {
    fprintf(stderr,
        "Usage: %s [options] [Battlegrounds.exe]\n"
        "If no executable is given, opens a saved install or the built-in GUI\n"
        "setup wizard to pick your retail install folder or ISO/BIN+CUE.\n\n"
        "Options:\n"
        "  --setup                      Open the GUI folder/ISO asset picker before launching\n"
        "  --game-dir <dir>             Use the specified Game/ directory\n"
        "  --dump-setup-ui <file.ppm>   Render one headless setup GUI frame to PPM and exit\n"
        "  --fullscreen                 Start fullscreen (default: windowed)\n"
        "  --headless                   Run without opening an SDL window\n"
        "  --agent                      Live headless stdin/stdout pipe (requires --game-dir and --frames-dir)\n"
        "  --script <file>              Run scripted input commands (or SWGB_SCRIPT env)\n"
        "  --frames-dir <dir>           Output directory for snaps/dumps (default: .)\n"
        "  --dump-all                   Dump every presented frame as frame_NNNN.ppm\n"
        "  --max-frames <N>             Exit after N presented frames\n"
        "  --trace-input                Log delivered input WM_* messages to stderr\n"
        "  --cursor <auto|game|system>  Cursor display policy (default: auto)\n"
        "  --reg <file>                 Persist Win32 registry to file\n"
        "  --cdrom <label>              Mount game dir on D: as CD-ROM (default: auto)\n"
        "  --cmdline <str>              Guest command line\n"
        "  --no-confine                 Disable mouse confinement in windowed mode\n",
        argv0);
}

static int resolve_game_from_config(const ogb_config_t *cfg, int is_cc, int agent,
                                    char *dir_out, size_t dir_sz,
                                    char *exe_out, size_t exe_sz) {
    const char *cands[3] = { cfg->game_dir, ".", NULL };
    char self_dir[1024] = "";
    if (agent) cands[1] = NULL; /* Only the directory explicitly selected by this controller. */
    else if (ogb_self_dir(self_dir, sizeof self_dir) == 0) cands[2] = self_dir;

    for (int i = 0; i < 3; i++) {
        if (!cands[i] || !*cands[i]) continue;
        ogb_asset_report_t rep;
        ogb_inspect_dir(cands[i], cfg->cd_cue, &rep);
        int data_ok = is_cc ? (rep.has_base_data && rep.has_cc_data) : rep.has_base_data;
        if (!data_ok) continue;

        const ogb_exe_info_t *ei = is_cc ? &rep.cc_exe : &rep.base_exe;
        const char *explicit_p = is_cc ? cfg->cc_exe : cfg->base_exe;
        ogb_exe_info_t exp;
        if (explicit_p && *explicit_p) {
            ogb_inspect_exe(explicit_p, is_cc, &exp);
            if (exp.status == OGB_EXE_READY_V11 || exp.status == OGB_EXE_OTHER_VERSION) ei = &exp;
        }
        if (ei->status == OGB_EXE_READY_V11 || ei->status == OGB_EXE_OTHER_VERSION) {
            /* Both paths stay valid after the host changes into the game folder. */
            return ogb_abspath(rep.resolved_dir, dir_out, dir_sz) == 0 &&
                   ogb_abspath(ei->path, exe_out, exe_sz) == 0;
        }
    }
    return 0;
}

/* A headless game has no setup window to show what its folder lacks. */
static void explain_folder(const char *dir, int is_cc) {
    ogb_asset_report_t rep;
    ogb_inspect_dir(dir, NULL, &rep);
    const ogb_exe_info_t *ei = is_cc ? &rep.cc_exe : &rep.base_exe;
    fprintf(stderr, "[host] cannot run the game in \"%s\". Game data: %s. %s: %s\n", dir,
            rep.has_base_data && (!is_cc || rep.has_cc_data) ? "found" : "not found",
            is_cc ? "battlegrounds_x1.exe" : "Battlegrounds.exe",
            ei->note[0] ? ei->note : ogb_exe_status_str(ei->status));
}

int main(int argc, char **argv) {
    int fullscreen = 0, headless = 0, confine = 1, force_setup = 0;
    int agent = 0;
    const char *exe = NULL;
    const char *game_dir_arg = NULL;
    const char *frames_arg = NULL;
    const char *dump_setup_ui = NULL;
    const char *script_path = getenv("SWGB_SCRIPT");
    const char *reg_path = NULL;
    const char *cd_label = NULL;
    const char *cmdline = NULL;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--fullscreen")) fullscreen = 1;
        else if (!strcmp(argv[i], "--headless")) headless = 1;
        else if (!strcmp(argv[i], "--agent")) agent = 1;
        else if (!strcmp(argv[i], "--setup")) force_setup = 1;
        else if (!strcmp(argv[i], "--dump-all")) g_dump_all = 1;
        else if (!strcmp(argv[i], "--trace-input")) g_trace_input = 1;
        else if (!strcmp(argv[i], "--no-confine")) confine = 0;
        else if (!strcmp(argv[i], "--game-dir") && i + 1 < argc) game_dir_arg = argv[++i];
        else if (!strcmp(argv[i], "--dump-setup-ui") && i + 1 < argc) dump_setup_ui = argv[++i];
        else if (!strcmp(argv[i], "--script") && i + 1 < argc) script_path = argv[++i];
        else if (!strcmp(argv[i], "--frames-dir") && i + 1 < argc) frames_arg = argv[++i];
        else if (!strcmp(argv[i], "--max-frames") && i + 1 < argc) g_max_frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--reg") && i + 1 < argc) reg_path = argv[++i];
        else if (!strcmp(argv[i], "--cdrom") && i + 1 < argc) cd_label = argv[++i];
        else if (!strcmp(argv[i], "--cmdline") && i + 1 < argc) cmdline = argv[++i];
        else if (!strcmp(argv[i], "--cursor") && i + 1 < argc) {
            const char *m = argv[++i];
            if (!strcmp(m, "game")) g_cursor_mode = 1;
            else if (!strcmp(m, "system")) g_cursor_mode = 2;
            else g_cursor_mode = 0;
        } else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            usage(argv[0]);
            return 0;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "[host] unknown option: %s\n", argv[i]);
            usage(argv[0]);
            return 2;
        } else {
            exe = argv[i];
        }
    }

    ogb_config_t cfg;
    if (agent) {
        if (!game_dir_arg || !*game_dir_arg || strlen(game_dir_arg) >= sizeof cfg.game_dir ||
            !frames_arg || !*frames_arg || strlen(frames_arg) >= sizeof g_frames_dir ||
            exe || force_setup || dump_setup_ui || g_dump_all || (script_path && *script_path)) {
            fprintf(stderr, "[agent] supply --game-dir and --frames-dir without a script, "
                            "setup, dump or positional executable\n");
            return 2;
        }
        if (agent_open() < 0) {
            fprintf(stderr, "[agent] cannot reserve reply pipe\n");
            return 2;
        }
        headless = 1;
        fullscreen = confine = 0;
        ogb_config_defaults(&cfg);
    } else {
        ogb_config_load(&cfg, NULL);
    }
    if (frames_arg) snprintf(g_frames_dir, sizeof g_frames_dir, "%s", frames_arg);
    /* Ignore edition-like substrings in ancestor directory names. */
    const char *host = argv[0] ? argv[0] : "";
    for (const char *p = host; *p; p++)
        if (*p == '/' || *p == '\\') host = p + 1;
    int guessed_cc = strstr(host, "_cc") || strstr(host, "_CC") ||
                     strstr(host, "_x1") || strstr(host, "_X1");
    if (game_dir_arg && *game_dir_arg) {
        snprintf(cfg.game_dir, sizeof cfg.game_dir, "%s", game_dir_arg);
    }

    if (dump_setup_ui) {
        int rc = ogb_gui_run_setup(&cfg, guessed_cc, dump_setup_ui);
        return rc < 0 ? 1 : 0;
    }

    char resolved_dir[1024] = "";
    char resolved_exe[1024] = "";
    char resolved_script[1024], resolved_reg[1024];
    if (!exe || force_setup) {
        int ready = (!force_setup && resolve_game_from_config(&cfg, guessed_cc, agent,
                                                              resolved_dir, sizeof resolved_dir,
                                                              resolved_exe, sizeof resolved_exe));
        if (!ready) {
            if (headless) {
                if (!agent) {
                    fprintf(stderr, "[host] no game executable given in headless mode\n");
                    usage(argv[0]);
                }
                if (cfg.game_dir[0]) explain_folder(cfg.game_dir, guessed_cc);
                return 2;
            }
            int go = ogb_gui_run_setup(&cfg, guessed_cc, NULL);
            if (go <= 0) return go == 0 ? 0 : 1;
            if (!resolve_game_from_config(&cfg, guessed_cc, agent,
                                          resolved_dir, sizeof resolved_dir,
                                          resolved_exe, sizeof resolved_exe)) {
                fprintf(stderr, "[host] setup completed but game executable could not be resolved\n");
                return 1;
            }
        }
        exe = resolved_exe;
        const char *cue = getenv("HLE_CDAUDIO_PATH");
        if (!cue) cue = cfg.cd_cue;
        if ((*cue && ogb_abspath(cue, cfg.cd_cue, sizeof cfg.cd_cue)) ||
            (script_path && *script_path && ogb_abspath(script_path, resolved_script, sizeof resolved_script)) ||
            (reg_path && *reg_path && ogb_abspath(reg_path, resolved_reg, sizeof resolved_reg)) ||
            ogb_abspath(g_frames_dir, g_frames_dir, sizeof g_frames_dir)) {
            fprintf(stderr, "[host] Could not resolve launch paths\n");
            return 1;
        }
        if (script_path && *script_path) script_path = resolved_script;
        if (reg_path && *reg_path) reg_path = resolved_reg;
        if (*cue) {
#ifdef _WIN32
            _putenv_s("HLE_CDAUDIO_PATH", cfg.cd_cue);
#else
            setenv("HLE_CDAUDIO_PATH", cfg.cd_cue, 1);
#endif
        }
        if (OGB_CHDIR(resolved_dir) != 0) {
            fprintf(stderr, "[host] chdir(%s) failed\n", resolved_dir);
            return 1;
        }
        if (cfg.fullscreen) fullscreen = 1;
    }
    if (script_path && *script_path) {
        if (load_script(script_path) != 0) return 2;
    }

    recomp_host_init();
    int is_cc = 0;
    {
        char gdir[1024];
        if (resolved_dir[0]) {
            snprintf(gdir, sizeof gdir, "%s", resolved_dir);
            is_cc = guessed_cc;
        } else {
            snprintf(gdir, sizeof gdir, "%s", exe);
            char *sl = strrchr(gdir, '/');
            char *bs = strrchr(gdir, '\\');
            if (bs && (!sl || bs > sl)) sl = bs;
            const char *base = sl ? sl + 1 : exe;
            is_cc = (strstr(base, "_x1") || strstr(base, "_X1")) ? 1 : 0;
            if (sl) *sl = 0; else snprintf(gdir, sizeof gdir, ".");
        }
        /* Both Battlegrounds.exe and battlegrounds_x1.exe check volume label "SWGB_PLAY". */
        const char *lbl = cd_label ? cd_label : "SWGB_PLAY";
        if (*lbl) hle_set_cdrom('D', gdir, lbl);
    }
    if (reg_path) hle_reg_load(reg_path);
    if (cmdline) hle_set_command_line(cmdline);
    hle_screen_frame_hook = on_frame;
    hle_screen_cursor_hook = cursor_hook;
    if (agent) {
        agent_cc = is_cc;
        hle_screen_poll_hook = agent_on_poll;
    } else if (g_nsteps > 0) hle_screen_poll_hook = on_poll;
    if (g_trace_input) hle_proc_hook = on_proc_msg;
    if (!confine) hle_screen_confine(0);

    const char *win_title = is_cc
        ? "Star Wars: Galactic Battlegrounds: Clone Campaigns"
        : "Star Wars: Galactic Battlegrounds";
    if (hle_screen_open(win_title, fullscreen, headless) != 0) {
        fprintf(stderr, "[host] hle_screen_open failed\n");
        return 1;
    }

    int rc = recomp_host_boot_permissive(exe);
    if (rc) {
        fprintf(stderr, "[host] boot failed: %d\n", rc);
        return rc;
    }
    fprintf(stderr, "[host] booted %s, entry 0x%08X, running (%s)\n",
            exe, recomp_host_entry(), headless ? "headless" : (fullscreen ? "fullscreen" : "windowed"));
    uint32_t code = recomp_host_run();
    fprintf(stderr, "[host] guest returned %u after %d frames\n", code, g_frame_count);
    return (int)code;
}
