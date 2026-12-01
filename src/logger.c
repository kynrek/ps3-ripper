#include "logger.h"
#include "osal.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/time.h>      /* PSL1GHT's sys/socket.h needs struct timeval declared first */
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define DEFAULT_MAX_BYTES (5u * 1024 * 1024)
#define LOG_NAME          "ripper.log"

static struct {
    int ready;
    os_sem_t lock;                     /* binary semaphore used as a mutex */
    int fd;
    size_t size;
    size_t max_bytes;
    char path[256];
    char path_old[260];
    int udp;
    struct sockaddr_in udp_addr;
    int echo;
    int sync_each;
} g = { .fd = -1, .udp = -1 };

static void (*volatile g_hook)(int is_error, const char *line);

void logger_set_line_hook(void (*hook)(int is_error, const char *line)) {
    g_hook = hook;
}

static int open_log(int truncate) {
    g.fd = open(g.path, O_WRONLY | O_CREAT | O_APPEND | (truncate ? O_TRUNC : 0), 0666);
    if (g.fd < 0) return -1;
    off_t end = lseek(g.fd, 0, SEEK_END);
    g.size = end > 0 ? (size_t)end : 0;
    return 0;
}

/* ripper.log -> ripper.log.1 (replacing any older .1), then start a new file. */
static void rotate(void) {
    close(g.fd);
    g.fd = -1;
    unlink(g.path_old);                /* lv2 rename may refuse to overwrite */
    rename(g.path, g.path_old);
    open_log(1);
}

int logger_init(const logger_config_t *cfg) {
    if (g.ready) return 0;
    g.echo = cfg->echo_console;
    g.sync_each = cfg->sync_each_line;
    g.max_bytes = cfg->max_bytes ? cfg->max_bytes : DEFAULT_MAX_BYTES;

    if (cfg->dir) {
        if (mkdir(cfg->dir, 0777) != 0 && errno != EEXIST) {
            /* lv2 may report other codes for an existing dir; open() decides */
        }
        snprintf(g.path, sizeof g.path, "%s/" LOG_NAME, cfg->dir);
        snprintf(g.path_old, sizeof g.path_old, "%s.1", g.path);
        if (open_log(0) == 0 && g.size >= g.max_bytes) rotate();
    }

    if (cfg->udp_host) {
        memset(&g.udp_addr, 0, sizeof g.udp_addr);
        g.udp_addr.sin_family = AF_INET;
        g.udp_addr.sin_port = htons(cfg->udp_port);
        g.udp_addr.sin_addr.s_addr = inet_addr(cfg->udp_host);
        if (g.udp_addr.sin_addr.s_addr != INADDR_NONE)
            g.udp = socket(AF_INET, SOCK_DGRAM, 0);
    }

    if (os_sem_init(&g.lock, 1, 1, "logmx") != 0) {
        if (g.fd >= 0) close(g.fd);
        if (g.udp >= 0) close(g.udp);
        g.fd = g.udp = -1;
        return -1;
    }
    g.ready = 1;
    return (g.fd >= 0 || g.udp >= 0) ? 0 : -1;
}

void logger_close(void) {
    if (!g.ready) return;
    os_sem_wait(&g.lock, 0);
    g.ready = 0;
    if (g.fd >= 0)  { fsync(g.fd); close(g.fd); }
    if (g.udp >= 0) close(g.udp);
    g.fd = g.udp = -1;
    os_sem_post(&g.lock);
    os_sem_destroy(&g.lock);
}

static void emit(int is_error, const char *fmt, va_list ap) {
    char line[LOG_LINE_MAX + 8];
    size_t n = 0;

    if (is_error) { memcpy(line, "ERROR ", 6); n = 6; }

    int r = vsnprintf(line + n, LOG_LINE_MAX - n, fmt, ap);
    if (r < 0) return;
    /* vsnprintf returns the length it WANTED; clamp to what was stored. */
    n += ((size_t)r < LOG_LINE_MAX - n) ? (size_t)r : LOG_LINE_MAX - n - 1;
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) n--;
    line[n++] = '\n';                  /* exactly one newline per line */
    line[n] = '\0';

    if (g.echo || !g.ready) {
        FILE *out = is_error ? stderr : stdout;
        fwrite(line, 1, n, out);
        fflush(out);
    }
    void (*hook)(int, const char *) = g_hook;
    if (hook) hook(is_error, line);
    if (!g.ready) return;

    os_sem_wait(&g.lock, 0);
    if (g.fd >= 0) {
        ssize_t w = write(g.fd, line, n);      /* one write per line */
        if (w > 0) g.size += (size_t)w;
        if (g.sync_each) fsync(g.fd);
        if (g.size >= g.max_bytes) rotate();
    }
    if (g.udp >= 0)
        sendto(g.udp, line, n, 0, (struct sockaddr *)&g.udp_addr, sizeof g.udp_addr);
    os_sem_post(&g.lock);
}

void log_info(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    emit(0, fmt, ap);
    va_end(ap);
}

void log_error(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    emit(1, fmt, ap);
    va_end(ap);
}
