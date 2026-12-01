#ifndef PRIVILEGE_ESCALATION_H
#define PRIVILEGE_ESCALATION_H

#include <stdint.h>

typedef struct {
    int successful_flags_count;
    uint32_t last_error;
} probe_results_t;

void probe_syscall_flags(int drive_id, probe_results_t *results);
void probe_current_privilege(void);

#endif
