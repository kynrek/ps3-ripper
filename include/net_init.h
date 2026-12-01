#ifndef NET_INIT_H
#define NET_INIT_H

/* Loads the NET sysmodule and calls netInitialize() once per process.
 * Every socket user (logger UDP, streamer TCP) must call this first.
 * Returns 0 on success (also on repeated calls), -1 on failure. */
int net_init_once(void);

/* netDeinitialize() + unload the NET module, as the PSL1GHT samples do
 * before exiting. Call after every socket is closed. Safe to call twice. */
void net_shutdown(void);

#endif
