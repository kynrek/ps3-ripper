#include "decryptor.h"

int decrypt_buffer(const decrypt_context_t *ctx, uint8_t *buffer, size_t length) {
    (void)buffer;
    switch (ctx->mode) {
    case DECRYPT_MODE_NONE:
        return 0;
    case DECRYPT_MODE_CSS:
        if (length % DISC_SECTOR_SIZE) return -1;
        break;
    case DECRYPT_MODE_AACS:
        if (length % AACS_UNIT_SIZE) return -1;
        break;
    }
    /* Not implemented yet: CSS/AACS modes currently pass data through unchanged. */
    return 0;
}
