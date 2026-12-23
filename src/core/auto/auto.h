#ifndef TUND_AUTO_H
#define TUND_AUTO_H

#include "tund.h"

/*
 * Auto mode: a virtual LAN for every PC on a tailnet that runs TunD, with no server, key or setup.
 *
 * Every Tailscale address 100.64.0.0/10 maps to one address in 10.64.0.0/10 (100.64.1.2 becomes
 * 10.64.1.2), so addresses never clash and nobody has to hand them out. Packets go directly from
 * PC to PC. Tailscale encrypts them and proves who sent them.
 */

#define AUTO_TS_SUBNET   0x64400000U /* 100.64.0.0 */
#define AUTO_VIRT_SUBNET 0x0A400000U /* 10.64.0.0 */
#define AUTO_NETMASK     0xFFC00000U /* /10 */
#define AUTO_HDR_SIZE    4
#define AUTO_MTU         (1280 - 28 - AUTO_HDR_SIZE) /* fits in Tailscale's MTU */
#define AUTO_MAX_PEERS   256

typedef struct {
    uint32_t ts_ip; /* network byte order */
    char name[64];
} auto_device_t;

/* Addresses in network byte order. auto_virt_ip returns 0 if ts_ip is not a Tailscale address. */
uint32_t auto_virt_ip(uint32_t ts_ip);
uint32_t auto_ts_ip(uint32_t virt_ip);

/* Reads one line of `tailscale status`. False for phones, offline devices and other text. */
bool auto_parse_status_line(const char *line, auto_device_t *out);

/* Runs `tailscale status`. Returns the number of other PCs, or -1 if Tailscale is not connected. */
int auto_list_devices(auto_device_t *self, auto_device_t *peers, int max_peers);

int auto_run(void);

#endif /* TUND_AUTO_H */
