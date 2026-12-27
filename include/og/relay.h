#ifndef OG_RELAY_H
#define OG_RELAY_H

#include "og/platform.h"

/* Optional community relay. The relay forwards encrypted session datagrams
 * between registered identities and cannot read or alter their authenticated
 * contents. A relay is polled by its owner; it creates no background thread. */
typedef struct OgRelay OgRelay;

typedef struct {
    uint16_t port;
    bool loopback_only;
    unsigned max_clients;       /* 1..256; 0 = 256 */
    uint32_t bandwidth_kbps;    /* aggregate forwarding limit; 0 = 16384 kbit/s */
} OgRelayConfig;

typedef struct {
    unsigned clients;
    uint64_t forwarded_packets, forwarded_bytes, rejected_packets;
} OgRelayStats;

OgRelay *og_relay_open(const OgRelayConfig *config);
void og_relay_poll(OgRelay *relay);
uint16_t og_relay_port(const OgRelay *relay);
void og_relay_stats(const OgRelay *relay, OgRelayStats *out);
void og_relay_close(OgRelay *relay);

#endif
