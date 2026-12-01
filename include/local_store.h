#ifndef LOCAL_STORE_H
#define LOCAL_STORE_H
/* Permanent local copy of each rip on the PS3's own storage.
 * Data is written to "<dir>/<name>.iso.part" and renamed to "<name>.iso"
 * only when the rip completes, so a ".part" file is always an incomplete rip. */

#include <stdint.h>
#include <stddef.h>

#define LOCAL_STORE_PATH_MAX 256

typedef struct {
    int fd;
    unsigned long long written;
    char part_path[LOCAL_STORE_PATH_MAX];
    char final_path[LOCAL_STORE_PATH_MAX];
} local_store_t;

/* Creates dir if needed. Returns 0 on success. */
int  local_store_open(local_store_t *ls, const char *dir, const char *name);
/* pipeline_write_fn-compatible: ctx is a local_store_t*. */
int  local_store_write(void *ctx, const uint8_t *data, size_t len);
/* complete != 0: fsync and rename .part -> .iso. Otherwise the .part file is
 * kept (it holds everything read so far). Returns 0 on success. */
int  local_store_close(local_store_t *ls, int complete);
/* Free bytes on the volume holding `dir`, or -1 if unknown. */
long long local_store_free_bytes(const char *dir);

#endif
