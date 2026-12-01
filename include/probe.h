#ifndef PROBE_H
#define PROBE_H
/* Hardware probe: a short, read-only test of a disc source.
 *  1. open the source, log sector size / count
 *  2. read LBA 16-20 and look for filesystem descriptors
 *     (ISO 9660 "CD001", UDF "BEA01"/"NSR02"/"NSR03"/"TEA01")
 *  3. read the first `probe_bytes` (default 64 MiB) into <out_dir>/probe.bin,
 *     logging read errors, MB/s and the SHA-256 of what was read
 * Compare on the PC with:  head -c <bytes> reference.iso | sha256sum */

#include <stdint.h>
#include <stddef.h>

typedef struct {
    const char *source;          /* DISC_BD_SOURCE or an image path */
    const char *out_dir;         /* where probe.bin goes */
    uint64_t probe_bytes;        /* 0 = 64 MiB */
    int (*should_abort)(void);   /* optional; pumps sysutil on the PS3 */
} probe_config_t;

typedef struct {
    int opened;
    uint32_t sector_size;
    uint64_t total_sectors;
    int found_iso9660;           /* "CD001" seen in LBA 16-20 */
    int found_udf;               /* "BEA01" or "NSR0x" seen in LBA 16-20 */
    uint64_t bytes_read;
    uint64_t first_error_lba;    /* UINT64_MAX if none */
    char sha256_hex[65];
    double mb_per_s;
} probe_result_t;

/* Returns 0 if everything requested was read and saved, -1 otherwise.
 * `result` is filled as far as the probe got. */
int run_probe(const probe_config_t *cfg, probe_result_t *result);

#endif
