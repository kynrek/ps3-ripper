#ifndef LOGGER_H
#define LOGGER_H
/* Line-oriented logger. printf output is invisible on a retail/CFW PS3, so
 * every line goes to:
 *   - a log file  <dir>/ripper.log   (rotated to ripper.log.1 at max_bytes)
 *   - a UDP datagram to udp_host:udp_port (listen with `nc -klu <port>`)
 *   - stdout (info) / stderr (error), optional
 * Thread-safe once logger_init() has run. Before that, lines go to the
 * console only. A trailing "\n" in the message is optional. */

#include <stdint.h>
#include <stddef.h>

#define LOG_LINE_MAX 1024              /* longer messages are truncated */

typedef struct {
    const char *dir;                   /* NULL = no log file */
    const char *udp_host;              /* NULL = no UDP; IPv4 dotted string */
    uint16_t udp_port;
    size_t max_bytes;                  /* rotate threshold; 0 = 5 MiB */
    int echo_console;                  /* also print to stdout/stderr */
    int sync_each_line;                /* fsync the file after every line (debug/probe runs) */
} logger_config_t;

/* Call once, from main(), after net_init_once() (needed for UDP).
 * Returns 0 if at least one output (file or UDP) is active. */
int  logger_init(const logger_config_t *cfg);
void logger_close(void);

/* Optional extra output (e.g. the on-screen console). Called for every line,
 * also before logger_init, from whichever thread logged it. NULL = none. */
void logger_set_line_hook(void (*hook)(int is_error, const char *line));

void log_info(const char *fmt, ...)  __attribute__((format(printf, 1, 2)));
void log_error(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
