/* Host-side test for the ring buffer + local store. Build/run: `make test`.
 * Uses the POSIX side of osal.h; the PS3 side is only compile-checked. */
#include "pipeline.h"
#include "local_store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SLOT   (6144u * 4)
#define CHUNKS 200

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL: %s\n", msg); failures++; } \
                              else printf("  ok:   %s\n", msg); } while (0)

/* Fake network sink: records bytes, optionally fails after N calls, optionally slow. */
typedef struct {
    uint8_t *data;
    size_t len;
    int calls;
    int fail_after;     /* -1 = never */
    int delay_us;
} fake_net_t;

static int fake_net_write(void *ctx, const uint8_t *d, size_t n) {
    fake_net_t *f = ctx;
    if (f->fail_after >= 0 && f->calls >= f->fail_after) return -1;
    if (f->delay_us) usleep(f->delay_us);
    memcpy(f->data + f->len, d, n);
    f->len += n;
    f->calls++;
    return 0;
}

static uint8_t *make_input(size_t total) {
    uint8_t *in = malloc(total);
    for (size_t i = 0; i < total; i++) in[i] = (uint8_t)(i * 2654435761u >> 13);
    return in;
}

/* Feed `total` bytes through the pipeline exactly like ripper.c does. */
static int run(pipeline_t *p, const uint8_t *in, size_t total, int *saw_all_failed) {
    size_t off = 0;
    *saw_all_failed = 0;
    while (off < total) {
        uint8_t *buf;
        int r = pipeline_acquire(p, &buf, 50);
        if (r == 0) continue;
        if (r < 0) { *saw_all_failed = 1; break; }
        size_t n = total - off < SLOT ? total - off : SLOT;
        memcpy(buf, in + off, n);
        pipeline_submit(p, n);
        off += n;
    }
    pipeline_finish(p, 0);
    return 0;
}

static int file_equals(const char *path, const uint8_t *in, size_t n) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t *b = malloc(n + 1);
    size_t got = fread(b, 1, n + 1, f);
    fclose(f);
    int eq = got == n && memcmp(b, in, n) == 0;
    free(b);
    return eq;
}

int main(void) {
    const size_t total = (size_t)SLOT * CHUNKS - 1000;   /* last chunk is partial */
    uint8_t *in = make_input(total);
    char dir[] = "/tmp/ps3ripper_test_XXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    int all_failed;

    printf("[1] local + slow network, both succeed (ring fills up)\n");
    {
        local_store_t ls; fake_net_t net = { malloc(total), 0, 0, -1, 300 };
        CHECK(local_store_open(&ls, dir, "t1") == 0, "local store opens");
        pipeline_sink_t s[2] = { { "local", local_store_write, &ls }, { "net", fake_net_write, &net } };
        pipeline_t *p = pipeline_create(SLOT, 8, s, 2);
        run(p, in, total, &all_failed);
        CHECK(!pipeline_sink_failed(p, 0) && !pipeline_sink_failed(p, 1), "no sink failed");
        pipeline_destroy(p);
        local_store_close(&ls, 1);
        char path[300]; snprintf(path, sizeof path, "%s/t1.iso", dir);
        CHECK(file_equals(path, in, total), "local .iso is byte-identical");
        CHECK(net.len == total && memcmp(net.data, in, total) == 0, "network got every byte in order");
        free(net.data);
    }

    printf("[2] network dies mid-rip, local copy still completes\n");
    {
        local_store_t ls; fake_net_t net = { malloc(total), 0, 0, 37, 0 };
        local_store_open(&ls, dir, "t2");
        pipeline_sink_t s[2] = { { "local", local_store_write, &ls }, { "net", fake_net_write, &net } };
        pipeline_t *p = pipeline_create(SLOT, 8, s, 2);
        run(p, in, total, &all_failed);
        CHECK(!all_failed, "reader was never told to stop");
        CHECK(!pipeline_sink_failed(p, 0) && pipeline_sink_failed(p, 1), "only network marked failed");
        pipeline_destroy(p);
        local_store_close(&ls, 1);
        char path[300]; snprintf(path, sizeof path, "%s/t2.iso", dir);
        CHECK(file_equals(path, in, total), "local .iso is byte-identical");
        CHECK(net.len == (size_t)37 * SLOT, "network stopped exactly at failure point");
        free(net.data);
    }

    printf("[3] every sink fails -> reader is told to stop, no deadlock\n");
    {
        fake_net_t a = { malloc(total), 0, 0, 5, 0 }, b = { malloc(total), 0, 0, 9, 0 };
        pipeline_sink_t s[2] = { { "a", fake_net_write, &a }, { "b", fake_net_write, &b } };
        pipeline_t *p = pipeline_create(SLOT, 4, s, 2);
        run(p, in, total, &all_failed);
        CHECK(all_failed, "pipeline_acquire returned -1");
        pipeline_destroy(p);
        free(a.data); free(b.data);
    }

    printf("[4] incomplete rip keeps .part file, no .iso\n");
    {
        local_store_t ls;
        local_store_open(&ls, dir, "t4");
        local_store_write(&ls, in, 12345);
        local_store_close(&ls, 0);
        char part[300], iso[300];
        snprintf(part, sizeof part, "%s/t4.iso.part", dir);
        snprintf(iso, sizeof iso, "%s/t4.iso", dir);
        CHECK(file_equals(part, in, 12345), ".part holds the data");
        CHECK(access(iso, F_OK) != 0, "no .iso created");
    }

    printf("[5] cancel discards queued data and returns promptly\n");
    {
        fake_net_t net = { malloc(total), 0, 0, -1, 2000 };
        pipeline_sink_t s[1] = { { "net", fake_net_write, &net } };
        pipeline_t *p = pipeline_create(SLOT, 16, s, 1);
        uint8_t *buf;
        for (int i = 0; i < 16; i++) { pipeline_acquire(p, &buf, 0); memcpy(buf, in, SLOT); pipeline_submit(p, SLOT); }
        pipeline_finish(p, 1);
        CHECK(net.calls < 16, "most queued slots were skipped");
        pipeline_destroy(p);
        free(net.data);
    }

    char cmd[400]; snprintf(cmd, sizeof cmd, "rm -rf %s", dir);
    if (system(cmd) != 0) { }
    free(in);
    printf(failures ? "\nFAILED (%d)\n" : "\nALL PASSED\n", failures);
    return failures != 0;
}
