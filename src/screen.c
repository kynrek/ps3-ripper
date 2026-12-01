/* On-screen status console.
 *
 * The RSX setup (init_screen / flip / wait_rsx_idle) is adapted from
 * psl1ght/samples/network/ps3load/source/rsxutil.c:
 *   Copyright (c) 2011 PSL1GHT Development Team, MIT License
 *   (see psl1ght/LICENSE).
 * Font: include/font8x16.h, generated from the public-domain X11 misc-fixed
 * console font (scripts/gen_font.py). */
#include "screen.h"
#include "osal.h"
#include "font8x16.h"
#include <stdio.h>
#include <string.h>
#include <malloc.h>
#include <unistd.h>
#include <sys/time.h>
#include <rsx/rsx.h>
#include <sysutil/video.h>
#include "bootmark.h"
#include "logger.h"
/* scripts/ps3_test_loop.sh writes include/build_tag.h with a unique tag per
 * build, so each automated hardware run can be told apart in the logs. */
#if defined(__has_include)
#if __has_include("build_tag.h")
#include "build_tag.h"
#endif
#endif
#ifndef BUILD_TAG
#define BUILD_TAG "dev"
#endif

#define CB_SIZE        0x100000
#define HOST_SIZE      (32 * 1024 * 1024)
#define GCM_LABEL_INDEX 255

#define MAX_LINES      64
#define LINE_CHARS     160
/* Dark blue, not near-black: on an SD/SCART TV "our screen is up" must be
 * obvious at a glance, distinct from a black "nothing" screen. */
#define BG_COLOR       0x00183068u
#define TEXT_COLOR     0x00f0f0f0u
#define ERR_COLOR      0x00ff7070u
#define BAR_TEXT       0x00000000u
#define MIN_FRAME_US   50000            /* redraw/flip at most 20x per second */
/* A flip normally completes within one or two frames (<= 40 ms at 50 Hz).
 * Hardware runs 5-6 (480i interlaced SCART): the first flip completed, the
 * second never did. The wait is bounded; on timeout we stop flipping and draw
 * straight into the frame buffers ("direct mode"): the display scans out of
 * VRAM continuously, so CPU writes show up without any further flips. */
#define FLIP_TIMEOUT_US 500000
#define FLIP_DIAG_COUNT 4               /* log timing for the first few flips */

static gcmContextData *context;
static u32 width, height, pitch;
static u32 *color_buffer[2];
static u32 color_offset[2];
static u32 *depth_buffer;
static u32 depth_offset, depth_pitch;
static u32 curr_fb, first_fb = 1;
static u32 label_val = 1;
static void *host_mem;
static int ready;
static int rsx_stuck;                       /* set when a flip timed out */
static int direct_mode;                     /* no more flips: draw into both buffers */
static unsigned flips_done, flips_issued;
static uint64_t flip_issued_us;

/* Text state (shared with logger threads) */
static os_sem_t lock;
static char title_text[64];
static char status_text[64];
static uint32_t bar_color = SCREEN_YELLOW;
static char lines[MAX_LINES][LINE_CHARS];
static uint8_t line_err[MAX_LINES];
static unsigned line_count, line_head;      /* ring buffer */
static unsigned content_gen = 1;
static unsigned drawn_gen[2];
static uint64_t last_frame_us;

/* ------------------------------------------------- RSX (from rsxutil.c) */

static void wait_finish(void) {
    rsxSetWriteBackendLabel(context, GCM_LABEL_INDEX, label_val);
    rsxFlushBuffer(context);
    while (*(vu32 *)gcmGetLabelAddress(GCM_LABEL_INDEX) != label_val)
        usleep(30);
    ++label_val;
}

static void wait_rsx_idle(void) {
    rsxSetWriteBackendLabel(context, GCM_LABEL_INDEX, label_val);
    rsxSetWaitLabel(context, GCM_LABEL_INDEX, label_val);
    ++label_val;
    wait_finish();
}

/* No render target is set: all drawing is done by the CPU straight into the
 * frame buffers, like the stock videoTest sample (which works on hardware).
 * Hardware run 8 dropped the per-flip rsxSetSurface() call that the ps3load
 * sample makes, to rule it out as the reason flips stop on the console. */

static uint64_t now_us(void);

static int wait_flip(void) {
#ifdef SCREEN_TEST_FLIP_TIMEOUT                 /* exercise the fallback in RPCS3 */
    if (flips_done >= 3) { usleep(FLIP_TIMEOUT_US); return -1; }
#endif
    uint64_t start = now_us();
    while (gcmGetFlipStatus() != 0) {
        if (now_us() - start > FLIP_TIMEOUT_US) return -1;
        usleep(200);
    }
    gcmResetFlipStatus();
    flips_done++;
    if (flips_done <= FLIP_DIAG_COUNT) {
        u8 shown = 0xff;
        gcmGetCurrentDisplayBufferId(&shown);
        char msg[128];
        snprintf(msg, sizeof msg, "screen: flip %u done %u ms after issue; display buffer %u",
                 flips_done, (unsigned)((now_us() - flip_issued_us) / 1000), shown);
        bootmark(msg);
    }
    return 0;
}

/* Called with the screen lock NOT held. Stops flipping for good and switches
 * to drawing directly into the frame buffers. */
static void enter_direct_mode(void) {
    u8 shown = 0xff;
    s32 id_rc = gcmGetCurrentDisplayBufferId(&shown);
    /* put != get means the RSX stopped partway through the command buffer
     * (stalled on a command); put == get means it ran everything we sent
     * and the flip itself was never performed at vblank. */
    gcmControlRegister volatile *ctrl = gcmGetControlRegister();
    char msg[256];
    snprintf(msg, sizeof msg,
             "screen: flip %u never completed (status %u, %u done, display buffer %u rc %d; "
             "rsx put 0x%x get 0x%x ref 0x%x); switching to direct drawing",
             flips_issued, (unsigned)gcmGetFlipStatus(), flips_done, shown, (int)id_rc,
             ctrl ? (unsigned)ctrl->put : 0u, ctrl ? (unsigned)ctrl->get : 0u,
             ctrl ? (unsigned)ctrl->ref : 0u);
    rsx_stuck = 1;
    direct_mode = 1;
    drawn_gen[0] = drawn_gen[1] = 0;       /* repaint both buffers */
    bootmark(msg);
    log_error("[SCREEN] %s", msg);
}

static void flip(void) {
    if (direct_mode) return;
    if (!first_fb) {
        if (wait_flip() != 0) { enter_direct_mode(); return; }
    } else gcmResetFlipStatus();
    s32 rc = gcmSetFlip(context, curr_fb);
    rsxFlushBuffer(context);
    flip_issued_us = now_us();
    if (++flips_issued <= FLIP_DIAG_COUNT || rc != 0) {
        char msg[96];
        snprintf(msg, sizeof msg, "screen: flip %u issued (buffer %u, gcmSetFlip rc %d)",
                 flips_issued, curr_fb, (int)rc);
        bootmark(msg);
    }
    gcmSetWaitFlip(context);
    curr_fb ^= 1;
    first_fb = 0;
}

/* ------------------------------------------------------------- drawing */

static uint64_t now_us(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000000u + (uint64_t)tv.tv_usec;
}

static void fill_rect(u32 *fb, u32 x, u32 y, u32 w, u32 h, u32 color) {
    if (x >= width || y >= height) return;
    if (x + w > width) w = width - x;
    if (y + h > height) h = height - y;
    for (u32 j = 0; j < h; j++) {
        u32 *row = fb + (size_t)(y + j) * (pitch / 4) + x;
        for (u32 i = 0; i < w; i++) row[i] = color;
    }
}

static void draw_text(u32 *fb, u32 x, u32 y, u32 scale, const char *s, u32 color, u32 max_chars) {
    for (u32 n = 0; *s && n < max_chars; s++, n++) {
        unsigned char c = (unsigned char)*s;
        if (c < FONT_FIRST || c > FONT_LAST) c = '?';
        const uint8_t *g = font8x16[c - FONT_FIRST];
        u32 cx = x + n * FONT_W * scale;
        if (cx + FONT_W * scale > width) break;
        for (u32 r = 0; r < FONT_H; r++) {
            uint8_t bits = g[r];
            if (!bits) continue;
            for (u32 b = 0; b < FONT_W; b++)
                if (bits & (0x80 >> b))
                    fill_rect(fb, cx + b * scale, y + r * scale, scale, scale, color);
        }
    }
}

static void render(u32 *fb) {
    char snap_lines[MAX_LINES][LINE_CHARS];
    uint8_t snap_err[MAX_LINES];
    char snap_title[64], snap_status[64];
    uint32_t snap_bar;
    unsigned count, head;

    os_sem_wait(&lock, 0);
    memcpy(snap_lines, lines, sizeof lines);
    memcpy(snap_err, line_err, sizeof line_err);
    memcpy(snap_title, title_text, sizeof snap_title);
    memcpy(snap_status, status_text, sizeof snap_status);
    snap_bar = bar_color;
    count = line_count;
    head = line_head;
    os_sem_post(&lock);

    u32 scale = height >= 1080 ? 3 : height >= 720 ? 2 : 1;
    u32 cw = FONT_W * scale, ch = FONT_H * scale;
    /* TV overscan margins. 5% was not enough on a real CRT (hardware run 8,
     * Sony Trinitron over RGB SCART at 480i: about 1-2 characters were lost on
     * the left and 4+ on the right), so use 12.5% left/right and 7% top/bottom. */
    u32 mx = width / 8, my = height * 7 / 100;
    u32 cols = (width - 2 * mx) / cw;
    u32 rows = (height - 2 * my) / ch;

    fill_rect(fb, 0, 0, width, height, BG_COLOR);

    /* title bar */
    fill_rect(fb, mx, my, width - 2 * mx, ch + 2 * scale, snap_bar);
    char bar[256];
    snprintf(bar, sizeof bar, "PS3 Ripper - %s", snap_title);
    draw_text(fb, mx + cw / 2, my + scale, scale, bar, BAR_TEXT, cols);
    size_t sl = strlen(snap_status);
    if (sl < cols)
        draw_text(fb, mx + (cols - (u32)sl) * cw - cw / 2, my + scale, scale, snap_status, BAR_TEXT, cols);

    /* Newest lines at the bottom. Long lines wrap (at 480i only ~80 columns
     * fit), so walk back from the newest line until the screen is full. */
    u32 avail = rows > 2 ? rows - 2 : 0;
    if (cols < 3 || avail == 0) return;
    u32 used = 0;
    unsigned first = count;                 /* oldest line index (0..count) shown */
    for (unsigned k = 0; k < count; k++) {
        unsigned idx = (head + MAX_LINES - 1 - k) % MAX_LINES;
        size_t len = strlen(snap_lines[idx]);
        /* first row holds cols chars, continuation rows cols-2 (indented) */
        u32 need = len <= cols ? 1 : 1 + (u32)((len - cols + cols - 3) / (cols - 2));
        if (used + need > avail) break;
        used += need;
        first = count - 1 - k;
    }
    u32 row = 0;
    for (unsigned i = first; i < count; i++) {
        unsigned idx = (head + MAX_LINES - count + i) % MAX_LINES;
        const char *s = snap_lines[idx];
        size_t len = strlen(s);
        u32 color = snap_err[idx] ? ERR_COLOR : TEXT_COLOR;
        size_t off = 0;
        do {
            draw_text(fb, off ? mx + 2 * cw : mx, my + (2 + row) * ch, scale, s + off, color,
                      off ? cols - 2 : cols);
            off += off ? cols - 2 : cols;   /* continuation rows are indented */
            row++;
        } while (off < len && row < avail);
    }
}

/* --------------------------------------------------------------- public */

int screen_init(const char *title) {
    if (ready) return 0;
    if (os_sem_init(&lock, 1, 1, "scrmx") != 0) return -1;
    snprintf(title_text, sizeof title_text, "%s", title ? title : "");
    snprintf(status_text, sizeof status_text, "starting");

    host_mem = memalign(1024 * 1024, HOST_SIZE);
    if (!host_mem) return -1;
    if (rsxInit(&context, CB_SIZE, HOST_SIZE, host_mem) != 0 || !context) return -1;

    videoState state;
    videoResolution res;
    if (videoGetState(0, 0, &state) != 0) return -1;
    if (videoGetResolution(state.displayMode.resolution, &res) != 0) return -1;

    videoConfiguration vconfig;
    memset(&vconfig, 0, sizeof vconfig);
    vconfig.resolution = state.displayMode.resolution;
    vconfig.format = VIDEO_BUFFER_FORMAT_XRGB;
    vconfig.pitch = res.width * sizeof(u32);
    vconfig.aspect = state.displayMode.aspect;    /* as the videoTest sample does */

    {
        char vm[160];
        snprintf(vm, sizeof vm, "screen: video state=%u res_id=%u %ux%u scan=%u conv=%u aspect=%u rates=0x%x",
                 state.state, state.displayMode.resolution, res.width, res.height,
                 state.displayMode.scanMode, state.displayMode.conversion,
                 state.displayMode.aspect, state.displayMode.refreshRates);
        bootmark(vm);
    }

    bootmark("screen: build " BUILD_TAG ", gcc " __VERSION__);
    wait_rsx_idle();
    if (videoConfigure(0, &vconfig, NULL, 0) != 0) return -1;
    videoGetState(0, 0, &state);
    {
        videoConfiguration cur;
        memset(&cur, 0, sizeof cur);
        s32 crc = videoGetConfiguration(0, &cur, NULL);
        char vm[160];
        snprintf(vm, sizeof vm, "screen: after configure state=%u scan=%u aspect=%u; config rc %d res_id=%u fmt=%u aspect=%u pitch=%u",
                 state.state, state.displayMode.scanMode, state.displayMode.aspect,
                 (int)crc, cur.resolution, cur.format, cur.aspect, (unsigned)cur.pitch);
        bootmark(vm);
    }
    gcmSetFlipMode(GCM_FLIP_VSYNC);

    width = res.width;
    height = res.height;
    pitch = width * sizeof(u32);
    for (int i = 0; i < 2; i++) {
        color_buffer[i] = (u32 *)rsxMemalign(64, height * pitch);
        if (!color_buffer[i]) return -1;
        rsxAddressToOffset(color_buffer[i], &color_offset[i]);
        gcmSetDisplayBuffer(i, color_offset[i], pitch, width, height);
    }
    depth_pitch = width * sizeof(u32);
    depth_buffer = (u32 *)rsxMemalign(64, height * depth_pitch * 2);
    if (!depth_buffer) return -1;
    rsxAddressToOffset(depth_buffer, &depth_offset);

    ready = 1;
    screen_update();        /* first frame right away */
    return 0;
}

void screen_set_status(const char *status, uint32_t color) {
    if (!ready) return;
    os_sem_wait(&lock, 0);
    snprintf(status_text, sizeof status_text, "%s", status);
    bar_color = color;
    content_gen++;
    os_sem_post(&lock);
}

void screen_add_line(int is_error, const char *line) {
    if (!ready) return;
    os_sem_wait(&lock, 0);
    char *dst = lines[line_head];
    size_t n = 0;
    for (; line[n] && line[n] != '\n' && n < LINE_CHARS - 1; n++) dst[n] = line[n];
    dst[n] = 0;
    line_err[line_head] = (uint8_t)(is_error != 0);
    line_head = (line_head + 1) % MAX_LINES;
    if (line_count < MAX_LINES) line_count++;
    content_gen++;
    os_sem_post(&lock);
}

void screen_update(void) {
    if (!ready) return;
    uint64_t t = now_us();
    if (!first_fb && t - last_frame_us < MIN_FRAME_US) return;
    last_frame_us = t;

    os_sem_wait(&lock, 0);
    unsigned gen = content_gen;
    os_sem_post(&lock);

    if (direct_mode) {
        /* No flips any more. Whichever buffer is on screen, draw into it
         * directly (both, since the display id may be unreliable here). */
        for (int i = 0; i < 2; i++)
            if (drawn_gen[i] != gen) { render(color_buffer[i]); drawn_gen[i] = gen; }
        static int readback_done;
        if (!readback_done) {           /* did the CPU writes land in VRAM? */
            readback_done = 1;
            char msg[160];
            snprintf(msg, sizeof msg,
                     "screen: direct readback buf0 0x%08x 0x%08x buf1 0x%08x (expect bg 0x%08x)",
                     (unsigned)color_buffer[0][0],
                     (unsigned)color_buffer[0][(height / 2) * (pitch / 4) + width / 2],
                     (unsigned)color_buffer[1][0], (unsigned)BG_COLOR);
            bootmark(msg);
        }
        return;
    }

    /* Each of the two buffers is redrawn only when the text changed since
     * that buffer was last drawn; otherwise we just keep flipping. */
    if (drawn_gen[curr_fb] != gen) {
        render(color_buffer[curr_fb]);
        drawn_gen[curr_fb] = gen;
    }
    flip();
}

void screen_shutdown(void) {
    /* If a flip timed out the RSX is not processing commands, and
     * rsxFinish() would wait forever: leave it to process exit. */
    if (rsx_stuck || !ready) return;
    ready = 0;
    gcmSetWaitFlip(context);
    rsxFinish(context, 1);
    os_sem_destroy(&lock);
}
