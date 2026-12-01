#include "pipeline.h"
#include "logger.h"
#include "osal.h"
#include <stdio.h>
#include <stdlib.h>
#include <malloc.h>

#define SLOT_ALIGN 128
#define MIN_SLOTS  4

/* Flags shared between threads: use real atomics, not plain volatile. */
#define FLAG_GET(x)  __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define FLAG_SET(x)  __atomic_store_n(&(x), 1, __ATOMIC_RELEASE)

struct pipeline;

typedef struct {
    struct pipeline *p;
    unsigned index;
    pipeline_sink_t sink;
    os_sem_t filled;           /* slots ready for this sink */
    os_thread_t thread;
    unsigned next;             /* next slot this sink reads */
    int failed;                /* atomic flag */
    int started;
} sink_state_t;

struct pipeline {
    uint8_t *mem;
    size_t slot_size;
    unsigned slots;
    size_t *len;               /* bytes in each slot; 0 = end-of-stream marker */
    int *refs;                 /* sinks still using each slot */
    os_sem_t free_slots;
    unsigned write_pos;
    int holding;               /* producer holds an acquired, unsubmitted slot */
    int cancel;                /* atomic flag */
    unsigned nsinks;
    sink_state_t sinks[PIPELINE_MAX_SINKS];
};

static void sink_thread(void *arg) {
    sink_state_t *s = (sink_state_t *)arg;
    pipeline_t *p = s->p;

    for (;;) {
        os_sem_wait(&s->filled, 0);
        unsigned i = s->next;
        s->next = (s->next + 1) % p->slots;
        size_t len = p->len[i];

        if (len != 0 && !FLAG_GET(s->failed) && !FLAG_GET(p->cancel)) {
            if (s->sink.write(s->sink.ctx, p->mem + (size_t)i * p->slot_size, len) != 0) {
                FLAG_SET(s->failed);
                log_error("[PIPELINE] Sink '%s' failed; draining from now on\n", s->sink.name);
            }
        }
        if (__atomic_sub_fetch(&p->refs[i], 1, __ATOMIC_ACQ_REL) == 0)
            os_sem_post(&p->free_slots);
        if (len == 0) break;                          /* end-of-stream marker */
    }
    os_thread_exit();
}

static int all_failed(const pipeline_t *p) {
    for (unsigned k = 0; k < p->nsinks; k++)
        if (!FLAG_GET(p->sinks[k].failed)) return 0;
    return 1;
}

pipeline_t *pipeline_create(size_t slot_size, unsigned slots,
                            const pipeline_sink_t *sinks, unsigned nsinks) {
    if (nsinks == 0 || nsinks > PIPELINE_MAX_SINKS || slot_size == 0) return NULL;

    pipeline_t *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->slot_size = slot_size;
    p->nsinks = nsinks;

    /* Try the requested ring size, then halve it if memory is short. */
    if (slots < MIN_SLOTS) slots = MIN_SLOTS;
    for (; slots >= MIN_SLOTS; slots /= 2) {
        p->mem = memalign(SLOT_ALIGN, slot_size * slots);
        if (p->mem) break;
    }
    if (!p->mem) { free(p); return NULL; }
    p->slots = slots;
    p->len  = calloc(slots, sizeof(*p->len));
    p->refs = calloc(slots, sizeof(*p->refs));
    if (!p->len || !p->refs) goto fail;

    if (os_sem_init(&p->free_slots, (int)slots, (int)slots, "rfree") != 0) goto fail;

    for (unsigned k = 0; k < nsinks; k++) {
        sink_state_t *s = &p->sinks[k];
        s->p = p;
        s->index = k;
        s->sink = sinks[k];
        if (os_sem_init(&s->filled, 0, (int)slots, "rfill") != 0) goto fail_threads;
        if (os_thread_create(&s->thread, sink_thread, s, sinks[k].name) != 0) {
            os_sem_destroy(&s->filled);
            goto fail_threads;
        }
        s->started = 1;
    }
    return p;

fail_threads:
    pipeline_finish(p, 1);          /* stops whatever threads did start */
    pipeline_destroy(p);
    return NULL;
fail:
    free(p->len); free(p->refs); free(p->mem); free(p);
    return NULL;
}

unsigned pipeline_slots(const pipeline_t *p) { return p->slots; }

int pipeline_sink_failed(const pipeline_t *p, unsigned i) {
    return i < p->nsinks ? FLAG_GET(p->sinks[i].failed) : 1;
}

int pipeline_acquire(pipeline_t *p, uint8_t **buf, unsigned timeout_ms) {
    if (all_failed(p)) return -1;
    if (!p->holding) {
        uint64_t us = timeout_ms ? (uint64_t)timeout_ms * 1000u : 1;   /* 0 would mean "forever" */
        if (os_sem_wait(&p->free_slots, us) != 0) return 0;
        p->holding = 1;
    }
    *buf = p->mem + (size_t)p->write_pos * p->slot_size;
    return 1;
}

static void publish(pipeline_t *p, size_t len) {
    unsigned i = p->write_pos;
    unsigned active = 0;
    for (unsigned k = 0; k < p->nsinks; k++) active += p->sinks[k].started;
    p->len[i]  = len;
    p->refs[i] = (int)active;
    p->write_pos = (i + 1) % p->slots;
    p->holding = 0;
    for (unsigned k = 0; k < p->nsinks; k++)
        if (p->sinks[k].started) os_sem_post(&p->sinks[k].filled);   /* post = release barrier */
}

void pipeline_submit(pipeline_t *p, size_t len) {
    if (!p->holding || len == 0 || len > p->slot_size) return;
    publish(p, len);
}

void pipeline_finish(pipeline_t *p, int cancel) {
    if (cancel) FLAG_SET(p->cancel);
    int any = 0;
    for (unsigned k = 0; k < p->nsinks; k++) any |= p->sinks[k].started;
    if (any) {
        /* Sinks always make progress (failed ones just drain), so this wait ends. */
        if (!p->holding) os_sem_wait(&p->free_slots, 0);
        p->holding = 1;
        publish(p, 0);                                /* end-of-stream marker */
        for (unsigned k = 0; k < p->nsinks; k++)
            if (p->sinks[k].started) {
                os_thread_join(&p->sinks[k].thread);
                p->sinks[k].started = 0;
                os_sem_destroy(&p->sinks[k].filled);
            }
    }
}

void pipeline_destroy(pipeline_t *p) {
    if (!p) return;
    os_sem_destroy(&p->free_slots);
    free(p->len);
    free(p->refs);
    free(p->mem);
    free(p);
}
