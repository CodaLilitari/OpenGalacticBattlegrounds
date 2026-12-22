/*
 * ogb_cab.h - Reader for InstallShield cabinet sets (data1.hdr, data1.cab,
 * data2.cab, ...), the installers of the years the game came out in.
 */
#ifndef OGB_CAB_H
#define OGB_CAB_H

#include <stddef.h>
#include <stdint.h>

#define OGB_CAB_MAX_PARTS 64

/* A set whose later cabinets are not beside the first one: on another disc. */
#define OGB_CAB_PART_MISSING (-2)

/* Called once per file, in the set's order. `name` is its folder and name as
 * the set spells them, in UTF-8. Return nonzero to stop. */
typedef int (*ogb_cab_file_fn)(void *ud, const char *name, const uint8_t *data,
                               size_t size, int number, int total);

/* Read a set through its header (data1.hdr, or data1.cab when it has none).
 * All cabinets have to be in the header's folder. Everything is looked up
 * before the first file is handed out, so a missing or short cabinet costs
 * nothing. Returns the number of files, OGB_CAB_PART_MISSING, or -1. `err`
 * says why. */
int ogb_cab_read(const char *hdr_path, ogb_cab_file_fn file, void *ud,
                 char *err, size_t err_sz);

#endif /* OGB_CAB_H */
