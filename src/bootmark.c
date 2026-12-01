#include "bootmark.h"
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>

static void append(const char *line, int truncate) {
    int fd = open(BOOTMARK_PATH, O_WRONLY | O_CREAT | (truncate ? O_TRUNC : O_APPEND), 0666);
    if (fd < 0) return;
    ssize_t w = write(fd, line, strlen(line));
    (void)w;
    fsync(fd);
    close(fd);
}

void bootmark_reset(void) {
    append("", 1);
}

void bootmark(const char *step) {
    char line[160];
    snprintf(line, sizeof line, "%lu %s\n", (unsigned long)time(NULL), step);
    append(line, 0);
}
