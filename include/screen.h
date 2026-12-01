#ifndef SCREEN_H
#define SCREEN_H
/* Minimal on-screen status console for the PS3 (no GPU drawing: the CPU
 * writes pixels straight into the RSX frame buffers, then flips).
 *
 *   +--------------------------------------------------------------+
 *   | PS3 Ripper - probe                         status text       |  <- colored bar
 *   | [MAIN] ... log lines, newest at the bottom, errors in red    |
 *   +--------------------------------------------------------------+
 *
 * screen_add_line() is thread-safe; everything else is main-thread only.
 * All calls are no-ops if screen_init() failed. PS3-only (not in host tests). */

#include <stdint.h>

#define SCREEN_YELLOW 0x00e0b000u
#define SCREEN_GREEN  0x0000a040u
#define SCREEN_RED    0x00c02020u
#define SCREEN_BLUE   0x002050a0u

int  screen_init(const char *title);
void screen_set_status(const char *status, uint32_t bar_color);
void screen_add_line(int is_error, const char *line);   /* logger hook */
/* Redraw if anything changed and flip; cheap to call often (rate-limited). */
void screen_update(void);
void screen_shutdown(void);

#endif
