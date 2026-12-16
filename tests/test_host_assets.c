/*
 * test_host_assets.c - Synthetic unit tests for host/ogb_inflate.c,
 * host/ogb_config.c, and host/ogb_assets.c (zero game material).
 */
#define _GNU_SOURCE
#include "ogb_assets.h"
#include "ogb_config.h"
#include "ogb_inflate.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_inflate_stored_and_fixed(void) {
    /* Stored block: BFINAL=1, BTYPE=00 (0x01), LEN=5, NLEN=0xFFFA, "HELLO" */
    static const uint8_t stored[] = { 0x01, 0x05, 0x00, 0xFA, 0xFF, 'H', 'E', 'L', 'L', 'O' };
    uint8_t out[64];
    size_t got = 0, cons = 0;
    assert(ogb_inflate_raw(stored, sizeof stored, out, sizeof out, &got, &cons) == 0);
    assert(got == 5 && memcmp(out, "HELLO", 5) == 0);
    assert(cons == sizeof stored);

    /* Zlib wrapper around the same stored block */
    uint32_t ad = ogb_adler32((const uint8_t *)"HELLO", 5);
    uint8_t zbuf[sizeof stored + 6];
    zbuf[0] = 0x78; zbuf[1] = 0x01;
    memcpy(zbuf + 2, stored, sizeof stored);
    zbuf[2 + sizeof stored + 0] = (uint8_t)(ad >> 24);
    zbuf[2 + sizeof stored + 1] = (uint8_t)(ad >> 16);
    zbuf[2 + sizeof stored + 2] = (uint8_t)(ad >> 8);
    zbuf[2 + sizeof stored + 3] = (uint8_t)(ad & 0xFF);
    assert(ogb_inflate_zlib(zbuf, sizeof zbuf, out, sizeof out, &got) == 0);
    assert(got == 5 && memcmp(out, "HELLO", 5) == 0);

    /* Corrupt Adler-32 must fail */
    zbuf[sizeof zbuf - 1] ^= 0xFF;
    assert(ogb_inflate_zlib(zbuf, sizeof zbuf, out, sizeof out, &got) != 0);

    /* Buffer too small must return -2 */
    assert(ogb_inflate_raw(stored, sizeof stored, out, 3, &got, NULL) == -2);
}

static void test_config_roundtrip(const char *tmp_dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/sub/test_cfg.ini", tmp_dir);
    ogb_config_t a, b;
    ogb_config_defaults(&a);
    snprintf(a.game_dir, sizeof a.game_dir, "%s/Game", tmp_dir);
    snprintf(a.cd_cue, sizeof a.cd_cue, "%s/disc2.cue", tmp_dir);
    snprintf(a.dplay_host, sizeof a.dplay_host, "192.168.1.42");
    a.dplay_port = 47777;
    a.fullscreen = 1;
    a.last_variant = 1;
    assert(ogb_config_save(&a, path) == 0);

    assert(ogb_config_load(&b, path) == 0);
    assert(strcmp(b.game_dir, a.game_dir) == 0);
    assert(strcmp(b.cd_cue, a.cd_cue) == 0);
    assert(strcmp(b.dplay_host, "192.168.1.42") == 0);
    assert(b.dplay_port == 47777);
    assert(b.fullscreen == 1);
    assert(b.last_variant == 1);
}

static void test_pe_inspection(const char *tmp_dir) {
    /* Write 3 synthetic PE32 files: base v1.1, SteamStub .bind, other version */
    struct { const char *name; uint32_t ts; const char *sec; int variant; ogb_exe_status_t want; } cases[] = {
        { "base_ok.exe",   0x3C03FD69u, ".text", 0, OGB_EXE_READY_V11 },
        { "cc_ok.exe",     0x3CF57142u, ".text", 1, OGB_EXE_READY_V11 },
        { "steam_drm.exe", 0x3C03FD69u, ".bind", 0, OGB_EXE_STEAMSTUB },
        { "v10_old.exe",   0x3BFFFFFFu, ".text", 0, OGB_EXE_OTHER_VERSION },
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
        uint8_t pe[512];
        memset(pe, 0, sizeof pe);
        pe[0] = 'M'; pe[1] = 'Z';
        pe[0x3C] = 0x80;
        memcpy(pe + 0x80, "PE\0\0", 4);
        pe[0x84] = 0x4C; pe[0x85] = 0x01; /* i386 */
        pe[0x86] = 1;                     /* 1 section */
        uint32_t ts = cases[i].ts;
        pe[0x88] = (uint8_t)(ts & 0xFF);
        pe[0x89] = (uint8_t)((ts >> 8) & 0xFF);
        pe[0x8A] = (uint8_t)((ts >> 16) & 0xFF);
        pe[0x8B] = (uint8_t)((ts >> 24) & 0xFF);
        pe[0x94] = 0xE0; /* SizeOfOptionalHeader = 224 */
        memcpy(pe + 0x80 + 24 + 0xE0, cases[i].sec, strlen(cases[i].sec));

        char p[1024];
        snprintf(p, sizeof p, "%s/%s", tmp_dir, cases[i].name);
        FILE *f = fopen(p, "wb");
        assert(f != NULL);
        assert(fwrite(pe, 1, sizeof pe, f) == sizeof pe);
        fclose(f);

        ogb_exe_info_t info;
        ogb_inspect_exe(p, cases[i].variant, &info);
        assert(info.status == cases[i].want);
    }
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <temp-dir>\n", argv[0]);
        return 2;
    }
    const char *tmp = argv[1];
    assert(ogb_mkdir_p(tmp) == 0);
    test_inflate_stored_and_fixed();
    test_config_roundtrip(tmp);
    test_pe_inspection(tmp);
    printf("test_host_assets: OK\n");
    return 0;
}
