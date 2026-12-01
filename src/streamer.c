#include "streamer.h"
#include "logger.h"
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/time.h>      /* PSL1GHT's sys/socket.h uses struct timeval without including this */
#include <arpa/inet.h>
#include <sys/socket.h>
#include "net_init.h"

#define STREAMER_SNDBUF (256 * 1024)

static int g_sock = -1;

int streamer_init(const char *host, uint16_t port) {
    if (g_sock >= 0) streamer_close();          /* don't leak a previous socket */
    /* PSL1GHT sockets need the NET module + netInitialize() first (shared with the logger). */
    if (net_init_once() != 0) {
        log_error("[STREAMER] Network stack not available\n");
        return -1;
    }

    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(port);
    server_addr.sin_addr.s_addr = inet_addr(host);
    if (server_addr.sin_addr.s_addr == INADDR_NONE) {
        log_error("[STREAMER] Invalid IPv4 address: %s\n", host);
        return -1;
    }

    g_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (g_sock < 0) return -1;

    /* Bigger send buffer so the disc reader is not stalled by short ACK delays. */
    int sndbuf = STREAMER_SNDBUF;
    setsockopt(g_sock, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

    /* If the server hangs, fail the send after 30 s instead of blocking the
     * network writer forever (the local copy carries on regardless). */
    struct timeval tv = { .tv_sec = 30, .tv_usec = 0 };
    setsockopt(g_sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    if (connect(g_sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        log_error("[STREAMER] connect to %s:%u failed (errno %d)\n", host, port, errno);
        close(g_sock);
        g_sock = -1;
        return -1;
    }

    log_info("[STREAMER] Connected to %s:%u\n", host, port);
    return 0;
}

/* send() on a stream socket may write fewer bytes than requested (very likely
 * with 1 MB buffers), so keep sending until everything is out. */
int streamer_send(const uint8_t *data, size_t length) {
    if (g_sock < 0) return -1;
    while (length > 0) {
        ssize_t sent = send(g_sock, data, length, 0);
        if (sent < 0) {
            if (errno == EINTR) continue;
            log_error("[STREAMER] send failed (errno %d)\n", errno);
            return -1;
        }
        if (sent == 0) return -1;
        data += sent;
        length -= (size_t)sent;
    }
    return 0;
}

void streamer_close(void) {
    if (g_sock >= 0) {
        shutdown(g_sock, SHUT_WR);   /* flush/FIN so the server sees a clean end of stream */
        close(g_sock);
        g_sock = -1;
        log_info("[STREAMER] Connection closed.\n");
    }
}
