/* Host stand-in for src/streamer.c (which needs the PS3 network stack).
 * Captures what would have been sent and can simulate a dead or dying server. */
#include "streamer.h"
#include <stdlib.h>
#include <string.h>

int      stub_server_up = 1;          /* streamer_init fails when 0 */
long     stub_fail_after_sends = -1;  /* streamer_send fails after N calls (-1 = never) */
uint8_t *stub_received = NULL;
size_t   stub_received_len = 0;
static size_t cap = 0;
static long sends = 0;
static int open_ = 0;

int streamer_init(const char *host, uint16_t port) {
    (void)host; (void)port;
    sends = 0;
    stub_received_len = 0;
    if (!stub_server_up) return -1;
    open_ = 1;
    return 0;
}

int streamer_send(const uint8_t *data, size_t length) {
    if (!open_) return -1;
    if (stub_fail_after_sends >= 0 && sends >= stub_fail_after_sends) return -1;
    if (stub_received_len + length > cap) {
        cap = (stub_received_len + length) * 2;
        stub_received = realloc(stub_received, cap);
    }
    memcpy(stub_received + stub_received_len, data, length);
    stub_received_len += length;
    sends++;
    return 0;
}

void streamer_close(void) { open_ = 0; }
