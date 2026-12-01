#ifndef RIPPER_H
#define RIPPER_H

#include <stdint.h>
#include <stddef.h>
#include "decryptor.h"

typedef struct {
    const char *source_path;      /* DISC_BD_SOURCE ("bd:") for the drive, or a path to an image file */
    const char *target_host;      /* NULL = local copy only */
    uint16_t target_port;
    const char *local_dir;        /* permanent local copy, e.g. "/dev_hdd0/PS3RIPPER"; NULL = none */
    const char *rip_name;         /* file name without extension; NULL = "rip_YYYYMMDD_HHMMSS" */
    unsigned ring_slots;          /* RAM ring size in chunks (~1 MiB each); 0 = default */
    decrypt_context_t decrypt_ctx;
    /* Called between chunks; must pump sysutil callbacks. Return non-zero to abort. */
    int (*should_abort)(void);
} ripper_config_t;

/* Returns 0 when the whole disc was read and at least one complete copy
 * (local file or server stream) was written; -1 otherwise. */
int start_ripping(const ripper_config_t *config);

#endif
