#ifndef OSAL_H
#define OSAL_H
/* Tiny OS abstraction so the pipeline runs on the PS3 (lv2 syscalls) and can
 * also be unit-tested on a Linux host (build with -DOSAL_POSIX). */

#include <stdint.h>
#include <string.h>

#ifdef OSAL_POSIX
/* ---------------------------------------------------------------- host */
#include <pthread.h>
#include <semaphore.h>
#include <time.h>
#include <errno.h>

typedef sem_t os_sem_t;
typedef struct {
    pthread_t t;
    void (*fn)(void *);
    void *arg;
} os_thread_t;

static inline int os_sem_init(os_sem_t *s, int initial, int max, const char *name) {
    (void)max; (void)name;
    return sem_init(s, 0, (unsigned)initial);
}
static inline void os_sem_destroy(os_sem_t *s) { sem_destroy(s); }
static inline void os_sem_post(os_sem_t *s)    { sem_post(s); }
/* timeout_us == 0 waits forever. Returns 0 when the semaphore was taken. */
static inline int os_sem_wait(os_sem_t *s, uint64_t timeout_us) {
    if (timeout_us == 0) {
        while (sem_wait(s) != 0) if (errno != EINTR) return -1;
        return 0;
    }
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec  += (time_t)(timeout_us / 1000000u);
    ts.tv_nsec += (long)(timeout_us % 1000000u) * 1000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    while (sem_timedwait(s, &ts) != 0) if (errno != EINTR) return -1;
    return 0;
}

static inline void *os__trampoline(void *p) {
    os_thread_t *t = (os_thread_t *)p;
    t->fn(t->arg);
    return NULL;
}
static inline int os_thread_create(os_thread_t *t, void (*fn)(void *), void *arg, const char *name) {
    (void)name;
    t->fn = fn; t->arg = arg;
    return pthread_create(&t->t, NULL, os__trampoline, t);
}
static inline void os_thread_exit(void) { }
static inline void os_thread_join(os_thread_t *t) { pthread_join(t->t, NULL); }

#else
/* ----------------------------------------------------------------- PS3 */
#include <sys/sem.h>
#include <sys/thread.h>
#include <lv2/thread.h>

#define OS_THREAD_PRIORITY  1000
#define OS_THREAD_STACK     (64 * 1024)

typedef sys_sem_t        os_sem_t;
typedef sys_ppu_thread_t os_thread_t;

static inline int os_sem_init(os_sem_t *s, int initial, int max, const char *name) {
    sys_sem_attr_t attr;
    memset(&attr, 0, sizeof(attr));
    attr.attr_protocol = SYS_SEM_ATTR_PROTOCOL;
    attr.attr_pshared  = SYS_SEM_ATTR_PSHARED;
    if (name) strncpy(attr.name, name, sizeof(attr.name));
    return sysSemCreate(s, &attr, initial, max) == 0 ? 0 : -1;
}
static inline void os_sem_destroy(os_sem_t *s) { sysSemDestroy(*s); }
static inline void os_sem_post(os_sem_t *s)    { sysSemPost(*s, 1); }
/* timeout_us == 0 waits forever (lv2 semantics). Returns 0 when taken. */
static inline int os_sem_wait(os_sem_t *s, uint64_t timeout_us) {
    return sysSemWait(*s, timeout_us) == 0 ? 0 : -1;
}

static inline int os_thread_create(os_thread_t *t, void (*fn)(void *), void *arg, const char *name) {
    return sysThreadCreate(t, fn, arg, OS_THREAD_PRIORITY, OS_THREAD_STACK,
                           THREAD_JOINABLE, (char *)name) == 0 ? 0 : -1;
}
/* lv2 PPU threads must not simply return from their entry function. */
static inline void os_thread_exit(void) { sysThreadExit(0); }
static inline void os_thread_join(os_thread_t *t) { u64 rv; sysThreadJoin(*t, &rv); }
#endif

#endif
