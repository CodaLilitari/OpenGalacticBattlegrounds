/*
 * ogb_gui.c - Clean-room SDL2 + SDL2_ttf GUI shared by ogb-launcher and
 * swgb_host's built-in first-run Retail Folder / ISO / BIN+CUE asset picker.
 */
#define _GNU_SOURCE
#include "ogb_gui.h"
#include "ogb_assets.h"
#include "ogb_config.h"
#include "ogb_dialog.h"

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#define OGB_STRCASECMP _stricmp
#else
#include <strings.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#define OGB_STRCASECMP strcasecmp
#endif

/* ---- Palette (Star Wars dark slate + holo-cyan) ---- */
static const SDL_Color COL_BG        = { 13, 19, 29, 255 };
static const SDL_Color COL_CARD      = { 21, 31, 46, 255 };
static const SDL_Color COL_CARD_HDR  = { 27, 42, 63, 255 };
static const SDL_Color COL_BORDER    = { 46, 74, 108, 255 };
static const SDL_Color COL_INPUT_BG  = { 11, 16, 25, 255 };
static const SDL_Color COL_INPUT_FOC = { 76, 201, 240, 255 };
static const SDL_Color COL_BTN       = { 32, 53, 80, 255 };
static const SDL_Color COL_BTN_HOV   = { 44, 74, 112, 255 };
static const SDL_Color COL_BTN_PRI   = { 27, 116, 168, 255 };
static const SDL_Color COL_BTN_PRIH  = { 38, 146, 208, 255 };
static const SDL_Color COL_BTN_DIS   = { 28, 36, 48, 255 };
static const SDL_Color COL_TEXT      = { 232, 240, 248, 255 };
static const SDL_Color COL_MUTED     = { 146, 168, 194, 255 };
static const SDL_Color COL_ACCENT    = { 86, 208, 245, 255 };
static const SDL_Color COL_OK        = { 56, 211, 159, 255 };
static const SDL_Color COL_WARN      = { 244, 185, 66, 255 };
static const SDL_Color COL_ERR       = { 239, 95, 95, 255 };

typedef struct {
    SDL_Renderer *ren;
    SDL_Window   *win;
    SDL_Surface  *sw_surf;
    TTF_Font     *font_title;
    TTF_Font     *font_body;
    TTF_Font     *font_small;
    int           w, h;
    int           mx, my;
    int           clicked;
    int           focused_input;
    char          status_line[512];
    int           status_kind; /* 0 = info, 1 = ok, 2 = warn, 3 = err */
    int           prog_active;
    int           prog_done;
    int           prog_total;
    char          prog_msg[256];
} ui_ctx_t;

static int file_exists_ok(const char *p) {
    struct stat st;
    return p && *p && stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static const char *find_ui_font(int bold) {
    static char win_buf[512];
#ifdef _WIN32
    const char *windir = getenv("WINDIR");
    if (!windir || !*windir) windir = "C:\\Windows";
    const char *names[4] = {
        bold ? "segoeuib.ttf" : "segoeui.ttf",
        bold ? "arialbd.ttf"  : "arial.ttf",
        bold ? "tahomabd.ttf" : "tahoma.ttf",
        "lucon.ttf"
    };
    for (int i = 0; i < 4; i++) {
        snprintf(win_buf, sizeof win_buf, "%s\\Fonts\\%s", windir, names[i]);
        if (file_exists_ok(win_buf)) return win_buf;
    }
#else
    (void)win_buf;
    static const char *const reg_paths[] = {
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/liberation2/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
    };
    static const char *const bold_paths[] = {
        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/truetype/liberation2/LiberationSans-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/ubuntu/Ubuntu-B.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
        "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
        "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
    };
    const char *const *list = bold ? bold_paths : reg_paths;
    size_t n = bold ? (sizeof bold_paths / sizeof *bold_paths)
                    : (sizeof reg_paths / sizeof *reg_paths);
    for (size_t i = 0; i < n; i++) {
        if (file_exists_ok(list[i])) return list[i];
    }
    /* Fallback to regular if bold missing */
    if (bold) {
        for (size_t i = 0; i < sizeof reg_paths / sizeof *reg_paths; i++) {
            if (file_exists_ok(reg_paths[i])) return reg_paths[i];
        }
    }
#endif
    return NULL;
}

static int ui_init(ui_ctx_t *u, const char *title, int w, int h, int headless) {
    memset(u, 0, sizeof *u);
    u->w = w;
    u->h = h;
    u->focused_input = -1;

    if (headless) {
        if (SDL_Init(0) != 0) return -1;
        u->sw_surf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ABGR8888);
        if (!u->sw_surf) return -1;
        u->ren = SDL_CreateSoftwareRenderer(u->sw_surf);
        if (!u->ren) return -1;
    } else {
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) return -1;
        u->win = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                  w, h, SDL_WINDOW_SHOWN);
        if (!u->win) return -1;
        u->ren = SDL_CreateRenderer(u->win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (!u->ren) u->ren = SDL_CreateRenderer(u->win, -1, SDL_RENDERER_SOFTWARE);
        if (!u->ren) return -1;
        SDL_StartTextInput();
    }

    if (!TTF_WasInit()) TTF_Init();
    const char *freg  = find_ui_font(0);
    const char *fbold = find_ui_font(1);
    if (fbold) u->font_title = TTF_OpenFont(fbold, 20);
    if (freg)  u->font_body  = TTF_OpenFont(freg, 14);
    if (freg)  u->font_small = TTF_OpenFont(freg, 12);
    if (!u->font_title && u->font_body) u->font_title = u->font_body;
    return 0;
}

static void ui_shutdown(ui_ctx_t *u) {
    if (u->font_small && u->font_small != u->font_body) TTF_CloseFont(u->font_small);
    if (u->font_title && u->font_title != u->font_body) TTF_CloseFont(u->font_title);
    if (u->font_body) TTF_CloseFont(u->font_body);
    if (u->win) SDL_StopTextInput();
    if (u->ren) SDL_DestroyRenderer(u->ren);
    if (u->win) SDL_DestroyWindow(u->win);
    if (u->sw_surf) SDL_FreeSurface(u->sw_surf);
    if (TTF_WasInit()) TTF_Quit();
    SDL_Quit();
}

static void set_col(SDL_Renderer *r, SDL_Color c) {
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
}

static void draw_rect_fill(SDL_Renderer *r, int x, int y, int w, int h, SDL_Color c) {
    SDL_Rect rc = { x, y, w, h };
    set_col(r, c);
    SDL_RenderFillRect(r, &rc);
}

static void draw_rect_outline(SDL_Renderer *r, int x, int y, int w, int h, SDL_Color c) {
    SDL_Rect rc = { x, y, w, h };
    set_col(r, c);
    SDL_RenderDrawRect(r, &rc);
}

static void draw_text_clipped(ui_ctx_t *u, TTF_Font *font, const char *text,
                              int x, int y, int max_w, SDL_Color col, int center_x) {
    if (!font || !text || !*text) return;
    SDL_Surface *s = TTF_RenderUTF8_Blended(font, text, col);
    if (!s) return;
    SDL_Texture *t = SDL_CreateTextureFromSurface(u->ren, s);
    if (t) {
        int dw = s->w, dh = s->h;
        SDL_Rect src = { 0, 0, dw, dh };
        if (max_w > 0 && dw > max_w) {
            src.w = max_w;
            dw = max_w;
        }
        int dx = center_x && max_w > 0 ? x + (max_w - dw) / 2 : x;
        SDL_Rect dst = { dx, y, dw, dh };
        SDL_RenderCopy(u->ren, t, &src, &dst);
        SDL_DestroyTexture(t);
    }
    SDL_FreeSurface(s);
}

static void draw_card(ui_ctx_t *u, int x, int y, int w, int h, const char *heading) {
    draw_rect_fill(u->ren, x, y, w, h, COL_CARD);
    draw_rect_fill(u->ren, x, y, w, 28, COL_CARD_HDR);
    draw_rect_outline(u->ren, x, y, w, h, COL_BORDER);
    set_col(u->ren, COL_BORDER);
    SDL_RenderDrawLine(u->ren, x, y + 28, x + w - 1, y + 28);
    draw_text_clipped(u, u->font_body, heading, x + 12, y + 6, w - 24, COL_ACCENT, 0);
}

static int pt_in(int mx, int my, int x, int y, int w, int h) {
    return mx >= x && mx < x + w && my >= y && my < y + h;
}

static int draw_button(ui_ctx_t *u, int x, int y, int w, int h,
                       const char *label, int primary, int enabled) {
    int hov = enabled && pt_in(u->mx, u->my, x, y, w, h);
    SDL_Color bg = !enabled ? COL_BTN_DIS
                   : (primary ? (hov ? COL_BTN_PRIH : COL_BTN_PRI)
                              : (hov ? COL_BTN_HOV  : COL_BTN));
    SDL_Color br = !enabled ? COL_BORDER : (hov ? COL_ACCENT : COL_BORDER);
    SDL_Color fg = !enabled ? COL_MUTED : COL_TEXT;
    draw_rect_fill(u->ren, x, y, w, h, bg);
    draw_rect_outline(u->ren, x, y, w, h, br);
    int th = u->font_body ? TTF_FontHeight(u->font_body) : 14;
    draw_text_clipped(u, u->font_body, label, x + 6, y + (h - th) / 2, w - 12, fg, 1);
    return enabled && hov && u->clicked;
}

static void draw_input(ui_ctx_t *u, int id, int x, int y, int w, int h,
                       const char *buf, const char *placeholder) {
    int focused = (u->focused_input == id);
    if (u->clicked && pt_in(u->mx, u->my, x, y, w, h)) {
        u->focused_input = id;
        focused = 1;
    }
    draw_rect_fill(u->ren, x, y, w, h, COL_INPUT_BG);
    draw_rect_outline(u->ren, x, y, w, h, focused ? COL_INPUT_FOC : COL_BORDER);
    int th = u->font_body ? TTF_FontHeight(u->font_body) : 14;
    if (buf && *buf) {
        /* Show tail when path exceeds box width */
        const char *show = buf;
        int avail = w - 16;
        if (u->font_body) {
            int tw = 0;
            while (*show) {
                TTF_SizeUTF8(u->font_body, show, &tw, NULL);
                if (tw <= avail) break;
                show++;
            }
        }
        draw_text_clipped(u, u->font_body, show, x + 8, y + (h - th) / 2, avail, COL_TEXT, 0);
        if (focused && u->font_body) {
            int tw = 0;
            TTF_SizeUTF8(u->font_body, show, &tw, NULL);
            int cx = x + 8 + tw + 1;
            if (cx < x + w - 4) {
                set_col(u->ren, COL_ACCENT);
                SDL_RenderDrawLine(u->ren, cx, y + 6, cx, y + h - 6);
            }
        }
    } else if (placeholder) {
        draw_text_clipped(u, u->font_body, placeholder, x + 8, y + (h - th) / 2, w - 16, COL_MUTED, 0);
    }
}

static void draw_badge(ui_ctx_t *u, int x, int y, const char *label, const char *value, int kind) {
    SDL_Color dot = (kind == 1) ? COL_OK : (kind == 2 ? COL_WARN : (kind == 3 ? COL_ERR : COL_MUTED));
    draw_rect_fill(u->ren, x, y + 4, 8, 8, dot);
    draw_text_clipped(u, u->font_small, label, x + 15, y, 165, COL_MUTED, 0);
    draw_text_clipped(u, u->font_small, value, x + 184, y, 660, dot, 0);
}

static void draw_status_footer(ui_ctx_t *u) {
    int fy = u->h - 46;
    draw_rect_fill(u->ren, 0, fy, u->w, 46, COL_CARD_HDR);
    set_col(u->ren, COL_BORDER);
    SDL_RenderDrawLine(u->ren, 0, fy, u->w - 1, fy);

    if (u->prog_active) {
        int bx = 18, by = fy + 8, bw = u->w - 36, bh = 12;
        draw_rect_fill(u->ren, bx, by, bw, bh, COL_INPUT_BG);
        draw_rect_outline(u->ren, bx, by, bw, bh, COL_BORDER);
        int fill = (u->prog_total > 0) ? (bw - 2) * u->prog_done / u->prog_total
                                       : ((u->prog_done * 11) % (bw - 40)) + 20;
        if (fill > bw - 2) fill = bw - 2;
        if (fill < 0) fill = 0;
        draw_rect_fill(u->ren, bx + 1, by + 1, fill, bh - 2, COL_ACCENT);
        char msg[320];
        if (u->prog_total > 0)
            snprintf(msg, sizeof msg, "Importing (%d/%d): %s", u->prog_done, u->prog_total, u->prog_msg);
        else
            snprintf(msg, sizeof msg, "Importing (%d files): %s", u->prog_done, u->prog_msg);
        draw_text_clipped(u, u->font_small, msg, 18, fy + 24, u->w - 36, COL_TEXT, 0);
    } else {
        SDL_Color col = (u->status_kind == 1) ? COL_OK
                        : (u->status_kind == 2 ? COL_WARN
                        : (u->status_kind == 3 ? COL_ERR : COL_MUTED));
        draw_text_clipped(u, u->font_small, u->status_line, 18, fy + 15, u->w - 36, col, 0);
    }
}

static void set_status(ui_ctx_t *u, int kind, const char *msg) {
    u->status_kind = kind;
    snprintf(u->status_line, sizeof u->status_line, "%s", msg ? msg : "");
}

static int save_surface_ppm(SDL_Surface *s, const char *path) {
    if (!s || !path) return -1;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", s->w, s->h);
    uint8_t *row = (uint8_t *)malloc((size_t)s->w * 3u);
    if (!row) { fclose(f); return -1; }
    for (int y = 0; y < s->h; y++) {
        const uint8_t *src = (const uint8_t *)s->pixels + (size_t)y * (size_t)s->pitch;
        for (int x = 0; x < s->w; x++) {
            row[x * 3 + 0] = src[x * 4 + 0];
            row[x * 3 + 1] = src[x * 4 + 1];
            row[x * 3 + 2] = src[x * 4 + 2];
        }
        fwrite(row, 1, (size_t)s->w * 3u, f);
    }
    free(row);
    fclose(f);
    return 0;
}

static void handle_text_edit(char *buf, size_t cap, const SDL_Event *ev) {
    if (ev->type == SDL_TEXTINPUT) {
        size_t cur = strlen(buf);
        size_t add = strlen(ev->text.text);
        if (cur + add + 1 < cap) {
            memcpy(buf + cur, ev->text.text, add + 1);
        }
    } else if (ev->type == SDL_KEYDOWN) {
        SDL_Keycode k = ev->key.keysym.sym;
        SDL_Keymod m = SDL_GetModState();
        if (k == SDLK_BACKSPACE) {
            size_t cur = strlen(buf);
            if (cur > 0) buf[cur - 1] = '\0';
        } else if (k == SDLK_v && (m & (KMOD_CTRL | KMOD_GUI))) {
            char *clip = SDL_GetClipboardText();
            if (clip) {
                for (char *p = clip; *p; p++) {
                    if (*p == '\r' || *p == '\n') { *p = '\0'; break; }
                }
                snprintf(buf, cap, "%s", clip);
                SDL_free(clip);
            }
        } else if (k == SDLK_u && (m & KMOD_CTRL)) {
            buf[0] = '\0';
        }
    }
}

typedef struct {
    ui_ctx_t *u;
    uint32_t last_draw;
} prog_ud_t;

static void gui_progress_cb(int done, int total, const char *msg, void *ud) {
    prog_ud_t *pu = (prog_ud_t *)ud;
    if (!pu || !pu->u) return;
    pu->u->prog_active = 1;
    pu->u->prog_done = done;
    pu->u->prog_total = total;
    snprintf(pu->u->prog_msg, sizeof pu->u->prog_msg, "%s", msg ? msg : "");
    uint32_t now = SDL_GetTicks();
    if (now - pu->last_draw >= 60 || done == total) {
        pu->last_draw = now;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) { /* keep window responsive */ }
        draw_status_footer(pu->u);
        SDL_RenderPresent(pu->u->ren);
    }
}

/* Locate built swgb / swgb_cc executable near launcher or inside build/bin/<target>/ */
static void find_native_binary(const ogb_config_t *cfg, int is_cc, char *out, size_t out_sz) {
    out[0] = '\0';
    const char *explicit_p = is_cc ? cfg->cc_bin : cfg->base_bin;
    if (explicit_p && *explicit_p && file_exists_ok(explicit_p)) {
        snprintf(out, out_sz, "%s", explicit_p);
        return;
    }
#ifdef _WIN32
    const char *name = is_cc ? "swgb_cc.exe" : "swgb.exe";
    const char *tgt  = "win64";
#elif defined(__APPLE__)
    const char *name = is_cc ? "swgb_cc" : "swgb";
    const char *tgt  = "macos";
#elif defined(__i386__)
    const char *name = is_cc ? "swgb_cc" : "swgb";
    const char *tgt  = "linux32";
#else
    const char *name = is_cc ? "swgb_cc" : "swgb";
    const char *tgt  = "linux64";
#endif
    char self_dir[1024] = ".";
    ogb_self_dir(self_dir, sizeof self_dir);

    char cands[6][1200];
    int nc = 0;
    snprintf(cands[nc++], sizeof cands[0], "%s/%s", self_dir, name);
    snprintf(cands[nc++], sizeof cands[0], "%s/build/bin/%s/%s", self_dir, tgt, name);
    snprintf(cands[nc++], sizeof cands[0], "%s/../bin/%s/%s", self_dir, tgt, name);
    if (cfg->repo_dir[0]) {
        snprintf(cands[nc++], sizeof cands[0], "%s/build/bin/%s/%s", cfg->repo_dir, tgt, name);
    }
    snprintf(cands[nc++], sizeof cands[0], "build/bin/%s/%s", tgt, name);
    snprintf(cands[nc++], sizeof cands[0], "./%s", name);
    for (int i = 0; i < nc; i++) {
        if (file_exists_ok(cands[i])) {
            snprintf(out, out_sz, "%.*s", (int)(out_sz - 1), cands[i]);
            return;
        }
    }
}

static void autodetect_repo_dirs(ogb_config_t *cfg) {
    char self_dir[1024] = ".";
    ogb_self_dir(self_dir, sizeof self_dir);
    if (!cfg->repo_dir[0]) {
        char probe[1200];
        snprintf(probe, sizeof probe, "%s/tools/build_game.py", self_dir);
        if (file_exists_ok(probe)) {
            snprintf(cfg->repo_dir, sizeof cfg->repo_dir, "%s", self_dir);
        } else {
            snprintf(probe, sizeof probe, "%s/../../../tools/build_game.py", self_dir);
            if (file_exists_ok(probe)) snprintf(cfg->repo_dir, sizeof cfg->repo_dir, "%.960s/../../..", self_dir);
            else if (file_exists_ok("tools/build_game.py")) snprintf(cfg->repo_dir, sizeof cfg->repo_dir, ".");
        }
    }
    if (!cfg->pcrecomp_dir[0] && cfg->repo_dir[0]) {
        char probe[1200];
        snprintf(probe, sizeof probe, "%s/../pcrecomp/runtime/win32hle/win32hle.h", cfg->repo_dir);
        if (file_exists_ok(probe)) {
            snprintf(cfg->pcrecomp_dir, sizeof cfg->pcrecomp_dir, "%.960s/../pcrecomp", cfg->repo_dir);
        }
    }
}

static int launch_game_process(const char *bin_path, const char *exe_path, const char *game_dir,
                               const ogb_config_t *cfg, char *err, size_t err_sz) {
#ifdef _WIN32
    if (cfg->cd_cue[0]) SetEnvironmentVariableA("HLE_CDAUDIO_PATH", cfg->cd_cue);
    if (cfg->dplay_host[0]) SetEnvironmentVariableA("PCRECOMP_DPLAY_HOST", cfg->dplay_host);
    if (cfg->dplay_port > 0) {
        char pbuf[32];
        snprintf(pbuf, sizeof pbuf, "%d", cfg->dplay_port);
        SetEnvironmentVariableA("PCRECOMP_DPLAY_PORT", pbuf);
    }
    char cmdline[2400];
    snprintf(cmdline, sizeof cmdline, "\"%s\" %s--cdrom SWGB_PLAY \"%s\"",
             bin_path, cfg->fullscreen ? "--fullscreen " : "", exe_path);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    memset(&pi, 0, sizeof pi);
    si.cb = sizeof si;
    if (!CreateProcessA(NULL, cmdline, NULL, NULL, FALSE, 0, NULL, game_dir, &si, &pi)) {
        snprintf(err, err_sz, "CreateProcess failed (error %lu)", (unsigned long)GetLastError());
        return -1;
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return 0;
#else
    pid_t pid = fork();
    if (pid < 0) {
        snprintf(err, err_sz, "fork() failed");
        return -1;
    }
    if (pid == 0) {
        if (game_dir && *game_dir) {
            if (chdir(game_dir) != 0) _exit(126);
        }
        if (cfg->cd_cue[0]) setenv("HLE_CDAUDIO_PATH", cfg->cd_cue, 1);
        if (cfg->dplay_host[0]) setenv("PCRECOMP_DPLAY_HOST", cfg->dplay_host, 1);
        if (cfg->dplay_port > 0) {
            char pbuf[32];
            snprintf(pbuf, sizeof pbuf, "%d", cfg->dplay_port);
            setenv("PCRECOMP_DPLAY_PORT", pbuf, 1);
        }
        char *argv[8];
        int ac = 0;
        argv[ac++] = (char *)bin_path;
        if (cfg->fullscreen) argv[ac++] = (char *)"--fullscreen";
        argv[ac++] = (char *)"--cdrom";
        argv[ac++] = (char *)"SWGB_PLAY";
        argv[ac++] = (char *)exe_path;
        argv[ac] = NULL;
        execv(bin_path, argv);
        _exit(127);
    }
    (void)err;
    (void)err_sz;
    return 0;
#endif
}

static int run_build_from_gui(ui_ctx_t *u, const ogb_config_t *cfg,
                              const ogb_asset_report_t *rep, char *err, size_t err_sz) {
    if (!cfg->repo_dir[0] || !cfg->pcrecomp_dir[0]) {
        snprintf(err, err_sz, "Set both OpenGalacticBattlegrounds repo and pcrecomp checkout paths first");
        return -1;
    }
    char build_py[1200];
    snprintf(build_py, sizeof build_py, "%s/tools/build_game.py", cfg->repo_dir);
    if (!file_exists_ok(build_py)) {
        snprintf(err, err_sz, "Missing %.220s", build_py);
        return -1;
    }
    const char *bexe = (cfg->base_exe[0] && file_exists_ok(cfg->base_exe)) ? cfg->base_exe
                       : (rep->base_exe.status == OGB_EXE_READY_V11 ? rep->base_exe.path : NULL);
    const char *cexe = (cfg->cc_exe[0] && file_exists_ok(cfg->cc_exe)) ? cfg->cc_exe
                       : (rep->cc_exe.status == OGB_EXE_READY_V11 ? rep->cc_exe.path : NULL);
    if (!bexe && !cexe) {
        snprintf(err, err_sz, "Need at least one unwrapped v1.1 exe (Battlegrounds.exe or battlegrounds_x1.exe)");
        return -1;
    }

    char outdir[1200];
    snprintf(outdir, sizeof outdir, "%s/build", cfg->repo_dir);
    set_status(u, 0, "Building native binaries via tools/build_game.py (this may take 1-2 minutes)...");
    u->prog_active = 1;
    u->prog_done = 1;
    u->prog_total = 0;
    snprintf(u->prog_msg, sizeof u->prog_msg, "Lifting and compiling...");
    draw_status_footer(u);
    SDL_RenderPresent(u->ren);

#ifdef _WIN32
    char cmd[4096];
    int n = snprintf(cmd, sizeof cmd, "python -I \"%s\" --pcrecomp \"%s\" -o \"%s\"",
                     build_py, cfg->pcrecomp_dir, outdir);
    if (bexe) n += snprintf(cmd + n, sizeof cmd - (size_t)n, " --base-exe \"%s\"", bexe);
    if (cexe) n += snprintf(cmd + n, sizeof cmd - (size_t)n, " --cc-exe \"%s\"", cexe);
    int rc = system(cmd);
    u->prog_active = 0;
    if (rc != 0) {
        snprintf(err, err_sz, "build_game.py failed (exit %d); check console output", rc);
        return -1;
    }
    return 0;
#else
    pid_t pid = fork();
    if (pid < 0) {
        u->prog_active = 0;
        snprintf(err, err_sz, "fork() failed");
        return -1;
    }
    if (pid == 0) {
        char *argv[16];
        int ac = 0;
        argv[ac++] = (char *)"python3";
        argv[ac++] = (char *)"-I";
        argv[ac++] = build_py;
        argv[ac++] = (char *)"--pcrecomp";
        argv[ac++] = (char *)cfg->pcrecomp_dir;
        argv[ac++] = (char *)"-o";
        argv[ac++] = outdir;
        if (bexe) { argv[ac++] = (char *)"--base-exe"; argv[ac++] = (char *)bexe; }
        if (cexe) { argv[ac++] = (char *)"--cc-exe"; argv[ac++] = (char *)cexe; }
        argv[ac] = NULL;
        execvp("python3", argv);
        _exit(127);
    }
    int status = 0;
    for (;;) {
        pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid) break;
        if (w < 0) break;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) { }
        u->prog_done++;
        draw_status_footer(u);
        SDL_RenderPresent(u->ren);
        SDL_Delay(50);
    }
    u->prog_active = 0;
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        snprintf(err, err_sz, "build_game.py failed (exit %d)", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        return -1;
    }
    return 0;
#endif
}

/* ============================================================================
 * 1. Built-in First-Run Asset & ISO Setup Dialog (for swgb_host)
 * ============================================================================ */

int ogb_gui_run_setup(ogb_config_t *cfg, int is_cc, const char *dump_ppm) {
    ui_ctx_t u;
    const char *title = is_cc
        ? "Star Wars: Galactic Battlegrounds: Clone Campaigns - Asset Setup"
        : "Star Wars: Galactic Battlegrounds - Asset Setup";
    int headless = (dump_ppm != NULL);
    if (ui_init(&u, title, 820, 520, headless) != 0) return -1;

    if (!cfg->game_dir[0]) {
        ogb_autodetect_install(cfg->game_dir, sizeof cfg->game_dir);
    }
    ogb_asset_report_t rep;
    ogb_inspect_dir(cfg->game_dir, cfg->cd_cue, &rep);
    set_status(&u, 0, "Select your retail/Steam/GOG install folder or import a retail ISO / BIN+CUE.");

    int running = 1;
    int launched = 0;
    while (running) {
        u.clicked = 0;
        if (!headless) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_QUIT) { running = 0; break; }
                if (ev.type == SDL_MOUSEMOTION) { u.mx = ev.motion.x; u.my = ev.motion.y; }
                if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
                    u.mx = ev.button.x; u.my = ev.button.y; u.clicked = 1;
                }
                if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE) {
                    running = 0; break;
                }
                if (u.focused_input == 0 && (ev.type == SDL_TEXTINPUT || ev.type == SDL_KEYDOWN)) {
                    handle_text_edit(cfg->game_dir, sizeof cfg->game_dir, &ev);
                    ogb_inspect_dir(cfg->game_dir, cfg->cd_cue, &rep);
                }
            }
        }

        draw_rect_fill(u.ren, 0, 0, u.w, u.h, COL_BG);
        draw_text_clipped(&u, u.font_title,
                          is_cc ? "Galactic Battlegrounds: Clone Campaigns" : "Star Wars: Galactic Battlegrounds",
                          20, 16, u.w - 40, COL_TEXT, 0);
        draw_text_clipped(&u, u.font_small,
                          "Bring your own copy: choose your installed Game folder or import a retail disc image (.iso / .cue / .bin).",
                          20, 44, u.w - 40, COL_MUTED, 0);

        /* Card 1: Source selection */
        draw_card(&u, 20, 74, u.w - 40, 142, "1. Game Data Folder or Retail Disc Image");
        draw_text_clipped(&u, u.font_small, "Game folder (Steam, GOG, retail install, or extracted ISO destination):",
                          34, 110, u.w - 70, COL_MUTED, 0);
        draw_input(&u, 0, 34, 130, u.w - 68, 30, cfg->game_dir,
                   "Type/paste path or click Select Install Folder / Import ISO...");

        if (draw_button(&u, 34, 170, 185, 34, "Select Install Folder...", 0, 1)) {
            char picked[1024] = "";
            ogb_pick_result_t pr = ogb_pick_folder("Select Galactic Battlegrounds Folder",
                                                   cfg->game_dir, picked, sizeof picked);
            if (pr == OGB_PICK_OK) {
                ogb_inspect_dir(picked, cfg->cd_cue, &rep);
                if (rep.has_installshield_cab && !rep.has_base_data) {
                    char dest[1024], err[256] = "";
                    ogb_default_data_dir(dest, sizeof dest);
                    prog_ud_t pu = { &u, 0 };
                    int n = ogb_import_folder(picked, dest, gui_progress_cb, &pu, err, sizeof err);
                    u.prog_active = 0;
                    if (n >= 0) {
                        snprintf(cfg->game_dir, sizeof cfg->game_dir, "%s", dest);
                        ogb_inspect_dir(cfg->game_dir, cfg->cd_cue, &rep);
                        char msg[256];
                        snprintf(msg, sizeof msg, "Extracted %d files from retail disc folder into %.180s", n, dest);
                        set_status(&u, 1, msg);
                    } else {
                        set_status(&u, 3, err);
                    }
                } else {
                    snprintf(cfg->game_dir, sizeof cfg->game_dir, "%s", rep.resolved_dir);
                    set_status(&u, (rep.has_base_data || rep.has_cc_data) ? 1 : 2,
                               (rep.has_base_data || rep.has_cc_data)
                               ? "Game folder verified." : "Folder selected, but Data/GENIE.DAT was not found.");
                }
            } else if (pr == OGB_PICK_UNAVAILABLE) {
                u.focused_input = 0;
                set_status(&u, 2, "Native dialog unavailable; type or paste the folder path above.");
            }
        }

        if (draw_button(&u, 229, 170, 215, 34, "Import Retail ISO / BIN+CUE...", 0, 1)) {
            char iso[1024] = "";
            ogb_pick_result_t pr = ogb_pick_disc_image("Select Retail ISO / CUE / BIN",
                                                       cfg->game_dir, iso, sizeof iso);
            if (pr == OGB_PICK_OK) {
                char dest[1024];
                if (cfg->game_dir[0]) snprintf(dest, sizeof dest, "%s", cfg->game_dir);
                else ogb_default_data_dir(dest, sizeof dest);
                char cue[1024] = "", err[256] = "";
                prog_ud_t pu = { &u, 0 };
                int n = ogb_import_iso(iso, dest, cue, sizeof cue, gui_progress_cb, &pu, err, sizeof err);
                u.prog_active = 0;
                if (n >= 0) {
                    snprintf(cfg->game_dir, sizeof cfg->game_dir, "%s", dest);
                    if (cue[0]) snprintf(cfg->cd_cue, sizeof cfg->cd_cue, "%s", cue);
                    ogb_inspect_dir(cfg->game_dir, cfg->cd_cue, &rep);
                    char msg[256];
                    snprintf(msg, sizeof msg, "Imported %d files from disc image into %.180s", n, dest);
                    set_status(&u, 1, msg);
                } else {
                    set_status(&u, 3, err);
                }
            } else if (pr == OGB_PICK_UNAVAILABLE) {
                u.focused_input = 0;
                set_status(&u, 2, "Native dialog unavailable; use ogb-launcher --import-iso <file>.");
            }
        }

        if (draw_button(&u, 454, 170, 150, 34, "Auto-Detect", 0, 1)) {
            char found[1024] = "";
            if (ogb_autodetect_install(found, sizeof found)) {
                snprintf(cfg->game_dir, sizeof cfg->game_dir, "%s", found);
                ogb_inspect_dir(cfg->game_dir, cfg->cd_cue, &rep);
                set_status(&u, 1, "Found existing Galactic Battlegrounds installation.");
            } else {
                set_status(&u, 2, "No Steam/GOG/Retail install auto-detected; pick folder or ISO.");
            }
        }

        if (draw_button(&u, 614, 170, 172, 34, "Refresh Check", 0, 1)) {
            ogb_inspect_dir(cfg->game_dir, cfg->cd_cue, &rep);
            set_status(&u, 0, "Re-checked game folder.");
        }

        /* Card 2: Asset verification */
        draw_card(&u, 20, 232, u.w - 40, 176, "2. Asset Verification");
        const ogb_exe_info_t *want_exe = is_cc ? &rep.cc_exe : &rep.base_exe;
        const char *explicit_exe = is_cc ? cfg->cc_exe : cfg->base_exe;
        ogb_exe_info_t exp_info;
        if (explicit_exe && *explicit_exe) {
            ogb_inspect_exe(explicit_exe, is_cc, &exp_info);
            if (exp_info.status == OGB_EXE_READY_V11 || exp_info.status == OGB_EXE_OTHER_VERSION) {
                want_exe = &exp_info;
            }
        }
        int data_ok = is_cc ? (rep.has_base_data && rep.has_cc_data) : rep.has_base_data;
        int exe_ok = (want_exe->status == OGB_EXE_READY_V11 || want_exe->status == OGB_EXE_OTHER_VERSION);

        draw_badge(&u, 36, 272, "Base Game Data:",
                   rep.has_base_data ? "Found (Data/GENIE.DAT + language.dll)" : "Missing (Data/GENIE.DAT + language.dll)",
                   rep.has_base_data ? 1 : 3);
        draw_badge(&u, 36, 296, "Clone Campaigns Data:",
                   rep.has_cc_data ? "Found (Data/genie_x1.dat + language_x1.dll)" : "Not present (optional for base game)",
                   rep.has_cc_data ? 1 : (is_cc ? 3 : 0));
        draw_badge(&u, 36, 320, is_cc ? "battlegrounds_x1.exe:" : "Battlegrounds.exe:",
                   want_exe->note[0] ? want_exe->note : ogb_exe_status_str(want_exe->status),
                   want_exe->status == OGB_EXE_READY_V11 ? 1
                   : (want_exe->status == OGB_EXE_STEAMSTUB ? 2
                   : (want_exe->status == OGB_EXE_OTHER_VERSION ? 2 : 3)));
        draw_badge(&u, 36, 344, "Sound & Music:",
                   rep.has_sound ? rep.music_note : "Sound/ directory not found",
                   (rep.has_sound && (rep.has_music_ogg || rep.has_cd_cue)) ? 1 : 2);
        draw_text_clipped(&u, u.font_small,
                          "Note: Steam copies wrap the exe in SteamStub (.bind). Select an unwrapped v1.1 exe if needed.",
                          36, 376, u.w - 72, COL_MUTED, 0);

        /* Action buttons */
        if (draw_button(&u, 20, 424, 210, 36, "Select Unwrapped Exe...", 0, 1)) {
            char ep[1024] = "";
            if (ogb_pick_exe("Select Unwrapped v1.1 Executable", cfg->game_dir, ep, sizeof ep) == OGB_PICK_OK) {
                if (is_cc) snprintf(cfg->cc_exe, sizeof cfg->cc_exe, "%s", ep);
                else snprintf(cfg->base_exe, sizeof cfg->base_exe, "%s", ep);
                set_status(&u, 1, "Updated explicit executable path.");
            }
        }
        if (draw_button(&u, u.w - 310, 424, 175, 36, "Launch Game", 1, data_ok && exe_ok)) {
            snprintf(cfg->game_dir, sizeof cfg->game_dir, "%s", rep.resolved_dir);
            ogb_config_save(cfg, NULL);
            launched = 1;
            running = 0;
        }
        if (draw_button(&u, u.w - 125, 424, 105, 36, "Quit", 0, 1)) {
            running = 0;
        }

        draw_status_footer(&u);
        SDL_RenderPresent(u.ren);

        if (headless) {
            save_surface_ppm(u.sw_surf, dump_ppm);
            break;
        }
        SDL_Delay(16);
    }

    ui_shutdown(&u);
    return launched;
}

/* ============================================================================
 * 2. Standalone Clean-Room Launcher, Asset Importer & Builder GUI
 * ============================================================================ */

int ogb_gui_run_launcher(ogb_config_t *cfg, const char *dump_ppm) {
    ui_ctx_t u;
    int headless = (dump_ppm != NULL);
    if (ui_init(&u, "OpenGalacticBattlegrounds Launcher", 920, 660, headless) != 0) return 1;

    autodetect_repo_dirs(cfg);
    if (!cfg->game_dir[0]) {
        ogb_autodetect_install(cfg->game_dir, sizeof cfg->game_dir);
    }
    ogb_asset_report_t rep;
    ogb_inspect_dir(cfg->game_dir, cfg->cd_cue, &rep);

    char base_bin[1024] = "", cc_bin[1024] = "";
    find_native_binary(cfg, 0, base_bin, sizeof base_bin);
    find_native_binary(cfg, 1, cc_bin, sizeof cc_bin);

    char port_buf[16];
    snprintf(port_buf, sizeof port_buf, "%d", cfg->dplay_port > 0 ? cfg->dplay_port : 47700);
    set_status(&u, 0, "Clean-room launcher: select your retail install folder or ISO, build locally if needed, and play.");

    int running = 1;
    while (running) {
        u.clicked = 0;
        if (!headless) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_QUIT) { running = 0; break; }
                if (ev.type == SDL_MOUSEMOTION) { u.mx = ev.motion.x; u.my = ev.motion.y; }
                if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
                    u.mx = ev.button.x; u.my = ev.button.y; u.clicked = 1;
                }
                if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE) {
                    running = 0; break;
                }
                if (ev.type == SDL_TEXTINPUT || ev.type == SDL_KEYDOWN) {
                    if (u.focused_input == 0) {
                        handle_text_edit(cfg->game_dir, sizeof cfg->game_dir, &ev);
                        ogb_inspect_dir(cfg->game_dir, cfg->cd_cue, &rep);
                    } else if (u.focused_input == 1) {
                        handle_text_edit(cfg->pcrecomp_dir, sizeof cfg->pcrecomp_dir, &ev);
                    } else if (u.focused_input == 2) {
                        handle_text_edit(cfg->dplay_host, sizeof cfg->dplay_host, &ev);
                    } else if (u.focused_input == 3) {
                        handle_text_edit(port_buf, sizeof port_buf, &ev);
                        int p = atoi(port_buf);
                        if (p > 0 && p < 65536) cfg->dplay_port = p;
                    }
                }
            }
        }

        draw_rect_fill(u.ren, 0, 0, u.w, u.h, COL_BG);
        draw_text_clipped(&u, u.font_title, "OpenGalacticBattlegrounds", 20, 14, 520, COL_TEXT, 0);
        draw_text_clipped(&u, u.font_small,
                          "Bring-your-own-copy setup, ISO/CAB asset importer, local builder, and launcher",
                          20, 42, u.w - 40, COL_MUTED, 0);

        /* ---- Card 1: Retail Folder / ISO Assets ---- */
        draw_card(&u, 20, 68, u.w - 40, 244, "1. Game Assets (Retail Install Folder, Steam/GOG, or Retail ISO / BIN+CUE)");
        draw_text_clipped(&u, u.font_small, "Game folder:", 34, 106, 95, COL_MUTED, 0);
        draw_input(&u, 0, 128, 100, u.w - 162, 28, cfg->game_dir,
                   "Select install folder or import a retail .iso / .cue / .bin...");

        if (draw_button(&u, 34, 138, 178, 32, "Select Install Folder...", 0, 1)) {
            char picked[1024] = "";
            ogb_pick_result_t pr = ogb_pick_folder("Select Galactic Battlegrounds Folder",
                                                   cfg->game_dir, picked, sizeof picked);
            if (pr == OGB_PICK_OK) {
                ogb_inspect_dir(picked, cfg->cd_cue, &rep);
                if (rep.has_installshield_cab && !rep.has_base_data) {
                    char dest[1024], err[256] = "";
                    ogb_default_data_dir(dest, sizeof dest);
                    prog_ud_t pu = { &u, 0 };
                    int n = ogb_import_folder(picked, dest, gui_progress_cb, &pu, err, sizeof err);
                    u.prog_active = 0;
                    if (n >= 0) {
                        snprintf(cfg->game_dir, sizeof cfg->game_dir, "%s", dest);
                        ogb_inspect_dir(cfg->game_dir, cfg->cd_cue, &rep);
                        ogb_config_save(cfg, NULL);
                        set_status(&u, 1, "Extracted retail InstallShield assets to user data directory.");
                    } else set_status(&u, 3, err);
                } else {
                    snprintf(cfg->game_dir, sizeof cfg->game_dir, "%s", rep.resolved_dir);
                    ogb_config_save(cfg, NULL);
                    set_status(&u, (rep.has_base_data || rep.has_cc_data) ? 1 : 2,
                               (rep.has_base_data || rep.has_cc_data)
                               ? "Game install folder saved and verified."
                               : "Folder selected (missing Data/GENIE.DAT).");
                }
            } else if (pr == OGB_PICK_UNAVAILABLE) {
                u.focused_input = 0;
                set_status(&u, 2, "Native dialog unavailable; type or paste the path above.");
            }
        }

        if (draw_button(&u, 222, 138, 210, 32, "Import Retail ISO / BIN+CUE...", 0, 1)) {
            char iso[1024] = "";
            ogb_pick_result_t pr = ogb_pick_disc_image("Select Retail ISO / BIN / CUE",
                                                       cfg->game_dir, iso, sizeof iso);
            if (pr == OGB_PICK_OK) {
                char dest[1024];
                if (cfg->game_dir[0]) snprintf(dest, sizeof dest, "%s", cfg->game_dir);
                else ogb_default_data_dir(dest, sizeof dest);
                char cue[1024] = "", err[256] = "";
                prog_ud_t pu = { &u, 0 };
                int n = ogb_import_iso(iso, dest, cue, sizeof cue, gui_progress_cb, &pu, err, sizeof err);
                u.prog_active = 0;
                if (n >= 0) {
                    snprintf(cfg->game_dir, sizeof cfg->game_dir, "%s", dest);
                    if (cue[0]) snprintf(cfg->cd_cue, sizeof cfg->cd_cue, "%s", cue);
                    ogb_inspect_dir(cfg->game_dir, cfg->cd_cue, &rep);
                    ogb_config_save(cfg, NULL);
                    char msg[256];
                    snprintf(msg, sizeof msg, "Imported %d files from disc image into %.180s", n, dest);
                    set_status(&u, 1, msg);
                } else {
                    set_status(&u, 3, err);
                }
            } else if (pr == OGB_PICK_UNAVAILABLE) {
                u.focused_input = 0;
                set_status(&u, 2, "Native dialog unavailable; use --import-iso <file> on CLI.");
            }
        }

        if (draw_button(&u, 442, 138, 172, 32, "Select Unwrapped Exe...", 0, 1)) {
            char ep[1024] = "";
            if (ogb_pick_exe("Select Unwrapped v1.1 Exe", cfg->game_dir, ep, sizeof ep) == OGB_PICK_OK) {
                ogb_exe_info_t chk;
                ogb_inspect_exe(ep, 1, &chk);
                if (chk.timestamp == 0x3CF57142u || strstr(ep, "_x1") || strstr(ep, "_X1")) {
                    snprintf(cfg->cc_exe, sizeof cfg->cc_exe, "%s", ep);
                    set_status(&u, 1, "Saved unwrapped Clone Campaigns executable path.");
                } else {
                    snprintf(cfg->base_exe, sizeof cfg->base_exe, "%s", ep);
                    set_status(&u, 1, "Saved unwrapped Battlegrounds.exe path.");
                }
                ogb_config_save(cfg, NULL);
            }
        }

        if (draw_button(&u, 624, 138, 128, 32, "Auto-Detect", 0, 1)) {
            char found[1024] = "";
            if (ogb_autodetect_install(found, sizeof found)) {
                snprintf(cfg->game_dir, sizeof cfg->game_dir, "%s", found);
                ogb_inspect_dir(cfg->game_dir, cfg->cd_cue, &rep);
                ogb_config_save(cfg, NULL);
                set_status(&u, 1, "Auto-detected existing installation.");
            } else {
                set_status(&u, 2, "No installation auto-detected; pick folder or ISO.");
            }
        }

        if (draw_button(&u, 762, 138, 124, 32, "Re-Check", 0, 1)) {
            ogb_inspect_dir(cfg->game_dir, cfg->cd_cue, &rep);
            find_native_binary(cfg, 0, base_bin, sizeof base_bin);
            find_native_binary(cfg, 1, cc_bin, sizeof cc_bin);
            set_status(&u, 0, "Refreshed asset and binary status.");
        }

        /* Live badges */
        ogb_exe_info_t b_info = rep.base_exe;
        if (cfg->base_exe[0] && file_exists_ok(cfg->base_exe)) ogb_inspect_exe(cfg->base_exe, 0, &b_info);
        ogb_exe_info_t c_info = rep.cc_exe;
        if (cfg->cc_exe[0] && file_exists_ok(cfg->cc_exe)) ogb_inspect_exe(cfg->cc_exe, 1, &c_info);

        draw_badge(&u, 36, 184, "Base Game Data:",
                   rep.has_base_data ? "Ready (Data/GENIE.DAT + language.dll)" : "Missing",
                   rep.has_base_data ? 1 : 3);
        draw_badge(&u, 36, 208, "Clone Campaigns Data:",
                   rep.has_cc_data ? "Ready (Data/genie_x1.dat + language_x1.dll)" : "Not installed",
                   rep.has_cc_data ? 1 : 0);
        draw_badge(&u, 36, 232, "Battlegrounds.exe:",
                   b_info.note[0] ? b_info.note : ogb_exe_status_str(b_info.status),
                   b_info.status == OGB_EXE_READY_V11 ? 1 : (b_info.status == OGB_EXE_STEAMSTUB ? 2 : 3));
        draw_badge(&u, 36, 256, "battlegrounds_x1.exe:",
                   c_info.note[0] ? c_info.note : ogb_exe_status_str(c_info.status),
                   c_info.status == OGB_EXE_READY_V11 ? 1 : (c_info.status == OGB_EXE_STEAMSTUB ? 2 : 0));
        draw_badge(&u, 36, 280, "Audio & Music:",
                   rep.has_sound ? rep.music_note : "Sound/ not found",
                   (rep.has_sound && (rep.has_music_ogg || rep.has_cd_cue)) ? 1 : 2);

        /* ---- Card 2: Local Native Build ---- */
        draw_card(&u, 20, 326, u.w - 40, 128, "2. Native Binaries (Built Locally from Your Own Copy)");
        draw_text_clipped(&u, u.font_small, "pcrecomp fork:", 34, 366, 100, COL_MUTED, 0);
        draw_input(&u, 1, 134, 360, u.w - 310, 28, cfg->pcrecomp_dir,
                   "Path to CodaLilitari/pcrecomp (pef-tools branch)...");
        if (draw_button(&u, u.w - 166, 360, 132, 28, "Browse...", 0, 1)) {
            char picked[1024] = "";
            if (ogb_pick_folder("Select pcrecomp (pef-tools) Directory",
                                cfg->pcrecomp_dir, picked, sizeof picked) == OGB_PICK_OK) {
                snprintf(cfg->pcrecomp_dir, sizeof cfg->pcrecomp_dir, "%s", picked);
                ogb_config_save(cfg, NULL);
            }
        }

        draw_badge(&u, 36, 400, "Built Binaries:",
                   (base_bin[0] && cc_bin[0]) ? "Base (swgb) + Clone Campaigns (swgb_cc) ready"
                   : (base_bin[0] ? "Base (swgb) ready; Clone Campaigns not built"
                   : (cc_bin[0] ? "Clone Campaigns (swgb_cc) ready"
                   : "Not built yet - click Build Native Binaries")),
                   (base_bin[0] || cc_bin[0]) ? 1 : 2);

        int can_build = (b_info.status == OGB_EXE_READY_V11 || c_info.status == OGB_EXE_READY_V11)
                        && cfg->pcrecomp_dir[0] && cfg->repo_dir[0];
        if (draw_button(&u, u.w - 236, 396, 202, 34, "Build Native Binaries", 0, can_build)) {
            char berr[256] = "";
            ogb_config_save(cfg, NULL);
            if (run_build_from_gui(&u, cfg, &rep, berr, sizeof berr) == 0) {
                find_native_binary(cfg, 0, base_bin, sizeof base_bin);
                find_native_binary(cfg, 1, cc_bin, sizeof cc_bin);
                set_status(&u, 1, "Native build completed! Ready to play.");
            } else {
                set_status(&u, 3, berr);
            }
        }

        /* ---- Card 3: Play & LAN Multiplayer ---- */
        draw_card(&u, 20, 468, u.w - 40, 132, "3. Launch & LAN Multiplayer");
        draw_text_clipped(&u, u.font_small, "LAN Host IP:", 34, 512, 85, COL_MUTED, 0);
        draw_input(&u, 2, 122, 506, 220, 28, cfg->dplay_host, "Optional (e.g. 192.168.1.10)");
        draw_text_clipped(&u, u.font_small, "Port:", 356, 512, 40, COL_MUTED, 0);
        draw_input(&u, 3, 396, 506, 86, 28, port_buf, "47700");

        if (draw_button(&u, 498, 506, 160, 28,
                        cfg->fullscreen ? "Display: Fullscreen" : "Display: Windowed", 0, 1)) {
            cfg->fullscreen = !cfg->fullscreen;
            ogb_config_save(cfg, NULL);
        }

        int play_base_ok = (base_bin[0] && rep.has_base_data &&
                            (b_info.status == OGB_EXE_READY_V11 || b_info.status == OGB_EXE_OTHER_VERSION));
        int play_cc_ok   = (cc_bin[0] && rep.has_base_data && rep.has_cc_data &&
                            (c_info.status == OGB_EXE_READY_V11 || c_info.status == OGB_EXE_OTHER_VERSION));

        if (draw_button(&u, 34, 548, 280, 38, "Play Galactic Battlegrounds", 1, play_base_ok)) {
            char lerr[256] = "";
            cfg->last_variant = 0;
            ogb_config_save(cfg, NULL);
            if (launch_game_process(base_bin, b_info.path, rep.resolved_dir, cfg, lerr, sizeof lerr) == 0) {
                set_status(&u, 1, "Launched Star Wars: Galactic Battlegrounds.");
            } else set_status(&u, 3, lerr);
        }
        if (draw_button(&u, 326, 548, 280, 38, "Play Clone Campaigns", 1, play_cc_ok)) {
            char lerr[256] = "";
            cfg->last_variant = 1;
            ogb_config_save(cfg, NULL);
            if (launch_game_process(cc_bin, c_info.path, rep.resolved_dir, cfg, lerr, sizeof lerr) == 0) {
                set_status(&u, 1, "Launched Star Wars: Galactic Battlegrounds: Clone Campaigns.");
            } else set_status(&u, 3, lerr);
        }
        if (draw_button(&u, u.w - 134, 548, 100, 38, "Quit", 0, 1)) {
            ogb_config_save(cfg, NULL);
            running = 0;
        }

        draw_status_footer(&u);
        SDL_RenderPresent(u.ren);

        if (headless) {
            save_surface_ppm(u.sw_surf, dump_ppm);
            break;
        }
        SDL_Delay(16);
    }

    ui_shutdown(&u);
    return 0;
}
