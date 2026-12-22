/*
 * ogb_inflate.c - Clean-room RFC 1951 raw-deflate and RFC 1950 zlib inflate.
 *
 * Written from scratch for OpenGalacticBattlegrounds so InstallShield CAB
 * extraction compiles identically on Linux (32/64-bit), Windows (MinGW/UCRT64),
 * and macOS with zero external library dependencies.
 */
#include "ogb_inflate.h"
#include <string.h>

#define MAXBITS  15
#define MAXLCODES 288
#define MAXDCODES 30
#define MAXCODES (MAXLCODES + MAXDCODES)

typedef struct {
    const uint8_t *in;
    size_t in_len;
    size_t in_pos;
    uint32_t bitbuf;
    int bitcnt;
    uint8_t *out;
    size_t out_cap;
    size_t out_pos;
} inf_state_t;

typedef struct {
    uint16_t count[MAXBITS + 1];
    uint16_t symbol[MAXCODES];
} huff_t;

static int bits(inf_state_t *s, int need, uint32_t *val) {
    uint32_t buf = s->bitbuf;
    int cnt = s->bitcnt;
    while (cnt < need) {
        if (s->in_pos >= s->in_len) return -1;
        buf |= (uint32_t)s->in[s->in_pos++] << cnt;
        cnt += 8;
    }
    *val = buf & ((1u << need) - 1u);
    s->bitbuf = buf >> need;
    s->bitcnt = cnt - need;
    return 0;
}

static int build_huff(huff_t *h, const uint8_t *lengths, int n) {
    uint16_t offs[MAXBITS + 1];
    int left = 1;
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++) {
        if (lengths[i] > MAXBITS) return -1;
        h->count[lengths[i]]++;
    }
    if (h->count[0] == n) return 0; /* empty table allowed for unused dist tree */
    for (int len = 1; len <= MAXBITS; len++) {
        left <<= 1;
        left -= (int)h->count[len];
        if (left < 0) return -1; /* oversubscribed */
    }
    offs[1] = 0;
    for (int len = 1; len < MAXBITS; len++) {
        offs[len + 1] = (uint16_t)(offs[len] + h->count[len]);
    }
    for (int sym = 0; sym < n; sym++) {
        if (lengths[sym] != 0) {
            h->symbol[offs[lengths[sym]]++] = (uint16_t)sym;
        }
    }
    return left; /* 0 = complete, >0 = incomplete (single-code dist tree ok) */
}

static int decode_sym(inf_state_t *s, const huff_t *h, int *sym_out) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= MAXBITS; len++) {
        uint32_t b = 0;
        if (bits(s, 1, &b) != 0) return -1;
        code |= (int)b;
        int count = (int)h->count[len];
        if (code - count < first) {
            *sym_out = (int)h->symbol[index + (code - first)];
            return 0;
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

static int inflate_stored(inf_state_t *s) {
    /* Discard partial byte */
    s->bitbuf = 0;
    s->bitcnt = 0;
    if (s->in_pos + 4 > s->in_len) return -1;
    uint16_t len  = (uint16_t)(s->in[s->in_pos] | ((uint16_t)s->in[s->in_pos + 1] << 8));
    uint16_t nlen = (uint16_t)(s->in[s->in_pos + 2] | ((uint16_t)s->in[s->in_pos + 3] << 8));
    s->in_pos += 4;
    if ((uint16_t)(len ^ 0xFFFFu) != nlen) return -1;
    if (s->in_pos + len > s->in_len) return -1;
    if (s->out_pos + len > s->out_cap) return -2;
    if (len > 0) {
        memcpy(s->out + s->out_pos, s->in + s->in_pos, len);
        s->in_pos += len;
        s->out_pos += len;
    }
    return 0;
}

static int inflate_codes(inf_state_t *s, const huff_t *lencode, const huff_t *distcode) {
    static const uint16_t len_base[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const uint8_t len_extra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const uint16_t dist_base[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
        8193, 12289, 16385, 24577
    };
    static const uint8_t dist_extra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };

    for (;;) {
        int sym = 0;
        if (decode_sym(s, lencode, &sym) != 0) return -1;
        if (sym < 256) {
            if (s->out_pos >= s->out_cap) return -2;
            s->out[s->out_pos++] = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            int lidx = sym - 257;
            if (lidx < 0 || lidx >= 29) return -1;
            uint32_t ex = 0;
            if (len_extra[lidx] && bits(s, len_extra[lidx], &ex) != 0) return -1;
            size_t match_len = (size_t)len_base[lidx] + (size_t)ex;

            int dsym = 0;
            if (decode_sym(s, distcode, &dsym) != 0) return -1;
            if (dsym < 0 || dsym >= 30) return -1;
            ex = 0;
            if (dist_extra[dsym] && bits(s, dist_extra[dsym], &ex) != 0) return -1;
            size_t dist = (size_t)dist_base[dsym] + (size_t)ex;
            if (dist == 0 || dist > s->out_pos) return -1;
            if (s->out_pos + match_len > s->out_cap) return -2;

            for (size_t i = 0; i < match_len; i++) {
                s->out[s->out_pos] = s->out[s->out_pos - dist];
                s->out_pos++;
            }
        }
    }
}

static int inflate_fixed(inf_state_t *s) {
    uint8_t lengths[MAXLCODES];
    huff_t lencode, distcode;
    int i = 0;
    for (; i < 144; i++) lengths[i] = 8;
    for (; i < 256; i++) lengths[i] = 9;
    for (; i < 280; i++) lengths[i] = 7;
    for (; i < 288; i++) lengths[i] = 8;
    build_huff(&lencode, lengths, 288);
    for (i = 0; i < 30; i++) lengths[i] = 5;
    build_huff(&distcode, lengths, 30);
    return inflate_codes(s, &lencode, &distcode);
}

static int inflate_dynamic(inf_state_t *s) {
    static const uint8_t order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    uint32_t nlen_r = 0, ndist_r = 0, ncode_r = 0;
    if (bits(s, 5, &nlen_r) != 0) return -1;
    if (bits(s, 5, &ndist_r) != 0) return -1;
    if (bits(s, 4, &ncode_r) != 0) return -1;
    int nlen  = (int)nlen_r + 257;
    int ndist = (int)ndist_r + 1;
    int ncode = (int)ncode_r + 4;
    if (nlen > 286 || ndist > MAXDCODES) return -1;

    uint8_t lengths[MAXCODES];
    memset(lengths, 0, sizeof lengths);
    for (int i = 0; i < ncode; i++) {
        uint32_t v = 0;
        if (bits(s, 3, &v) != 0) return -1;
        lengths[order[i]] = (uint8_t)v;
    }
    huff_t codehuff;
    if (build_huff(&codehuff, lengths, 19) != 0) return -1;

    int total = nlen + ndist;
    int idx = 0;
    while (idx < total) {
        int sym = 0;
        if (decode_sym(s, &codehuff, &sym) != 0) return -1;
        if (sym < 16) {
            lengths[idx++] = (uint8_t)sym;
        } else {
            uint8_t rep_val = 0;
            uint32_t ex = 0;
            int rep = 0;
            if (sym == 16) {
                if (idx == 0) return -1;
                rep_val = lengths[idx - 1];
                if (bits(s, 2, &ex) != 0) return -1;
                rep = 3 + (int)ex;
            } else if (sym == 17) {
                if (bits(s, 3, &ex) != 0) return -1;
                rep = 3 + (int)ex;
            } else if (sym == 18) {
                if (bits(s, 7, &ex) != 0) return -1;
                rep = 11 + (int)ex;
            } else {
                return -1;
            }
            if (idx + rep > total) return -1;
            while (rep-- > 0) lengths[idx++] = rep_val;
        }
    }
    if (lengths[256] == 0) return -1; /* end-of-block must be present */

    huff_t lencode, distcode;
    int lerr = build_huff(&lencode, lengths, nlen);
    if (lerr < 0 || (lerr > 0 && nlen - lencode.count[0] != 1)) return -1;
    int derr = build_huff(&distcode, lengths + nlen, ndist);
    if (derr < 0 || (derr > 0 && ndist - distcode.count[0] != 1)) return -1;
    return inflate_codes(s, &lencode, &distcode);
}

static int inflate_block(inf_state_t *s, uint32_t *last) {
    uint32_t btype = 0;
    if (bits(s, 1, last) != 0 || bits(s, 2, &btype) != 0) return -1;
    if (btype == 0) return inflate_stored(s);
    if (btype == 1) return inflate_fixed(s);
    if (btype == 2) return inflate_dynamic(s);
    return -1;
}

int ogb_inflate_raw(const uint8_t *src, size_t src_len,
                    uint8_t *dst, size_t dst_cap,
                    size_t *out_len, size_t *in_consumed) {
    if ((!src && src_len > 0) || (!dst && dst_cap > 0)) return -1;
    inf_state_t s;
    memset(&s, 0, sizeof s);
    s.in = src;
    s.in_len = src_len;
    s.out = dst;
    s.out_cap = dst_cap;

    uint32_t last = 0;
    do {
        int rc = inflate_block(&s, &last);
        if (rc != 0) return rc;
    } while (!last);

    if (out_len) *out_len = s.out_pos;
    if (in_consumed) *in_consumed = s.in_pos - (size_t)(s.bitcnt / 8);
    return 0;
}

int ogb_inflate_synced(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len) {
    if ((!src && src_len > 0) || (!dst && dst_len > 0)) return -1;
    inf_state_t s;
    memset(&s, 0, sizeof s);
    s.in = src;
    s.in_len = src_len;
    s.out = dst;
    s.out_cap = dst_len;
    while (s.out_pos < dst_len) {
        uint32_t last = 0;
        int rc = inflate_block(&s, &last);
        if (rc != 0) return rc;
        if (last) s.bitbuf = 0, s.bitcnt = 0; /* the next stream starts on a byte */
    }
    /* What may follow is the empty stored block of the last sync point. */
    return s.in_len - s.in_pos <= 5 ? 0 : -1;
}

uint32_t ogb_adler32(const uint8_t *buf, size_t len) {
    uint32_t s1 = 1u, s2 = 0u;
    for (size_t i = 0; i < len; i++) {
        s1 = (s1 + buf[i]) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    return (s2 << 16) | s1;
}

int ogb_inflate_zlib(const uint8_t *src, size_t src_len,
                     uint8_t *dst, size_t dst_cap,
                     size_t *out_len) {
    if (!src || src_len < 6) return -1;
    uint8_t cmf = src[0], flg = src[1];
    if ((cmf & 0x0Fu) != 8u) return -1;
    if ((((uint32_t)cmf << 8) | flg) % 31u != 0u) return -1;
    if (flg & 0x20u) return -1; /* preset dictionary unsupported */

    size_t consumed = 0, got = 0;
    int rc = ogb_inflate_raw(src + 2, src_len - 2, dst, dst_cap, &got, &consumed);
    if (rc != 0) return rc;
    size_t trail = 2 + consumed;
    if (trail + 4 <= src_len) {
        uint32_t expect = ((uint32_t)src[trail] << 24)
                        | ((uint32_t)src[trail + 1] << 16)
                        | ((uint32_t)src[trail + 2] << 8)
                        | (uint32_t)src[trail + 3];
        if (ogb_adler32(dst, got) != expect) return -3;
    }
    if (out_len) *out_len = got;
    return 0;
}
