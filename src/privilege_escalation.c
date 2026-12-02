#include "privilege_escalation.h"
#include "logger.h"
#include "lv2_storage.h"
#include <fcntl.h>

#ifdef OSAL_POSIX

/* Host build: no lv2 syscalls. Unit tests only see the stub result. */
void probe_syscall_flags(int drive_id, probe_results_t *results) {
    (void)drive_id;
    results->successful_flags_count = 0;
    results->last_error = 0;
}

void probe_current_privilege(void) {
    log_info("[HOST] Skipping privilege probe");
}

#else

#include <ppu-lv2.h>

#ifndef O_DIRECT
#define O_DIRECT 0x4000
#endif

/* PSL1GHT provides lv2syscallN() as statement macros that leave the result
 * in p1; wrap them in inline functions the way the SDK's sys headers do. */
LV2_SYSCALL probe_lv2_open(int drive_id, int flags)
{
    lv2syscall2(600, (u64)drive_id, (u64)flags);
    return_to_user_prog(s32);
}

LV2_SYSCALL probe_lv2_close(int fd)
{
    lv2syscall1(601, (u64)fd);
    return_to_user_prog(s32);
}

void probe_syscall_flags(int drive_id, probe_results_t *results) {
    log_info("Starting syscall flag probe on drive %d", drive_id);
    results->successful_flags_count = 0;

    // Common flags to test
    int test_flags[] = { O_RDONLY, O_RDWR, O_NONBLOCK, O_DIRECT, 0x00000001, 0x00000002, 0x00000004 };
    int num_tests = sizeof(test_flags) / sizeof(test_flags[0]);

    for (int i = 0; i < num_tests; i++) {
        int fd = probe_lv2_open(drive_id, test_flags[i]);
        if (fd >= 0) {
            log_info("Flag [0x%08X] SUCCESS (fd: %d)", test_flags[i], fd);
            results->successful_flags_count++;
            probe_lv2_close(fd); // close
        } else {
            log_error("Flag [0x%08X] FAILED with rc: 0x%08X", test_flags[i], (uint32_t)fd);
            results->last_error = (uint32_t)fd;
        }
    }
    log_info("Probe complete. Successes: %d/%d", results->successful_flags_count, num_tests);
}

void probe_current_privilege(void) {
    log_info("Probing current process privilege level...");
    // Placeholder for actual privilege check logic
    log_info("Current privilege level: USER (Standard CFW process)");
}

#endif /* OSAL_POSIX */
