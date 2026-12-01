#ifndef SHA256_H
#define SHA256_H
/* Small SHA-256 (FIPS 180-4) for verifying rips/probes against reference ISOs. */

#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint32_t h[8];
    uint64_t bytes;
    uint8_t  block[64];
    size_t   used;
} sha256_t;

void sha256_init(sha256_t *s);
void sha256_update(sha256_t *s, const void *data, size_t len);
void sha256_final(sha256_t *s, uint8_t out[32]);
/* out_hex must hold 65 bytes */
void sha256_hex(const uint8_t digest[32], char *out_hex);

#endif
