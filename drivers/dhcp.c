
/*
 * dhcp.c - DHCP client
 * YellowfinOS
 */

#include "dhcp.h"
#include "udp.h"
#include "ipv4.h"
#include "arp.h"
#include "ethernet.h"
#include "dns.h"

#define DHCP_CLIENT_PORT 68
#define DHCP_SERVER_PORT 67

#define DHCP_DISCOVER 1
#define DHCP_OFFER    2
#define DHCP_REQUEST  3
#define DHCP_ACK      5

#define DHCP_MAGIC 0x63825363
#define DHCP_PACKET_SIZE 576

static dhcp_config_t config;
static int configured;

static u8 packet[DHCP_PACKET_SIZE];

static struct {
    int ready;
    u16 length;
    u8 data[DHCP_PACKET_SIZE];
} response;

static u32 xid;

static const u8 zero_ip[4] = { 0, 0, 0, 0 };
static const u8 broadcast_ip[4] = { 255, 255, 255, 255 };

static void put32(u8 *p, u32 v)
{
    p[0] = (u8)(v >> 24);
    p[1] = (u8)(v >> 16);
    p[2] = (u8)(v >> 8);
    p[3] = (u8)v;
}

static u32 get32(const u8 *p)
{
    return ((u32)p[0] << 24) |
           ((u32)p[1] << 16) |
           ((u32)p[2] << 8) |
           (u32)p[3];
}

static void add_option(u16 *pos, u8 type,
                       const u8 *value, u8 length)
{
    packet[(*pos)++] = type;
    packet[(*pos)++] = length;

    eth_copy(packet + *pos, value, length);
    *pos += length;
}

static void add_byte_option(u16 *pos, u8 type, u8 value)
{
    add_option(pos, type, &value, 1);
}

static void dhcp_receive(const u8 *src_ip, u16 src_port,
                         const u8 *data, u16 length)
{
    (void)src_ip;

    if (src_port != DHCP_SERVER_PORT)
        return;

    if (length < 240 || length > DHCP_PACKET_SIZE)
        return;

    /* BOOTP reply, Ethernet, six-byte hardware address. */
    if (data[0] != 2 || data[1] != 1 || data[2] != 6)
        return;

    if (get32(data + 4) != xid)
        return;

    {
        u8 mac[6];

        if (!ethernet_get_mac(mac))
            return;

        if (!eth_eq(data + 28, mac, 6))
            return;
    }

    eth_copy(response.data, data, length);
    response.length = length;
    response.ready = 1;
}

static int parse_options(const u8 *data, u16 length,
                         u8 wanted_type, dhcp_config_t *out,
                         u8 *message_type)
{
    u16 pos = 240;

    if (length < 240 || get32(data + 236) != DHCP_MAGIC)
        return 0;

    while (pos < length) {
        u8 type = data[pos++];
        u8 size;

        if (type == 255)
            break;

        if (type == 0)
            continue;

        if (pos >= length)
            return 0;

        size = data[pos++];

        if ((u32)pos + size > length)
            return 0;

        switch (type) {
        case 53:
            if (size == 1)
                *message_type = data[pos];
            break;

        case 1:
            if (size == 4)
                eth_copy(out->mask, data + pos, 4);
            break;

        case 3:
            if (size >= 4)
                eth_copy(out->gateway, data + pos, 4);
            break;

        case 6:
            if (size >= 4)
                eth_copy(out->dns, data + pos, 4);
            break;

        case 54:
            if (size == 4)
                eth_copy(out->server, data + pos, 4);
            break;
        }

        pos += size;
    }

    return *message_type == wanted_type;
}

static int wait_response(u32 timeout_ms)
{
    u32 start = net_now_ms();

    while ((u32)(net_now_ms() - start) < timeout_ms) {
        ethernet_poll();

        if (response.ready)
            return 1;
    }

    return 0;
}

static int send_message(u8 message_type,
                        const u8 *requested_ip,
                        const u8 *server_ip)
{
    u16 pos = 240;
    u8 mac[6];

    if (!ethernet_get_mac(mac))
        return 0;

    /* BOOTP header */
    packet[0] = 1;                 /* request */
    packet[1] = 1;                 /* Ethernet */
    packet[2] = 6;                 /* hardware address length */
    packet[3] = 0;

    put32(packet + 4, xid);

    eth_wr16(packet + 8, 0x8000);  /* broadcast flag */
    eth_wr16(packet + 10, 0);

    eth_copy(packet + 12, zero_ip, 4);
    eth_copy(packet + 16, zero_ip, 4);
    eth_copy(packet + 20, zero_ip, 4);
    eth_copy(packet + 24, zero_ip, 4);

    eth_copy(packet + 28, mac, 6);

    /* Client hardware address padding */
    {
        int i;
        for (i = 34; i < 44; i++)
            packet[i] = 0;
    }

    /* Server name and boot file */
    {
        int i;
        for (i = 44; i < 236; i++)
            packet[i] = 0;
    }

    put32(packet + 236, DHCP_MAGIC);

    add_byte_option(&pos, 53, message_type);

    if (requested_ip)
        add_option(&pos, 50, requested_ip, 4);

    if (server_ip)
        add_option(&pos, 54, server_ip, 4);

    {
        static const u8 params[] = { 1, 3, 6 };
        add_option(&pos, 55, params, sizeof(params));
    }

    packet[pos++] = 255;

    return udp_send(broadcast_ip, DHCP_CLIENT_PORT,
                    DHCP_SERVER_PORT, packet, pos) > 0;
}

int dhcp_configure(u32 timeout_ms)
{
    dhcp_config_t offer;
    dhcp_config_t ack;
    u8 message_type = 0;
    int attempt;

    if (ethernet_busy())
        return DHCP_ERR_NET;

    configured = 0;

    /* DHCP starts before we have an IP address. */
    arp_init(zero_ip);

    if (!udp_bind(DHCP_CLIENT_PORT, dhcp_receive))
        return DHCP_ERR_NET;

    xid = net_now_ms() ^ 0x59464E31;

    for (attempt = 0; attempt < 2; attempt++) {
        response.ready = 0;

        if (!send_message(DHCP_DISCOVER, 0, 0))
            continue;

        if (wait_response(timeout_ms))
            break;
    }

    if (!response.ready) {
        udp_unbind(DHCP_CLIENT_PORT);
        return DHCP_ERR_TIMEOUT;
    }

    {
        u8 offer_type = 0;

        eth_copy(offer.ip, response.data + 16, 4);

        if (!parse_options(response.data, response.length,
                           DHCP_OFFER, &offer, &offer_type)) {
            udp_unbind(DHCP_CLIENT_PORT);
            return DHCP_ERR_OFFER;
        }

        if (!(offer.ip[0] | offer.ip[1] |
              offer.ip[2] | offer.ip[3]) ||
            !(offer.server[0] | offer.server[1] |
              offer.server[2] | offer.server[3])) {
            udp_unbind(DHCP_CLIENT_PORT);
            return DHCP_ERR_OFFER;
        }
    }

    response.ready = 0;

    if (!send_message(DHCP_REQUEST, offer.ip, offer.server)) {
        udp_unbind(DHCP_CLIENT_PORT);
        return DHCP_ERR_NET;
    }

    if (!wait_response(timeout_ms)) {
        udp_unbind(DHCP_CLIENT_PORT);
        return DHCP_ERR_TIMEOUT;
    }

    eth_copy(ack.ip, response.data + 16, 4);

    if (!parse_options(response.data, response.length,
                       DHCP_ACK, &ack, &message_type)) {
        udp_unbind(DHCP_CLIENT_PORT);
        return DHCP_ERR_ACK;
    }

    if (!(ack.ip[0] | ack.ip[1] | ack.ip[2] | ack.ip[3])) {
        udp_unbind(DHCP_CLIENT_PORT);
        return DHCP_ERR_ACK;
    }

    /* Apply the leased configuration. */
    eth_copy(config.ip, ack.ip, 4);
    eth_copy(config.mask, ack.mask, 4);
    eth_copy(config.gateway, ack.gateway, 4);
    eth_copy(config.dns, ack.dns, 4);
    eth_copy(config.server, offer.server, 4);

    /* If the server omitted the subnet mask, use /24 as a fallback. */
    if (!(config.mask[0] | config.mask[1] |
          config.mask[2] | config.mask[3])) {
        config.mask[0] = 255;
        config.mask[1] = 255;
        config.mask[2] = 255;
        config.mask[3] = 0;
    }

    arp_init(config.ip);
    ipv4_set_config(config.mask, config.gateway);

    if (config.dns[0] | config.dns[1] |
        config.dns[2] | config.dns[3])
        dns_set_server(config.dns);

    configured = 1;

    udp_unbind(DHCP_CLIENT_PORT);
    return DHCP_OK;
}

int dhcp_get_config(dhcp_config_t *out)
{
    if (!configured || !out)
        return 0;

    eth_copy((u8 *)out, (const u8 *)&config,
             sizeof(dhcp_config_t));

    return 1;
}
