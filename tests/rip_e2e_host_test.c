/* End-to-end host test: fake disc image -> disc_reader -> ripper -> pipeline
 * -> local .iso + (stub) server, plus SHA-256 vectors and the probe. */
#include "ripper.h"
#include "probe.h"
#include "sha256.h"
#include "disc_reader.h"
#include "logger.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

extern int      stub_server_up;
extern long     stub_fail_after_sends;
extern uint8_t *stub_received;
extern size_t   stub_received_len;

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL: %s\n", msg); failures++; } \
                              else printf("  ok:   %s\n", msg); } while (0)

static char dir[64];
static uint8_t *img;
static size_t img_len;

static void sha_of(const void *p, size_t n, char hex[65]) {
    sha256_t s; uint8_t d[32];
    sha256_init(&s); sha256_update(&s, p, n); sha256_final(&s, d); sha256_hex(d, hex);
}

static int file_matches(const char *path, const uint8_t *want, size_t n) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t *b = malloc(n + 1);
    size_t got = fread(b, 1, n + 1, f);
    fclose(f);
    int ok = got == n && memcmp(b, want, n) == 0;
    free(b);
    return ok;
}

static int exists(const char *p) { struct stat st; return stat(p, &st) == 0; }

static int abort_calls, abort_at;
static int abort_after_n(void) { return ++abort_calls > abort_at; }

static int rip(const char *name, const char *src, int server) {
    char srcpath[128];
    snprintf(srcpath, sizeof srcpath, "%s/%s", dir, src);
    ripper_config_t c = {
        .source_path = srcpath, .target_host = server ? "127.0.0.1" : NULL, .target_port = 1,
        .local_dir = dir, .rip_name = name, .ring_slots = 6,
        .decrypt_ctx = { .mode = DECRYPT_MODE_NONE }, .should_abort = NULL,
    };
    return start_ripping(&c);
}

int main(void) {
    logger_config_t lc = { 0 };            /* console only */
    lc.echo_console = 0;
    logger_init(&lc);

    printf("[0] SHA-256 against FIPS 180-4 / NIST vectors\n");
    {
        char hex[65];
        sha_of("abc", 3, hex);
        CHECK(!strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "\"abc\"");
        sha_of("", 0, hex);
        CHECK(!strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"), "empty string");
        const char *m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
        sha_of(m, strlen(m), hex);
        CHECK(!strcmp(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"), "448-bit message");
        sha256_t s; uint8_t d[32]; uint8_t a[1000]; memset(a, 'a', sizeof a);
        sha256_init(&s);
        for (int i = 0; i < 1000; i++) sha256_update(&s, a, sizeof a);   /* 1,000,000 x 'a' */
        sha256_final(&s, d); sha256_hex(d, hex);
        CHECK(!strcmp(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"), "one million 'a'");
    }

    strcpy(dir, "/tmp/ps3ripper_e2e_XXXXXX");
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }

    /* Fake disc: 2,300 sectors (4.5 chunks of 510) with UDF descriptors at LBA 16-18. */
    img_len = 2300u * 2048u;
    img = malloc(img_len);
    for (size_t i = 0; i < img_len; i++) img[i] = (uint8_t)((i * 2654435761u) >> 11);
    memcpy(img + 16 * 2048 + 1, "BEA01", 5); img[16 * 2048] = 0;
    memcpy(img + 17 * 2048 + 1, "NSR02", 5); img[17 * 2048] = 0;
    memcpy(img + 18 * 2048 + 1, "TEA01", 5); img[18 * 2048] = 0;
    char p[256];
    snprintf(p, sizeof p, "%s/disc.iso", dir);
    FILE *f = fopen(p, "wb"); fwrite(img, 1, img_len, f); fclose(f);

    printf("[1] full rip, local + server\n");
    stub_server_up = 1; stub_fail_after_sends = -1;
    CHECK(rip("r1", "disc.iso", 1) == 0, "start_ripping returns 0");
    snprintf(p, sizeof p, "%s/r1.iso", dir);
    CHECK(file_matches(p, img, img_len), "local r1.iso is byte-identical to the disc");
    CHECK(stub_received_len == img_len && !memcmp(stub_received, img, img_len), "server received every byte, in order");

    printf("[2] server unreachable -> local only\n");
    stub_server_up = 0;
    CHECK(rip("r2", "disc.iso", 1) == 0, "returns 0 (local copy complete)");
    snprintf(p, sizeof p, "%s/r2.iso", dir);
    CHECK(file_matches(p, img, img_len), "local r2.iso is byte-identical");

    printf("[3] server dies mid-rip -> local still complete\n");
    stub_server_up = 1; stub_fail_after_sends = 2;
    CHECK(rip("r3", "disc.iso", 1) == 0, "returns 0 (local copy complete)");
    snprintf(p, sizeof p, "%s/r3.iso", dir);
    CHECK(file_matches(p, img, img_len), "local r3.iso is byte-identical");
    CHECK(stub_received_len < img_len, "server copy is incomplete (as expected)");

    printf("[4] missing source -> error, no files created\n");
    CHECK(rip("r4", "nope.iso", 0) == -1, "returns -1");
    snprintf(p, sizeof p, "%s/r4.iso.part", dir);
    CHECK(!exists(p), "no r4.iso.part created");

    printf("[5] abort mid-rip -> .part kept, no .iso\n");
    {
        char srcpath[128]; snprintf(srcpath, sizeof srcpath, "%s/disc.iso", dir);
        abort_calls = 0; abort_at = 2;
        ripper_config_t c = { .source_path = srcpath, .local_dir = dir, .rip_name = "r5", .ring_slots = 6,
                              .decrypt_ctx = { .mode = DECRYPT_MODE_NONE }, .should_abort = abort_after_n };
        CHECK(start_ripping(&c) == -1, "returns -1");
        snprintf(p, sizeof p, "%s/r5.iso.part", dir);
        char q[256]; snprintf(q, sizeof q, "%s/r5.iso", dir);
        CHECK(exists(p) && !exists(q), "r5.iso.part kept, no r5.iso");
        CHECK(file_matches(p, img, 2u * 510u * 2048u), ".part holds exactly the 2 chunks read before abort");
    }

    printf("[6] \"bd:\" backend refuses safely (not implemented)\n");
    {
        disc_reader_t *d = (disc_reader_t *)1;
        CHECK(disc_open(&d, DISC_BD_SOURCE) == -1 && d == NULL, "disc_open(\"bd:\") returns -1");
    }

    printf("[7] probe on the fake disc (1 MiB + partial chunk)\n");
    {
        char srcpath[128]; snprintf(srcpath, sizeof srcpath, "%s/disc.iso", dir);
        probe_config_t pc = { .source = srcpath, .out_dir = dir, .probe_bytes = 1300u * 2048u };
        probe_result_t pr;
        CHECK(run_probe(&pc, &pr) == 0, "run_probe returns 0");
        CHECK(pr.found_udf && !pr.found_iso9660, "UDF descriptors found, ISO 9660 not");
        CHECK(pr.bytes_read == 1300u * 2048u, "read exactly the requested bytes");
        char want[65]; sha_of(img, 1300u * 2048u, want);
        CHECK(!strcmp(pr.sha256_hex, want), "probe SHA-256 matches the image prefix");
        snprintf(p, sizeof p, "%s/probe.bin", dir);
        CHECK(file_matches(p, img, 1300u * 2048u), "probe.bin is byte-identical to the image prefix");
    }

    printf("[8] probe with a source smaller than the probe size\n");
    {
        char srcpath[128]; snprintf(srcpath, sizeof srcpath, "%s/disc.iso", dir);
        probe_config_t pc = { .source = srcpath, .out_dir = dir, .probe_bytes = 0 };   /* 64 MiB > 4.6 MiB */
        probe_result_t pr;
        CHECK(run_probe(&pc, &pr) == 0 && pr.bytes_read == img_len, "reads the whole (smaller) disc and succeeds");
    }

    char cmd[128]; snprintf(cmd, sizeof cmd, "rm -rf %s", dir);
    if (system(cmd) != 0) { }
    free(img); free(stub_received);
    logger_close();
    printf(failures ? "\nFAILED (%d)\n" : "\nALL PASSED\n", failures);
    return failures != 0;
}
