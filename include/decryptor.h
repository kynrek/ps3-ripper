#ifndef DECRYPTOR_H
#define DECRYPTOR_H

#include <stdint.h>
#include <stddef.h>

/* Logical sector size of DVD and BD media. */
#define DISC_SECTOR_SIZE   2048u
/* AACS encrypts BD content in 6144-byte "aligned units" (3 sectors). */
#define AACS_UNIT_SIZE     6144u

typedef enum {
    DECRYPT_MODE_NONE,
    DECRYPT_MODE_CSS,
    DECRYPT_MODE_AACS
} decrypt_mode_t;

typedef struct {
    decrypt_mode_t mode;
    uint8_t key[32];
} decrypt_context_t;

/* length must be a multiple of DISC_SECTOR_SIZE (CSS) or AACS_UNIT_SIZE (AACS).
 * Returns 0 on success, -1 on error. */
int decrypt_buffer(const decrypt_context_t *ctx, uint8_t *buffer, size_t length);

#endif
