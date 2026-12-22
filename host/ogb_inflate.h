/*
 * ogb_inflate.h - Clean-room, zero-dependency RFC 1951 (raw deflate) and
 * RFC 1950 (zlib) decompressor for InstallShield CAB extraction.
 */
#ifndef OGB_INFLATE_H
#define OGB_INFLATE_H

#include <stddef.h>
#include <stdint.h>

/* Inflate a raw RFC 1951 deflate stream from `src` (`src_len` bytes) into
 * `dst` (`dst_cap` bytes). On success returns 0 and writes the exact number of
 * decompressed bytes to `*out_len` (and optionally consumed input bytes to
 * `*in_consumed`). Returns negative on malformed or truncated input, or -2 if
 * `dst_cap` is too small. */
int ogb_inflate_raw(const uint8_t *src, size_t src_len,
                    uint8_t *dst, size_t dst_cap,
                    size_t *out_len, size_t *in_consumed);

/* Inflate raw deflate blocks that stop at a sync point instead of a final
 * block, as the oldest InstallShield 5 cabinets do. `dst_len` is the exact
 * size to expect. Returns 0 if it was reached at the end of the input. */
int ogb_inflate_synced(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_len);

/* Inflate an RFC 1950 zlib-wrapped stream (2-byte header + raw deflate +
 * 4-byte Adler-32 checksum). Returns 0 on success, negative on error. */
int ogb_inflate_zlib(const uint8_t *src, size_t src_len,
                     uint8_t *dst, size_t dst_cap,
                     size_t *out_len);

/* Compute RFC 1950 Adler-32 checksum (used by zlib verification and tests). */
uint32_t ogb_adler32(const uint8_t *buf, size_t len);

#endif /* OGB_INFLATE_H */
