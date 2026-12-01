#include "local_store.h"
#include "logger.h"
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#ifndef OSAL_POSIX
#include <lv2/sysfs.h>
#endif

int local_store_open(local_store_t *ls, const char *dir, const char *name) {
    memset(ls, 0, sizeof(*ls));
    ls->fd = -1;

    if (mkdir(dir, 0777) != 0 && errno != EEXIST) {
        /* Some lv2 paths report other codes for an existing dir; open() decides. */
        log_error("[LOCAL] mkdir %s: errno %d (continuing)\n", dir, errno);
    }

    if (snprintf(ls->final_path, sizeof(ls->final_path), "%s/%s.iso", dir, name) >= (int)sizeof(ls->final_path) ||
        snprintf(ls->part_path,  sizeof(ls->part_path),  "%s/%s.iso.part", dir, name) >= (int)sizeof(ls->part_path)) {
        log_error("[LOCAL] Path too long\n");
        return -1;
    }

    ls->fd = open(ls->part_path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (ls->fd < 0) {
        log_error("[LOCAL] Cannot create %s (errno %d)\n", ls->part_path, errno);
        return -1;
    }

    if (strncmp(dir, "/dev_usb", 8) == 0)
        log_info("[LOCAL] Warning: USB drives are usually FAT32 (4 GiB file limit); "
                 "BD rips larger than that will fail on this sink\n");

    long long free_b = local_store_free_bytes(dir);
    if (free_b >= 0)
        log_info("[LOCAL] Writing %s (%lld MiB free)\n", ls->part_path, free_b >> 20);
    else
        log_info("[LOCAL] Writing %s\n", ls->part_path);
    return 0;
}

int local_store_write(void *ctx, const uint8_t *data, size_t len) {
    local_store_t *ls = (local_store_t *)ctx;
    while (len > 0) {
        ssize_t n = write(ls->fd, data, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            log_error("[LOCAL] write failed after %llu bytes (errno %d%s)\n",
                    ls->written, errno, errno == ENOSPC ? ", disk full" : "");
            return -1;
        }
        if (n == 0) return -1;
        data += n;
        len -= (size_t)n;
        ls->written += (unsigned long long)n;
    }
    return 0;
}

int local_store_close(local_store_t *ls, int complete) {
    if (ls->fd < 0) return -1;
    int rc = 0;
    if (complete && fsync(ls->fd) != 0) rc = -1;
    if (close(ls->fd) != 0) rc = -1;
    ls->fd = -1;

    if (complete && rc == 0) {
        if (rename(ls->part_path, ls->final_path) != 0) {
            log_error("[LOCAL] rename to %s failed (errno %d); data is in %s\n",
                    ls->final_path, errno, ls->part_path);
            return -1;
        }
        log_info("[LOCAL] Saved %s (%llu bytes)\n", ls->final_path, ls->written);
    } else {
        log_info("[LOCAL] Incomplete rip kept as %s (%llu bytes)\n", ls->part_path, ls->written);
    }
    return rc;
}

long long local_store_free_bytes(const char *dir) {
#ifndef OSAL_POSIX
    u32 block = 0;
    u64 blocks = 0;
    if (sysFsGetFreeSize(dir, &block, &blocks) == 0)
        return (long long)((unsigned long long)block * blocks);
#else
    (void)dir;
#endif
    return -1;
}
