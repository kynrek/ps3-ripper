#ifndef BOOTMARK_H
#define BOOTMARK_H
/* Crash-proof startup breadcrumbs.
 * Each call appends one line to BOOTMARK_PATH and fsyncs it, so the last
 * step reached survives a hang or a hard power-off. Uses /dev_hdd0/tmp,
 * which always exists, so it works before the logger (and its mkdir) runs.
 * Read it afterwards over FTP. */

#define BOOTMARK_PATH "/dev_hdd0/tmp/ps3ripper_boot.txt"

void bootmark_reset(void);              /* truncate; call first thing in main() */
void bootmark(const char *step);

#endif
