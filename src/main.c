#include "privilege_escalation.h"
#include "disc_scanner.h"
#include "logger.h"
#include "net_init.h"
#include "ripper.h"
#include "disc_reader.h"
#include "bootmark.h"
#include "screen.h"
#include <stdio.h>
#include <unistd.h>
#include <sys/process.h>
#include <sysutil/sysutil.h>

/* Same process parameters as the PSL1GHT graphics samples (priority, 1 MiB stack). */
SYS_PROCESS_PARAM(1001, 0x100000);

/* Where everything is stored / logged. */
#define APP_DIR        "/dev_hdd0/PS3RIPPER"
/* Debug log receiver on the LAN (the 3080). Listen with: nc -klu 5555 */
#define LOG_UDP_HOST   "192.168.1.186"
#define LOG_UDP_PORT   5555

#ifdef PROBE_ONLY
#define APP_MODE "probe"
#else
#define APP_MODE "ripper"
#endif

static volatile int g_exit_requested = 0;
static volatile int g_disc_inserted  = 0;

static void sysutil_cb(u64 status, u64 param, void *usrdata) {
    (void)param; (void)usrdata;
    if (status == SYSUTIL_EXIT_GAME) g_exit_requested = 1;
}

/* Runs inside sysUtilCheckCallback(): only record the event. Ripping here
 * would block the callback pump and the XMB "Quit" request for the whole rip. */
static void on_disc_change(disc_event_t event, uint32_t disc_type) {
    log_info("[MAIN] Disc %s (type %u)\n",
           event == DISC_EVENT_INSERTED ? "inserted" : "ejected", (unsigned)disc_type);
    g_disc_inserted = (event == DISC_EVENT_INSERTED);
}

static int rip_should_abort(void) {
    poll_disc_scanner();
    screen_update();
    return g_exit_requested || !g_disc_inserted;
}

#ifdef PROBE_ONLY
#include "probe.h"
#ifndef PROBE_SOURCE
#define PROBE_SOURCE DISC_BD_SOURCE
#endif
#define RESULT_SECONDS 30
static int probe_should_abort(void) {
    sysUtilCheckCallback();
    screen_update();
    return g_exit_requested;
}
#endif

/* Same teardown order as the PSL1GHT samples. */
static int shutdown_all(int rc) {
    bootmark("shutdown: begin");
    sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);
    logger_set_line_hook(NULL);
    logger_close();
    bootmark("shutdown: logger closed");
    screen_shutdown();
    bootmark("shutdown: screen closed");
    net_shutdown();
    bootmark("shutdown: network down, returning from main");
    return rc;
}

int main(void) {
    bootmark_reset();
    bootmark("main: entered");

    /* Screen first, so there is visible feedback as early as possible. */
    int scr_ok = screen_init(APP_MODE) == 0;
    bootmark(scr_ok ? "screen_init: ok" : "screen_init: FAILED");
    if (scr_ok) logger_set_line_hook(screen_add_line);
    log_info("[MAIN] Program started (%s build)", APP_MODE);
    screen_set_status("starting network", SCREEN_YELLOW);
    screen_update();

    /* Network next (the logger's UDP output needs it), then the logger.
     * Without the network the log file and the screen still work. */
    int net_ok = net_init_once() == 0;
    bootmark(net_ok ? "net_init_once: ok" : "net_init_once: FAILED");

    logger_config_t log_cfg = {
        .dir          = APP_DIR,
        .udp_host     = net_ok ? LOG_UDP_HOST : NULL,
        .udp_port     = LOG_UDP_PORT,
        .max_bytes    = 0,                       /* default 5 MiB, then ripper.log.1 */
        .echo_console = 1,
#ifdef PROBE_ONLY
        .sync_each_line = 1,                     /* short run: every line survives a hang */
#endif
    };
    int log_rc = logger_init(&log_cfg);
    bootmark(log_rc == 0 ? "logger_init: ok" : "logger_init: no outputs");
    log_info("[MAIN] Network %s; log file %s/ripper.log; UDP log to %s:%d",
             net_ok ? "up" : "DOWN", APP_DIR, LOG_UDP_HOST, LOG_UDP_PORT);
    if (log_rc != 0) log_error("[MAIN] Logger has no file or UDP output");
    bootmark("first log line written");

    sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, sysutil_cb, NULL);
    bootmark("sysutil callback registered");

#ifdef PROBE_ONLY
    /* `make probe` build: run the read-only probe once, show the result,
     * then return to the XMB. */
    {
        probe_config_t pc = {
            .source       = PROBE_SOURCE,
            .out_dir      = APP_DIR,
            .probe_bytes  = 0,                   /* 64 MiB */
            .should_abort = probe_should_abort,
        };
        probe_result_t pr;
        screen_set_status("probing...", SCREEN_YELLOW);
        screen_update();
        bootmark("probe: start");
        int rc = run_probe(&pc, &pr);
        bootmark(rc == 0 ? "probe: finished OK" : "probe: finished FAILED");
        screen_set_status(rc == 0 ? "PROBE OK" : "PROBE FAILED", rc == 0 ? SCREEN_GREEN : SCREEN_RED);
        log_info("[MAIN] Probe finished (%s). Returning to the XMB in %d s "
                 "(or PS button > Quit Game).", rc == 0 ? "OK" : "FAILED", RESULT_SECONDS);

        /* Keep the result on screen; stay responsive to the XMB. */
        for (int i = 0; i < RESULT_SECONDS * 20 && !g_exit_requested; i++) {
            sysUtilCheckCallback();
            screen_update();
            usleep(50 * 1000);
        }
        return shutdown_all(rc == 0 ? 0 : 1);
    }
#endif

    if (init_disc_scanner(on_disc_change) != 0)
        return shutdown_all(1);
    bootmark("disc scanner registered; entering main loop");
    screen_set_status("waiting for a disc", SCREEN_BLUE);

    while (!g_exit_requested) {
        poll_disc_scanner();

        if (g_disc_inserted) {
            ripper_config_t config = {
                .source_path  = DISC_BD_SOURCE,  /* BD backend not implemented yet: see updates.md */
                .target_host  = "192.168.1.9",   /* optional: rip continues locally if unreachable */
                .target_port  = 9999,
                .local_dir    = APP_DIR,         /* permanent local copy (internal drive) */
                .decrypt_ctx  = { .mode = DECRYPT_MODE_NONE },
                .should_abort = rip_should_abort,
            };
            screen_set_status("ripping", SCREEN_YELLOW);
            int rc = start_ripping(&config);
            screen_set_status(rc == 0 ? "rip done - waiting for a disc" : "rip FAILED - waiting for a disc",
                              rc == 0 ? SCREEN_GREEN : SCREEN_RED);
            g_disc_inserted = 0;                 /* one rip per insertion */
        }

        screen_update();
        usleep(50 * 1000);                       /* keeps the XMB and screen responsive */
    }

    log_info("[MAIN] Exit requested, shutting down");
    shutdown_disc_scanner();
    return shutdown_all(0);
}
