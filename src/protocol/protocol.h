/*
 * TunD — Virtual LAN Tool
 * protocol.h — Wire protocol definitions
 *
 * Every UDP datagram exchanged between server and client starts with
 * a 45-byte header. The payload is encrypted and authenticated.
 *
 *   +-------+---------+------+--------+----------------+----------------+
 *   | Magic | Version | Type | Length | Session (64b)  | Seq (64-bit)   |
 *   +-------+---------+------+--------+----------------+----------------+
 *   | Nonce (192-bit)                 | Ciphertext ... | MAC (128-bit)  |
 *   +------------------------------------------------------------------+
 *
 * Magic   = 0xA9
 * Version = TUND_PROTOCOL_VERSION
 * Type    = one of MSG_* constants
 * Length  = big-endian uint16 payload length (NOT including header). Builders
 *           store plaintext length; encrypted wire datagrams store ciphertext
 *           length including the MAC.
 * Session = random sender process identifier
 * Seq     = sender sequence number for replay protection
 */

#ifndef TUND_PROTOCOL_H
#define TUND_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TUND_MAGIC            0xA9
#define TUND_PROTOCOL_VERSION 5
#define TUND_PORT             9909
#define TUND_SEQUENCE_SIZE    8
#define TUND_NONCE_SIZE       24
#define TUND_AUTH_TAG_SIZE    16
#define TUND_KEY_SIZE         32
#define TUND_SESSION_SIZE     8
#define TUND_SESSION_OFFSET   5
#define TUND_SEQUENCE_OFFSET  (TUND_SESSION_OFFSET + TUND_SESSION_SIZE)
#define TUND_NONCE_OFFSET     (TUND_SEQUENCE_OFFSET + TUND_SEQUENCE_SIZE)
#define TUND_HDR_SIZE         (TUND_NONCE_OFFSET + TUND_NONCE_SIZE)
#define TUND_MAX_PLAINTEXT    1600 /* MTU 1500 + some headroom */
#define TUND_MAX_PAYLOAD      (TUND_MAX_PLAINTEXT + TUND_AUTH_TAG_SIZE)
#define TUND_MAX_PKT          (TUND_HDR_SIZE + TUND_MAX_PAYLOAD)
#define TUND_NAME_LEN         32
#define TUND_MAX_PEERS        253 /* 10.9.0.2 .. 10.9.0.254 */
#define TUND_PEER_ENTRY_SIZE  (4 + TUND_NAME_LEN + 1)
/* 1280 (Tailscale's MTU) - 28 (IPv4 + UDP) - 45 (header) - 16 (tag) = 1191. */
#define TUND_TUN_MTU 1190
/* Fixed by protocol 5: changing it breaks peer lists with other builds. */
#define TUND_PEER_LIST_PAGE_SIZE        1400
#define TUND_PEER_LIST_PAGE_HEADER_SIZE 10
#define TUND_PEER_LIST_PAGE_ENTRIES                                                                \
    ((TUND_PEER_LIST_PAGE_SIZE - TUND_PEER_LIST_PAGE_HEADER_SIZE) / TUND_PEER_ENTRY_SIZE)
#define TUND_PEER_LIST_MAX_PAGES                                                                   \
    ((TUND_MAX_PEERS + TUND_PEER_LIST_PAGE_ENTRIES - 1) / TUND_PEER_LIST_PAGE_ENTRIES)

#define TUND_HDR_OK          0
#define TUND_HDR_BAD_MAGIC   -1
#define TUND_HDR_BAD_VERSION -2

#define TUND_IPV4_OK              0
#define TUND_IPV4_TOO_SHORT       -1
#define TUND_IPV4_BAD_VERSION     -2
#define TUND_IPV4_BAD_IHL         -3
#define TUND_IPV4_TRUNCATED       -4
#define TUND_IPV4_LENGTH_MISMATCH -5
#define TUND_IPV4_BAD_SRC         -6
#define TUND_IPV4_BAD_DST         -7
#define TUND_IPV4_VPN_LOOP        -8

/* Virtual subnet: 10.9.0.0/24 */
#define TUND_SUBNET    0x0A090000 /* 10.9.0.0 in host byte order */
#define TUND_NETMASK   0xFFFFFF00 /* /24 */
#define TUND_SERVER_IP 0x0A090001 /* 10.9.0.1 — server's virtual IP */
#define TUND_IP_START  0x0A090002 /* 10.9.0.2 — first client IP */
#define TUND_IP_END    0x0A0900FE /* 10.9.0.254 — last client IP */

/* Timing */
#define TUND_KEEPALIVE_INTERVAL       10 /* seconds */
#define TUND_PEER_TIMEOUT             30 /* seconds */
#define TUND_SERVER_TIMEOUT           30 /* seconds */
#define TUND_REGISTER_TIMEOUT         5  /* seconds — wait for ASSIGN */
#define TUND_REGISTER_RETRIES         3
#define TUND_PEER_LIST_RETRY_INTERVAL 3  /* seconds */
#define TUND_RECONNECT_INITIAL_DELAY  1  /* seconds */
#define TUND_RECONNECT_MAX_DELAY      30 /* seconds */

enum {
    MSG_REGISTER = 0x01,          /* Client → Server : name (max 32B)        */
    MSG_ASSIGN = 0x02,            /* Server → Client : ip(4) mask(4) mtu(2)  */
    MSG_PEER_LIST = 0x03,         /* Server → Client : page + N × peer_info  */
    MSG_DATA = 0x04,              /* Bidirectional   : raw IP packet          */
    MSG_KEEPALIVE = 0x05,         /* Bidirectional   : timestamp (8B)         */
    MSG_DISCONNECT = 0x06,        /* Client → Server : (empty)               */
    MSG_PEER_JOIN = 0x07,         /* Server → Client : ip(4) + name(32)      */
    MSG_PEER_LEAVE = 0x08,        /* Server → Client : ip(4)                 */
    MSG_KEEPALIVE_ACK = 0x09,     /* Bidirectional   : echoed timestamp (8B) */
    MSG_PEER_LIST_REQUEST = 0x0A, /* Client → Server : (empty)           */
};

typedef struct {
    uint64_t session_id;
    uint64_t highest;
    uint64_t seen;
} proto_replay_window_t;

typedef struct {
    uint32_t snapshot_id;
    uint16_t page_index;
    uint16_t page_count;
    uint16_t total_entries;
    uint16_t entry_count;
    const uint8_t *entries;
} proto_peer_list_page_t;

int proto_write_hdr(uint8_t *buf, uint8_t type, uint16_t payload_len);
int proto_read_hdr(const uint8_t *buf, uint8_t *type, uint16_t *payload_len);
bool proto_read_session(const uint8_t *buf, uint64_t *session_id);
bool proto_read_sequence(const uint8_t *buf, uint64_t *sequence);

uint64_t proto_siphash24(const uint8_t *in, size_t len, uint64_t k0, uint64_t k1);
void proto_key_from_passphrase(const char *passphrase, uint8_t key[TUND_KEY_SIZE]);
/* Refreshes sequence and nonce before encrypting the plaintext payload in place. */
int proto_encrypt(uint8_t *buf, int len, const uint8_t key[TUND_KEY_SIZE]);
int proto_decrypt(uint8_t *buf, int len, const uint8_t key[TUND_KEY_SIZE]);
void proto_replay_reset(proto_replay_window_t *window);
bool proto_replay_accept(proto_replay_window_t *window, uint64_t session_id, uint64_t sequence);

int proto_build_register(uint8_t *buf, const char *name);
int proto_build_assign(uint8_t *buf, uint32_t virt_ip, uint32_t netmask, uint16_t mtu);
int proto_build_data(uint8_t *buf, const uint8_t *ip_pkt, uint16_t ip_len);
int proto_build_keepalive(uint8_t *buf, uint64_t timestamp);
int proto_build_keepalive_ack(uint8_t *buf, uint64_t timestamp);
bool proto_read_keepalive_timestamp(const uint8_t *payload, uint16_t payload_len,
                                    uint64_t *timestamp);
bool proto_write_peer_entry(uint8_t *payload, size_t payload_size, uint32_t virt_ip,
                            const char *name, bool online);
bool proto_read_peer_entry(const uint8_t *payload, uint16_t payload_len, int index,
                           uint32_t *virt_ip, char name[TUND_NAME_LEN], bool *online);
int proto_peer_entry_count(uint16_t payload_len);
uint16_t proto_peer_list_page_count(uint16_t total_entries);
uint16_t proto_peer_list_page_entry_count(uint16_t total_entries, uint16_t page_index);
int proto_build_peer_list_page(uint8_t *buf, uint32_t snapshot_id, uint16_t page_index,
                               uint16_t total_entries);
bool proto_read_peer_list_page(const uint8_t *payload, uint16_t payload_len,
                               proto_peer_list_page_t *page);
int proto_build_peer_list_request(uint8_t *buf);
int proto_build_disconnect(uint8_t *buf);
int proto_build_peer_join(uint8_t *buf, uint32_t virt_ip, const char *name);
int proto_build_peer_leave(uint8_t *buf, uint32_t virt_ip);

uint32_t proto_get_dst_ip(const uint8_t *ip_pkt, uint16_t len);
uint32_t proto_get_src_ip(const uint8_t *ip_pkt, uint16_t len);
/* True for 10.9.0.255, 255.255.255.255 and multicast. Address in network byte order. */
bool proto_is_group_ip(uint32_t ip);
int proto_validate_ipv4_packet(const uint8_t *ip_pkt, uint16_t len);
/* The same checks for another virtual subnet. Subnet and netmask in host byte order. */
bool proto_is_group_ip_in_subnet(uint32_t ip, uint32_t subnet, uint32_t netmask);
int proto_validate_ipv4_in_subnet(const uint8_t *ip_pkt, uint16_t len, uint32_t subnet,
                                  uint32_t netmask);
const char *proto_ipv4_validation_error(int code);

#endif /* TUND_PROTOCOL_H */
