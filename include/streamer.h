#ifndef STREAMER_H
#define STREAMER_H

#include <stdint.h>
#include <stddef.h>

int streamer_init(const char *host, uint16_t port);
int streamer_send(const uint8_t *data, size_t length);
void streamer_close(void);

#endif
