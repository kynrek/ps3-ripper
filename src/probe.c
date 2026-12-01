#include "probe.h"
#include "disc_reader.h"
#include "sha256.h"
#include "logger.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <malloc.h>
#include <sys/stat.h>
#include <sys/time.h>

#define DEFAULT_PROBE_BYTES (64ull * 1024 * 1024)
#define PROBE_CHUNK_SECTORS 512u          /* 1 MiB per read at 2048 B/sector */

static double now_s(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (double)tv.tv_sec + tv.tv_usec / 1e6;
}

/* Volume descriptors live at byte offset 1..5 of each sector from LBA 16. */
static void check_descriptors(disc_reader_t *d, const disc_info_t *info, probe_result_t *r, uint8_t *buf) {
    for (uint64_t lba = 16; lba <= 20 && lba < info->total_sectors; lba++) {
        uint32_t got = 0;
        if (disc_read_sectors(d, lba, 1, buf, &got) != 0) {
            log_error("[PROBE] LBA %llu: read failed", (unsigned long long)lba);
            continue;
        }
        char id[6];
        memcpy(id, buf + 1, 5);
        id[5] = 0;
        for (int i = 0; i < 5; i++) if (id[i] < 32 || id[i] > 126) id[i] = '.';
        int iso = memcmp(id, "CD001", 5) == 0;
        int udf = memcmp(id, "BEA01", 5) == 0 || memcmp(id, "NSR02", 5) == 0 ||
                  memcmp(id, "NSR03", 5) == 0 || memcmp(id, "TEA01", 5) == 0;
        r->found_iso9660 |= iso;
        r->found_udf |= udf;
        log_info("[PROBE] LBA %llu: type %u id \"%s\"%s", (unsigned long long)lba, buf[0], id,
                 iso ? "  <- ISO 9660" : udf ? "  <- UDF" : "");
    }
}

int run_probe(const probe_config_t *cfg, probe_result_t *r) {
    memset(r, 0, sizeof *r);
    r->first_error_lba = UINT64_MAX;
    const uint64_t limit = cfg->probe_bytes ? cfg->probe_bytes : DEFAULT_PROBE_BYTES;

    log_info("[PROBE] ===== probe start: source %s =====", cfg->source);

    disc_reader_t *d = NULL;
    if (disc_open(&d, cfg->source) != 0) {
        log_error("[PROBE] RESULT: cannot open source");
        return -1;
    }
    disc_info_t info;
    disc_get_info(d, &info);
    r->opened = 1;
    r->sector_size = info.sector_size;
    r->total_sectors = info.total_sectors;

    size_t buf_size = (size_t)PROBE_CHUNK_SECTORS * info.sector_size;
    uint8_t *buf = memalign(128, buf_size);
    if (!buf) { disc_close(d); log_error("[PROBE] out of memory"); return -1; }

    check_descriptors(d, &info, r, buf);
    if (!r->found_iso9660 && !r->found_udf)
        log_error("[PROBE] No ISO 9660 / UDF descriptor in LBA 16-20 (encrypted, unreadable, or not a data disc)");

    /* Dump the first `limit` bytes. */
    char path[256];
    snprintf(path, sizeof path, "%s/probe.bin", cfg->out_dir);
    if (mkdir(cfg->out_dir, 0777) != 0 && errno != EEXIST) { /* open() decides */ }
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) log_error("[PROBE] Cannot create %s (errno %d); hashing only", path, errno);

    uint64_t total_sectors = limit / info.sector_size;
    if (total_sectors > info.total_sectors) total_sectors = info.total_sectors;

    sha256_t sha;
    sha256_init(&sha);
    double t0 = now_s(), last_report = t0;
    uint64_t lba = 0;
    int write_failed = 0;

    while (lba < total_sectors) {
        if (cfg->should_abort && cfg->should_abort()) { log_error("[PROBE] aborted"); break; }
        uint64_t left = total_sectors - lba;
        uint32_t want = left < PROBE_CHUNK_SECTORS ? (uint32_t)left : PROBE_CHUNK_SECTORS;
        uint32_t got = 0;
        int rc = disc_read_sectors(d, lba, want, buf, &got);
        size_t n = (size_t)got * info.sector_size;
        if (n) {
            sha256_update(&sha, buf, n);
            if (fd >= 0 && !write_failed && write(fd, buf, n) != (ssize_t)n) {
                log_error("[PROBE] write to %s failed (errno %d)", path, errno);
                write_failed = 1;
            }
            r->bytes_read += n;
        }
        if (rc != 0) {
            r->first_error_lba = lba + got;
            log_error("[PROBE] read error at LBA %llu (%u of %u sectors in this request)",
                      (unsigned long long)r->first_error_lba, got, want);
            break;
        }
        lba += want;
        double t = now_s();
        if (t - last_report >= 2.0) {
            log_info("[PROBE] %llu MiB read, %.2f MB/s", (unsigned long long)(r->bytes_read >> 20),
                     r->bytes_read / 1e6 / (t - t0));
            last_report = t;
        }
    }

    double secs = now_s() - t0;
    r->mb_per_s = secs > 0 ? r->bytes_read / 1e6 / secs : 0;
    uint8_t digest[32];
    sha256_final(&sha, digest);
    sha256_hex(digest, r->sha256_hex);
    if (fd >= 0) { fsync(fd); close(fd); }
    free(buf);
    disc_close(d);

    int ok = r->bytes_read == total_sectors * info.sector_size && !write_failed;
    log_info("[PROBE] RESULT: %s | %llu sectors x %u B | ISO9660 %s, UDF %s | read %llu bytes in %.1f s = %.2f MB/s",
             ok ? "OK" : "INCOMPLETE", (unsigned long long)info.total_sectors, info.sector_size,
             r->found_iso9660 ? "yes" : "no", r->found_udf ? "yes" : "no",
             (unsigned long long)r->bytes_read, secs, r->mb_per_s);
    log_info("[PROBE] SHA-256 of first %llu bytes: %s", (unsigned long long)r->bytes_read, r->sha256_hex);
    log_info("[PROBE] compare on PC: head -c %llu reference.iso | sha256sum", (unsigned long long)r->bytes_read);
    log_info("[PROBE] ===== probe end =====");
    return ok ? 0 : -1;
}
