#ifndef PIPELINE_H
#define PIPELINE_H
/* RAM ring buffer between the disc reader (producer) and up to
 * PIPELINE_MAX_SINKS writer threads (consumers), e.g. local file + network.
 *
 * Every filled slot is delivered, in order, to every sink. A slot is reused
 * only after all sinks are done with it. A sink whose write fails is marked
 * failed and from then on just drains slots, so one dead sink (server gone)
 * never stalls the others (local copy). */

#include <stdint.h>
#include <stddef.h>

#define PIPELINE_MAX_SINKS 2

/* Return 0 on success, non-zero on failure (sink is then disabled). */
typedef int (*pipeline_write_fn)(void *ctx, const uint8_t *data, size_t len);

typedef struct {
    const char *name;
    pipeline_write_fn write;
    void *ctx;
} pipeline_sink_t;

typedef struct pipeline pipeline_t;

/* slot_size should be a multiple of the decrypt unit (6144). If `slots`
 * buffers cannot be allocated, fewer are tried (minimum 4).
 * Returns NULL on failure. */
pipeline_t *pipeline_create(size_t slot_size, unsigned slots,
                            const pipeline_sink_t *sinks, unsigned nsinks);

/* Number of slots actually allocated. */
unsigned pipeline_slots(const pipeline_t *p);

/* Get the next empty slot to fill (128-byte aligned, slot_size bytes).
 *  1 -> *buf is valid; fill it and call pipeline_submit()
 *  0 -> timed out (ring full); poll for abort and call again
 * -1 -> every sink has failed; stop reading */
int pipeline_acquire(pipeline_t *p, uint8_t **buf, unsigned timeout_ms);

/* Hand the slot from pipeline_acquire() to all sinks. len must be > 0. */
void pipeline_submit(pipeline_t *p, size_t len);

/* Non-zero once sink i has failed. */
int pipeline_sink_failed(const pipeline_t *p, unsigned i);

/* Stop: lets sinks finish everything already submitted (or, if cancel != 0,
 * discard it), then joins the sink threads. Afterwards call
 * pipeline_sink_failed() for the final status, then pipeline_destroy(). */
void pipeline_finish(pipeline_t *p, int cancel);

void pipeline_destroy(pipeline_t *p);

#endif
