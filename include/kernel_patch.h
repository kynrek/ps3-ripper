#ifndef KERNEL_PATCH_H
#define KERNEL_PATCH_H

#include <stdint.h>

void kernel_patch_init(void);
void kernel_patch_apply(uintptr_t target_addr);

#endif
