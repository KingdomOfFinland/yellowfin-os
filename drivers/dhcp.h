
#ifndef DHCP_H
#define DHCP_H

#include "e1000.h"

#define DHCP_OK       0
#define DHCP_ERR_NET -1
#define DHCP_ERR_TIMEOUT -2
#define DHCP_ERR_OFFER -3
#define DHCP_ERR_ACK -4

typedef struct {
    u8 ip[4];
    u8 mask[4];
    u8 gateway[4];
    u8 dns[4];
    u8 server[4];
} dhcp_config_t;

/* Performs DHCP discovery and configures the IPv4 stack.
   Returns DHCP_OK on success. */
int dhcp_configure(u32 timeout_ms);

/* Returns the last assigned configuration, or 0 if not configured. */
int dhcp_get_config(dhcp_config_t *out);

#endif
