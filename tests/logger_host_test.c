/* Host-side test for logger.c (run via `make test`). */
#include "logger.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { printf("  FAIL: %s\n", msg); failures++; } \
                              else printf("  ok:   %s\n", msg); } while (0)

#define THREADS 4
#define LINES_PER_THREAD 2000

static char *slurp(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) { *len = 0; return NULL; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    *len = fread(b, 1, (size_t)n, f);
    b[*len] = 0;
    fclose(f);
    return b;
}

static void *spam(void *arg) {
    long id = (long)arg;
    for (int i = 0; i < LINES_PER_THREAD; i++)
        log_info("T%ld line %04d payload-ABCDEFGHIJKLMNOPQRSTUVWXYZ\n", id, i);
    return NULL;
}

/* A line is intact if it is exactly what spam() writes (no interleaving). */
static int count_intact(const char *buf) {
    int good = 0;
    const char *p = buf;
    while (p && *p) {
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        long id; int i; char tail[64];
        if ((size_t)(nl - p) < 80 &&
            sscanf(p, "T%ld line %d %63s", &id, &i, tail) == 3 &&
            strncmp(tail, "payload-ABCDEFGHIJKLMNOPQRSTUVWXYZ", 34) == 0 &&
            nl - p == (long)strlen("T0 line 0000 payload-ABCDEFGHIJKLMNOPQRSTUVWXYZ"))
            good++;
        p = nl + 1;
    }
    return good;
}

int main(void) {
    char dir[] = "/tmp/ps3ripper_logtest_XXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    char log_path[256], old_path[260];
    snprintf(log_path, sizeof log_path, "%s/ripper.log", dir);
    snprintf(old_path, sizeof old_path, "%s.1", log_path);

    /* UDP receiver on an ephemeral localhost port */
    int rx = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    bind(rx, (struct sockaddr *)&a, sizeof a);
    socklen_t al = sizeof a;
    getsockname(rx, (struct sockaddr *)&a, &al);
    struct timeval tv = { 1, 0 };
    setsockopt(rx, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);

    printf("[1] init, file + UDP output, one newline per line\n");
    logger_config_t cfg = { dir, "127.0.0.1", ntohs(a.sin_port), 64 * 1024, 0, 1 };   /* sync_each_line on */
    CHECK(logger_init(&cfg) == 0, "logger_init succeeds");
    log_info("hello %d\n", 42);
    log_info("no newline");
    log_error("bad thing %s", "x");
    char dgram[2048];
    ssize_t n = recv(rx, dgram, sizeof dgram - 1, 0);
    dgram[n > 0 ? n : 0] = 0;
    CHECK(n > 0 && strcmp(dgram, "hello 42\n") == 0, "UDP datagram = exactly \"hello 42\\n\"");
    n = recv(rx, dgram, sizeof dgram - 1, 0); dgram[n > 0 ? n : 0] = 0;
    CHECK(strcmp(dgram, "no newline\n") == 0, "newline added when missing");
    n = recv(rx, dgram, sizeof dgram - 1, 0); dgram[n > 0 ? n : 0] = 0;
    CHECK(strcmp(dgram, "ERROR bad thing x\n") == 0, "log_error lines are prefixed ERROR");

    printf("[2] over-long message is truncated, not overflowed\n");
    char big[5000]; memset(big, 'A', sizeof big - 1); big[sizeof big - 1] = 0;
    log_info("%s", big);
    n = recv(rx, dgram, sizeof dgram - 1, 0); dgram[n > 0 ? n : 0] = 0;
    CHECK(n == LOG_LINE_MAX && dgram[n - 1] == '\n', "line clamped to LOG_LINE_MAX incl. newline");

    printf("[3] %d threads x %d lines with rotation at 64 KiB\n", THREADS, LINES_PER_THREAD);
    pthread_t t[THREADS];
    for (long i = 0; i < THREADS; i++) pthread_create(&t[i], NULL, spam, (void *)i);
    for (int i = 0; i < THREADS; i++) pthread_join(t[i], NULL);
    logger_close();

    size_t l1, l2;
    char *cur = slurp(log_path, &l1), *old = slurp(old_path, &l2);
    CHECK(cur && old, "ripper.log and ripper.log.1 both exist (rotation happened)");
    CHECK(l1 <= 64 * 1024 + LOG_LINE_MAX && l2 <= 64 * 1024 + LOG_LINE_MAX, "no file exceeds the rotate limit by more than one line");
    int intact = count_intact(cur) + count_intact(old);
    int lines = 0;
    for (const char *s = cur; s && *s; s++) lines += *s == '\n';
    for (const char *s = old; s && *s; s++) lines += *s == '\n';
    CHECK(intact > 0 && intact == lines, "every line in both files is whole and non-interleaved");
    char msg[128];
    snprintf(msg, sizeof msg, "%d intact lines in the two newest files (older ones rotated away)", intact);
    printf("  info: %s\n", msg);
    free(cur); free(old);

    printf("[4] logging after close falls back to console, no crash\n");
    log_info("after close (expected on stdout)");
    CHECK(1, "no crash");

    close(rx);
    char cmd[300]; snprintf(cmd, sizeof cmd, "rm -rf %s", dir);
    if (system(cmd) != 0) { }
    printf(failures ? "\nFAILED (%d)\n" : "\nALL PASSED\n", failures);
    return failures != 0;
}
