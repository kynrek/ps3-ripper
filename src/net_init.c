#include "net_init.h"
#include <net/net.h>
#include <sysmodule/sysmodule.h>

static int g_net_state = 0;     /* 0 = not tried, 1 = ready, -1 = failed */

/* Called from main() before any thread starts, so no locking is needed.
 * Errors are only returned here: the logger is not up yet when this runs. */
int net_init_once(void) {
    if (g_net_state != 0) return g_net_state > 0 ? 0 : -1;
    if (sysModuleLoad(SYSMODULE_NET) != 0 || netInitialize() < 0) {
        g_net_state = -1;
        return -1;
    }
    g_net_state = 1;
    return 0;
}

void net_shutdown(void) {
    if (g_net_state != 1) return;
    netDeinitialize();
    sysModuleUnload(SYSMODULE_NET);
    g_net_state = 0;
}
