#include "disc_scanner.h"
#include "logger.h"
#include <sysutil/disc.h>
#include <sysutil/sysutil.h>
#include <stdio.h>

static disc_change_cb g_callback = NULL;

/* sysDisc* uses two callbacks with different signatures, so adapt them. */
static void on_eject(void) {
    if (g_callback) g_callback(DISC_EVENT_EJECTED, 0);
}

static void on_insert(u32 disc_type, char *title) {
    (void)title;
    if (g_callback) g_callback(DISC_EVENT_INSERTED, disc_type);
}

int init_disc_scanner(disc_change_cb callback) {
    g_callback = callback;
    s32 ret = sysDiscRegisterDiscChangeCallback(on_eject, on_insert);
    if (ret != 0) {
        log_error("[SCANNER] sysDiscRegisterDiscChangeCallback failed: 0x%x\n", ret);
        return -1;
    }
    log_info("[SCANNER] Initialized. Listening for disc changes...\n");
    return 0;
}

void poll_disc_scanner(void) {
    /* Disc-change and system (exit/XMB) callbacks are only delivered from here. */
    sysUtilCheckCallback();
}

void shutdown_disc_scanner(void) {
    sysDiscUnregisterDiscChangeCallback();
    g_callback = NULL;
}
