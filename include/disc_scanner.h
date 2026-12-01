#ifndef DISC_SCANNER_H
#define DISC_SCANNER_H

#include <stdint.h>

typedef enum {
    DISC_EVENT_EJECTED  = 0,
    DISC_EVENT_INSERTED = 1
} disc_event_t;

/* Called from inside poll_disc_scanner() (sysutil callback context).
 * Keep it short: set a flag and do the real work in the main loop. */
typedef void (*disc_change_cb)(disc_event_t event, uint32_t disc_type);

int  init_disc_scanner(disc_change_cb callback);
void poll_disc_scanner(void);   /* pumps sysUtilCheckCallback(); call often */
void shutdown_disc_scanner(void);

#endif
