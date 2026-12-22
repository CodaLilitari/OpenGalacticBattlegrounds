/*
 * ogb_cab.c - Reader for InstallShield cabinet sets.
 *
 * The header lists every file: its size, its checksum, and where its bytes
 * are. The numbered cabinets hold the bytes. A file is stored or compressed,
 * can be scrambled, and can be split over the end of one cabinet and the
 * start of the next. Version 5 (1997) keeps a table of offsets to records of
 * its own shape. Version 6 and later use fixed-size records and MD5 sums.
 *
 * This is our own code. The layout was learned from unshield by David
 * Eriksson and contributors (MIT, https://github.com/twogood/unshield), and
 * tests/test_installshield.py compares the two.
 */
#define _GNU_SOURCE
#include "ogb_cab.h"
#include "ogb_assets.h"
#include "ogb_inflate.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define SEEK64 _fseeki64
#define TELL64 _ftelli64
#define SAME_NAME(a, b) (_stricmp(a, b) == 0)
#else
#include <strings.h>
#include <sys/types.h>
#define SEEK64 fseeko
#define TELL64 ftello
#define SAME_NAME(a, b) (strcasecmp(a, b) == 0)
#endif

#define SIGNATURE 0x28635349u                  /* "ISc(" */
#define MAX_PARTS OGB_CAB_MAX_PARTS
#define MAX_HEADER (64u * 1024 * 1024)
#define MAX_FILE   (1024ull * 1024 * 1024)
#define NONE_HERE  0x7FFFFFFFu                 /* a cabinet header without a last file */

enum { SPLIT = 1, SCRAMBLED = 2, PACKED = 4, ABSENT = 8 };    /* file flags */

typedef struct {
    uint64_t offset, size, packed;
} span_t;

typedef struct {
    FILE *f;
    int state;                                 /* 0 not looked for, 1 open, -1 missing, -2 damaged */
    uint64_t length;
    uint32_t first_index, last_index;          /* the files it starts and ends with */
    span_t first, last;                        /* and which bytes of them it holds */
} part_t;

typedef struct {
    uint32_t index;                            /* whose bytes: a linked file has another's */
    uint32_t flags, folder, name, part, link;
    int linked;
    uint64_t size, packed, offset;
    uint8_t md5[16];
} record_t;

typedef struct {
    uint32_t part;
    uint64_t offset, length;
} run_t;

typedef struct {
    const char *path;
    char folder[1024];
    uint8_t *hdr;
    size_t len;
    int version;
    uint64_t table, records;                   /* where the file table and version 6's records start */
    uint32_t folders, files;
    part_t part[MAX_PARTS + 1];
    char *err;
    size_t err_sz;
} set_t;

static uint32_t rd16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t rd32(const uint8_t *p) { return rd16(p) | rd16(p + 2) << 16; }
static uint64_t rd64(const uint8_t *p) { return rd32(p) | (uint64_t)rd32(p + 4) << 32; }

#ifdef __GNUC__
__attribute__((format(printf, 2, 3)))
#endif
static int fail(set_t *s, const char *fmt, ...) {
    if (s->err && s->err_sz) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(s->err, s->err_sz, fmt, ap);
        va_end(ap);
    }
    return -1;
}

/* n bytes of the header, or NULL if it ends before them. */
static const uint8_t *at(const set_t *s, uint64_t offset, size_t n) {
    return offset <= s->len && n <= s->len - offset ? s->hdr + offset : NULL;
}

static const char *text_at(const set_t *s, uint64_t offset) {
    if (offset >= s->len || !memchr(s->hdr + offset, 0, s->len - (size_t)offset)) return NULL;
    return (const char *)s->hdr + offset;
}

/* ---- MD5 (RFC 1321), for the sums version 6 keeps ---- */
static void md5_block(uint32_t h[4], const uint8_t *p) {
    static const uint8_t turn[16] = { 7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21 };
    static const uint32_t k[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
    };
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 64; i++) {
        uint32_t f;
        int word;
        if (i < 16)      { f = (b & c) | (~b & d); word = i; }
        else if (i < 32) { f = (d & b) | (~d & c); word = (5 * i + 1) & 15; }
        else if (i < 48) { f = b ^ c ^ d;          word = (3 * i + 5) & 15; }
        else             { f = c ^ (b | ~d);       word = (7 * i) & 15; }
        uint32_t x = a + f + k[i] + rd32(p + 4 * word);
        int r = turn[(i >> 4) * 4 + (i & 3)];
        a = d, d = c, c = b;
        b += x << r | x >> (32 - r);
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d;
}

static int md5_matches(const uint8_t *data, size_t n, const uint8_t want[16]) {
    uint32_t h[4] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 };
    uint8_t tail[128] = { 0 };
    size_t whole = n / 64 * 64, rest = n - whole, end = rest < 56 ? 64 : 128;
    for (size_t i = 0; i < whole; i += 64) md5_block(h, data + i);
    if (rest) memcpy(tail, data + whole, rest);
    tail[rest] = 0x80;
    for (int i = 0; i < 8; i++) tail[end - 8 + i] = (uint8_t)((uint64_t)n * 8 >> 8 * i);
    for (size_t i = 0; i < end; i += 64) md5_block(h, tail + i);
    for (int i = 0; i < 16; i++)
        if (want[i] != (uint8_t)(h[i / 4] >> 8 * (i % 4))) return 0;
    return 1;
}

/* ---- The header ---- */
static int read_header(set_t *s) {
    FILE *f = fopen(s->path, "rb");
    if (!f) return fail(s, "Cannot open the installer's header file");
    int64_t size = SEEK64(f, 0, SEEK_END) == 0 ? TELL64(f) : -1;
    /* A data1.cab without a .hdr starts with its header; its files can follow for hundreds of MB. */
    s->len = size > (int64_t)MAX_HEADER ? MAX_HEADER : size > 0 ? (size_t)size : 0;
    s->hdr = s->len >= 20 ? malloc(s->len) : NULL;
    int ok = s->hdr && SEEK64(f, 0, SEEK_SET) == 0 && fread(s->hdr, 1, s->len, f) == s->len;
    fclose(f);
    if (!ok) return fail(s, "Cannot read the installer's header file");
    if (rd32(s->hdr) != SIGNATURE) return fail(s, "Not an InstallShield cabinet set");

    uint32_t v = rd32(s->hdr + 4), desc = rd32(s->hdr + 12);
    s->version = v >> 24 == 1 ? (int)(v >> 12 & 15) : v >> 24 == 2 || v >> 24 == 4 ? (int)((v & 0xFFFF) / 100) : 0;
    if (s->version < 5) s->version = 5;
    if (s->version > 16) return fail(s, "InstallShield %d is too new for a disc of this game", s->version);

    const uint8_t *d = at(s, desc, 0x30);
    if (!d) return fail(s, "The installer's header file is cut short");
    s->table = (uint64_t)desc + rd32(d + 0x0C);
    s->folders = rd32(d + 0x1C);
    s->files = rd32(d + 0x28);
    s->records = s->table + rd32(d + 0x2C);
    if (s->folders > 65536 || s->files > 200000 || !at(s, s->table, 4 * (size_t)s->folders))
        return fail(s, "The installer's header file is damaged");
    return 0;
}

static int read_record(const set_t *s, uint32_t i, record_t *r) {
    memset(r, 0, sizeof *r);
    r->index = i;
    if (s->version >= 6) {
        const uint8_t *p = at(s, s->records + (uint64_t)i * 0x57, 0x57);
        if (!p) return -1;
        r->flags = rd16(p);
        r->size = rd64(p + 0x02);
        r->packed = rd64(p + 0x0A);
        r->offset = rd64(p + 0x12);
        memcpy(r->md5, p + 0x1A, 16);
        r->name = rd32(p + 0x3A);
        r->folder = rd16(p + 0x3E);
        r->link = rd32(p + 0x4C);
        r->linked = p[0x54] & 1;
        r->part = rd16(p + 0x55);
        if (!r->part) r->part = 1;
    } else {
        const uint8_t *p = at(s, s->table + 4 * ((uint64_t)s->folders + i), 4);
        if (p) p = at(s, s->table + rd32(p), 0x2A);
        if (!p) return -1;
        r->name = rd32(p);
        r->folder = rd16(p + 0x04);
        r->flags = rd16(p + 0x08);
        r->size = rd32(p + 0x0A);
        r->packed = rd32(p + 0x0E);
        r->offset = rd32(p + 0x26);
    }
    return 0;
}

/* Files that were left out of the set still have a record. */
static int empty_slot(const record_t *r) {
    return r->flags & ABSENT || !r->name || !r->offset;
}

/* A repeated file is kept once; its other records point back at it. */
static int follow_links(const set_t *s, record_t *r) {
    for (uint32_t hops = 0; r->linked; hops++)
        if (hops > s->files || r->link >= s->files || read_record(s, r->link, r) != 0) return -1;
    return 0;
}

/* ---- The cabinets ---- */
static int read_part_header(const set_t *s, part_t *p) {
    uint8_t b[20 + 64];
    size_t n = s->version >= 6 ? sizeof b : 20 + 40;
    if (SEEK64(p->f, 0, SEEK_END) != 0) return -1;
    int64_t length = TELL64(p->f);
    if (length < (int64_t)n || SEEK64(p->f, 0, SEEK_SET) != 0 || fread(b, 1, n, p->f) != n ||
        rd32(b) != SIGNATURE) return -1;
    p->length = (uint64_t)length;
    const uint8_t *h = b + 20;
    p->first_index = rd32(h + 8);
    p->last_index = rd32(h + 12);
    if (s->version >= 6) {
        p->first = (span_t){ rd64(h + 16), rd64(h + 24), rd64(h + 32) };
        p->last = (span_t){ rd64(h + 40), rd64(h + 48), rd64(h + 56) };
    } else {
        p->first = (span_t){ rd32(h + 16), rd32(h + 20), rd32(h + 24) };
        p->last = (span_t){ rd32(h + 28), rd32(h + 32), rd32(h + 36) };
        if (!p->last.offset) p->last.offset = NONE_HERE;
    }
    return 0;
}

static int open_part(set_t *s, uint32_t n) {
    if (n > MAX_PARTS) return fail(s, "The installer's header file is damaged");
    part_t *p = &s->part[n];
    if (!p->state) {
        char name[32], path[1024];
        snprintf(name, sizeof name, "data%u.cab", (unsigned)n);
        size_t len = strlen(s->path);
        p->state = -1;
        if (ogb_find_ci(s->folder, name, path, sizeof path)) p->f = fopen(path, "rb");
        else if (n == 1 && len > 4 && !SAME_NAME(s->path + len - 4, ".hdr")) p->f = fopen(s->path, "rb");
        if (p->f) p->state = read_part_header(s, p) == 0 ? 1 : -2;
    }
    if (p->state == 1) return 0;
    if (p->state == -2) return fail(s, "data%u.cab is damaged", (unsigned)n);
    fail(s, "data%u.cab is missing. It may be on another disc: import all the discs together, "
            "or put every data*.cab in one folder and import that", (unsigned)n);
    return OGB_CAB_PART_MISSING;
}

/* Where a file's bytes are: in one place, or for a split file at the end of
 * one cabinet, in all of any between, and at the start of the last. */
static int locate(set_t *s, const record_t *r, run_t run[MAX_PARTS], int *runs) {
    int packed = (r->flags & PACKED) != 0;
    uint64_t want = packed ? r->packed : r->size;
    uint32_t n = r->part;
    *runs = 0;
    if (r->size > MAX_FILE || want > MAX_FILE || (packed && r->size / 1032 > want))
        return fail(s, "The installer's header file is damaged");
    if (!want) return 0;
    if (s->version < 6) {
        /* Version 5 does not say where. It is the first cabinet that gets this far. */
        for (n = 1; ; n++) {
            int rc = open_part(s, n);
            if (rc) return rc;
            if (r->index <= s->part[n].last_index) break;
        }
    }
    while (want) {
        int rc = open_part(s, n);
        if (rc) return rc;
        const part_t *p = &s->part[n];
        uint64_t offset = r->offset, length = want;
        if (r->flags & SPLIT) {
            const span_t *here = r->index == p->last_index && p->last.offset != NONE_HERE ? &p->last
                               : r->index == p->first_index ? &p->first : NULL;
            if (!here) return fail(s, "data%u.cab does not belong to this set", (unsigned)n);
            offset = here->offset;
            length = packed ? here->packed : here->size;
            if (length > want) length = want;
        }
        if (!length || offset > p->length || length > p->length - offset)
            return fail(s, "data%u.cab is cut short", (unsigned)n);
        run[(*runs)++] = (run_t){ n, offset, length };
        want -= length;
        n++;
    }
    return 0;
}

static void unscramble(uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        uint8_t c = b[i] ^ 0xD5u;
        b[i] = (uint8_t)((c >> 2 | c << 6) - i % 71);
    }
}

/* Pieces of up to 64 KB, each with its length in front and a deflate stream
 * of its own. Older cabinets have no lengths: their pieces are deflate
 * blocks that stop at a sync point. */
static int unpack(const uint8_t *in, size_t n, uint8_t *out, size_t size) {
    size_t i = 0, o = 0;
    while (n - i >= 2) {
        size_t len = rd16(in + i), got = 0;
        i += 2;
        if (!len || len > n - i || ogb_inflate_raw(in + i, len, out + o, size - o, &got, NULL) != 0) break;
        i += len;
        o += got;
    }
    if (i == n && o == size) return 0;
    return ogb_inflate_synced(in, n, out, size);
}

static uint8_t *read_file(set_t *s, const record_t *r) {
    run_t run[MAX_PARTS];
    int runs;
    if (locate(s, r, run, &runs) != 0) return NULL;
    int packed = (r->flags & PACKED) != 0;
    size_t n = (size_t)(packed ? r->packed : r->size), at = 0;
    uint8_t *data = malloc(n ? n : 1);
    int ok = data != NULL;
    for (int i = 0; ok && i < runs; i++) {
        FILE *f = s->part[run[i].part].f;
        size_t len = (size_t)run[i].length;
        ok = SEEK64(f, (int64_t)run[i].offset, SEEK_SET) == 0 && fread(data + at, 1, len, f) == len;
        at += len;
    }
    if (ok && r->flags & SCRAMBLED) unscramble(data, n);
    if (ok && packed) {
        uint8_t *raw = data;
        data = malloc(r->size ? (size_t)r->size : 1);
        ok = data && unpack(raw, n, data, (size_t)r->size) == 0;
        free(raw);
    }
    if (ok && s->version >= 6) ok = md5_matches(data, (size_t)r->size, r->md5);
    if (!ok) { free(data); return NULL; }
    return data;
}

/* Names are in the code page of the machine the set was made on. Reads them
 * as Windows-1252, the Western one, and appends them as UTF-8. */
static int add_name(char *out, size_t out_sz, const char *name) {
    static const uint16_t from_80[32] = {
        0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
        0x2039, 0x0152, 0x008D, 0x017D, 0x008F, 0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
        0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
    };
    size_t o = strlen(out);
    for (; *name; name++) {
        unsigned c = (unsigned char)*name;
        if (c >= 0x80 && c < 0xA0) c = from_80[c - 0x80];
        if (o + 4 > out_sz) return -1;
        if (c < 0x80) {
            out[o++] = (char)c;
        } else {
            if (c < 0x800) out[o++] = (char)(0xC0 | c >> 6);
            else out[o++] = (char)(0xE0 | c >> 12), out[o++] = (char)(0x80 | (c >> 6 & 63));
            out[o++] = (char)(0x80 | (c & 63));
        }
    }
    out[o] = '\0';
    return 0;
}

static int file_name(const set_t *s, const record_t *r, char *out, size_t out_sz) {
    if (r->folder >= s->folders) return -1;
    const char *folder = text_at(s, s->table + rd32(at(s, s->table + 4 * (uint64_t)r->folder, 4)));
    const char *name = text_at(s, s->table + r->name);
    if (!folder || !name || !*name) return -1;
    *out = '\0';
    if (*folder && (add_name(out, out_sz, folder) != 0 || add_name(out, out_sz, "/") != 0)) return -1;
    return add_name(out, out_sz, name);
}

static int read_set(set_t *s, ogb_cab_file_fn file, void *ud) {
    char name[1024];
    record_t r;
    if (read_header(s) != 0) return -1;

    /* Look before touching anything: every record, name and cabinet. */
    int total = 0;
    for (uint32_t i = 0; i < s->files; i++) {
        run_t run[MAX_PARTS];
        int runs;
        if (read_record(s, i, &r) != 0) return fail(s, "The installer's header file is damaged");
        if (empty_slot(&r)) continue;
        if (file_name(s, &r, name, sizeof name) != 0 || follow_links(s, &r) != 0)
            return fail(s, "The installer's header file is damaged");
        int rc = locate(s, &r, run, &runs);
        if (rc) return rc;
        total++;
    }

    int done = 0;
    for (uint32_t i = 0; i < s->files; i++) {
        read_record(s, i, &r);
        if (empty_slot(&r)) continue;
        file_name(s, &r, name, sizeof name);
        follow_links(s, &r);
        uint8_t *data = read_file(s, &r);
        if (!data) return fail(s, "Cannot unpack %.180s: the cabinet is damaged", name);
        int rc = file(ud, name, data, (size_t)r.size, ++done, total);
        free(data);
        if (rc) return fail(s, "Cannot save %.180s", name);
    }
    return done;
}

int ogb_cab_read(const char *hdr_path, ogb_cab_file_fn file, void *ud, char *err, size_t err_sz) {
    set_t *s = calloc(1, sizeof *s);
    if (!s) return -1;
    s->path = hdr_path;
    s->err = err;
    s->err_sz = err_sz;
    int n = -1;
    if (strlen(hdr_path) >= sizeof s->folder) {
        fail(s, "The path to the installer's files is too long");
    } else {
        strcpy(s->folder, hdr_path);
        char *end = strrchr(s->folder, '/'), *back = strrchr(s->folder, '\\');
        if (back && (!end || back > end)) end = back;
        if (end) end[end == s->folder] = '\0';
        else strcpy(s->folder, ".");
        n = read_set(s, file, ud);
    }
    for (int i = 0; i <= MAX_PARTS; i++)
        if (s->part[i].f) fclose(s->part[i].f);
    free(s->hdr);
    free(s);
    return n;
}
