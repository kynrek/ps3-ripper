#ifndef DISC_READER_H
#define DISC_READER_H
/* Sector-based, READ-ONLY access to a disc image source.
 *
 * Sources:
 *   "bd:"          the PS3 Blu-ray drive, raw 2048-byte sectors via the
 *                  read-only lv2 storage syscalls in lv2_storage.h (PS3 build
 *                  only; the host build refuses to open it).
 *   anything else  a path to an image file (e.g. an .iso on the host, or on
 *                  /dev_hdd0 on the console). Used by the host tests and lets
 *                  the whole pipeline be exercised on a PS3 without the drive.
 */

#include <stdint.h>
#include <stddef.h>

#define DISC_BD_SOURCE "bd:"

typedef struct disc_reader disc_reader_t;

typedef struct {
    uint32_t sector_size;      /* bytes per sector (2048 for DVD/BD) */
    uint64_t total_sectors;    /* readable sectors */
    const char *backend;       /* "file" or "bd" */
} disc_info_t;

/* Returns 0 and sets *out on success, -1 on failure (reason is logged). */
int  disc_open(disc_reader_t **out, const char *source);
int  disc_get_info(disc_reader_t *d, disc_info_t *info);
/* Reads `count` sectors starting at `lba` into buf (count * sector_size bytes).
 * *got = sectors actually read. Returns 0 only if *got == count. */
int  disc_read_sectors(disc_reader_t *d, uint64_t lba, uint32_t count, void *buf, uint32_t *got);
void disc_close(disc_reader_t *d);

#endif
