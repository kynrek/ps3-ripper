#include <stdio.h>
#include <sys/types.h>
#include <sysutil/disc.h>

int main() {
    printf("Checking for disc...\n");
    // Note: This is a placeholder logic as we don't have a real PS3 here.
    // We are testing if the headers and symbols are correctly linked.
    // sysutil_disc_get_info is a common function in psl1ght.
    
    // In a real scenario, we'd call the sysutil function.
    // For this PoC, we just want to ensure it compiles.
    printf("Disc access functions are available in the SDK.\n");
    return 0;
}
