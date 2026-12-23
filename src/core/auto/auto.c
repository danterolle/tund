#include "auto.h"
#include "log.h"
#include "network.h"
#include "tun.h"

#define AUTO_MAGIC   0xAA
#define AUTO_VERSION 1

#define STATUS_INTERVAL_MS 10000
#define HELLO_INTERVAL_MS  3000
#define PEER_TIMEOUT_MS    15000

enum { AUTO_HELLO = 1, AUTO_HELLO_ACK = 2, AUTO_DATA = 3 };

typedef struct {
    auto_device_t device;
    uint64_t last_seen_ms; /* 0 = TunD is not running there */
} auto_peer_t;

typedef struct {
    socket_t sockfd;
    tun_device_t tun;
    uint32_t virt_ip;
    pthread_mutex_t lock; /* protects peers and peer_count */
    auto_peer_t peers[AUTO_MAX_PEERS];
    int peer_count;
} auto_state_t;

static auto_state_t g_auto;

static void send_msg(auto_state_t *st, uint32_t ts_ip, uint8_t type, const uint8_t *data, int len) {
    uint8_t buf[AUTO_HDR_SIZE + TUND_MAX_PLAINTEXT];
    if (len < 0 || len > TUND_MAX_PLAINTEXT) return;
    buf[0] = AUTO_MAGIC;
    buf[1] = AUTO_VERSION;
    buf[2] = type;
    buf[3] = 0;
    if (len > 0) memcpy(buf + AUTO_HDR_SIZE, data, (size_t)len);

    struct sockaddr_in to;
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons(TUND_PORT);
    to.sin_addr.s_addr = ts_ip;
    /* Errors are expected while a PC sleeps or Tailscale reconnects. The next hello recovers. */
    (void)sendto(st->sockfd, (const char *)buf, (size_t)(AUTO_HDR_SIZE + len), 0,
                 (const struct sockaddr *)&to, sizeof(to));
}

/* Call with the lock held. */
static auto_peer_t *find_peer(auto_state_t *st, uint32_t ts_ip) {
    for (int i = 0; i < st->peer_count; i++)
        if (st->peers[i].device.ts_ip == ts_ip) return &st->peers[i];
    return NULL;
}

static void set_devices(auto_state_t *st, const auto_device_t *devices, int count) {
    static auto_peer_t next[AUTO_MAX_PEERS];
    memset(next, 0, sizeof(next));
    pthread_mutex_lock(&st->lock);
    for (int i = 0; i < count; i++) {
        auto_peer_t *old = find_peer(st, devices[i].ts_ip);
        next[i].device = devices[i];
        if (old) next[i].last_seen_ms = old->last_seen_ms;
    }
    for (int i = 0; i < st->peer_count; i++) {
        bool kept = false;
        for (int j = 0; j < count && !kept; j++)
            kept = devices[j].ts_ip == st->peers[i].device.ts_ip;
        if (!kept && st->peers[i].last_seen_ms) LOG_INFO("- %s left", st->peers[i].device.name);
    }
    memcpy(st->peers, next, sizeof(next));
    st->peer_count = count;
    pthread_mutex_unlock(&st->lock);
}

static void say_hello(auto_state_t *st) {
    uint32_t targets[AUTO_MAX_PEERS];
    uint64_t now = now_ms();

    pthread_mutex_lock(&st->lock);
    int count = st->peer_count;
    for (int i = 0; i < count; i++) {
        auto_peer_t *peer = &st->peers[i];
        targets[i] = peer->device.ts_ip;
        if (peer->last_seen_ms && now > peer->last_seen_ms + PEER_TIMEOUT_MS) {
            peer->last_seen_ms = 0;
            LOG_INFO("- %s left", peer->device.name);
        }
    }
    pthread_mutex_unlock(&st->lock);

    for (int i = 0; i < count; i++)
        send_msg(st, targets[i], AUTO_HELLO, (const uint8_t *)&now, sizeof(now));
}

/* `tailscale status` can take a moment, so it must not run on the threads that move packets. */
static void *discovery_thread(void *arg) {
    auto_state_t *st = (auto_state_t *)arg;
    static auto_device_t devices[AUTO_MAX_PEERS];
    uint64_t next_status = 0;
    uint64_t next_hello = 0;

    while (tund_is_running()) {
        uint64_t now = now_ms();
        if (now >= next_status) {
            auto_device_t self;
            int count = auto_list_devices(&self, devices, AUTO_MAX_PEERS);
            if (count >= 0) set_devices(st, devices, count);
            next_status = now + STATUS_INTERVAL_MS;
        }
        if (now >= next_hello) {
            say_hello(st);
            next_hello = now + HELLO_INTERVAL_MS;
        }
        platform_sleep(1);
    }
    return NULL;
}

static void *tun_thread(void *arg) {
    auto_state_t *st = (auto_state_t *)arg;
    uint8_t pkt[TUND_MAX_PLAINTEXT];

    while (tund_is_running()) {
        int n = tun_read(&st->tun, pkt, sizeof(pkt));
        if (n <= 0) continue;
        int valid = proto_validate_ipv4_in_subnet(pkt, (uint16_t)n, AUTO_VIRT_SUBNET, AUTO_NETMASK);
        if (valid != TUND_IPV4_OK || proto_get_src_ip(pkt, (uint16_t)n) != st->virt_ip) continue;

        uint32_t dst = proto_get_dst_ip(pkt, (uint16_t)n);
        bool to_all = proto_is_group_ip_in_subnet(dst, AUTO_VIRT_SUBNET, AUTO_NETMASK);
        uint32_t targets[AUTO_MAX_PEERS];
        int count = 0;

        pthread_mutex_lock(&st->lock);
        for (int i = 0; i < st->peer_count; i++) {
            auto_peer_t *peer = &st->peers[i];
            if (peer->last_seen_ms && (to_all || auto_virt_ip(peer->device.ts_ip) == dst))
                targets[count++] = peer->device.ts_ip;
        }
        pthread_mutex_unlock(&st->lock);

        for (int i = 0; i < count; i++) send_msg(st, targets[i], AUTO_DATA, pkt, n);
    }
    return NULL;
}

static void mark_seen(auto_state_t *st, uint32_t ts_ip, uint64_t sent_ms) {
    uint64_t now = now_ms();
    pthread_mutex_lock(&st->lock);
    auto_peer_t *peer = find_peer(st, ts_ip);
    if (peer) {
        if (!peer->last_seen_ms) {
            char ip[TUND_IP_STR_LEN];
            LOG_INFO("+ %s joined as %s (%llu ms)", peer->device.name,
                     ip_to_str_buf(auto_virt_ip(ts_ip), ip, sizeof(ip)),
                     (unsigned long long)(now >= sent_ms ? now - sent_ms : 0));
        }
        peer->last_seen_ms = now;
    }
    pthread_mutex_unlock(&st->lock);
}

static void handle_packet(auto_state_t *st, const uint8_t *buf, int len, uint32_t from) {
    if (len < AUTO_HDR_SIZE || buf[0] != AUTO_MAGIC || buf[1] != AUTO_VERSION) return;
    const uint8_t *data = buf + AUTO_HDR_SIZE;
    int data_len = len - AUTO_HDR_SIZE;

    if (buf[2] == AUTO_HELLO && data_len == (int)sizeof(uint64_t)) {
        send_msg(st, from, AUTO_HELLO_ACK, data, data_len);
    } else if (buf[2] == AUTO_HELLO_ACK && data_len == (int)sizeof(uint64_t)) {
        uint64_t sent_ms;
        memcpy(&sent_ms, data, sizeof(sent_ms));
        mark_seen(st, from, sent_ms);
    } else if (buf[2] == AUTO_DATA) {
        int valid =
            proto_validate_ipv4_in_subnet(data, (uint16_t)data_len, AUTO_VIRT_SUBNET, AUTO_NETMASK);
        if (valid != TUND_IPV4_OK) return;
        /* Tailscale guarantees the outer address, so nobody can pretend to be another PC. */
        if (proto_get_src_ip(data, (uint16_t)data_len) != auto_virt_ip(from)) return;
        uint32_t dst = proto_get_dst_ip(data, (uint16_t)data_len);
        if (dst != st->virt_ip && !proto_is_group_ip_in_subnet(dst, AUTO_VIRT_SUBNET, AUTO_NETMASK))
            return;
        tun_write(&st->tun, data, data_len);
    }
}

static bool wait_for_tailscale(auto_device_t *self) {
    static auto_device_t devices[AUTO_MAX_PEERS];
    bool told = false;
    while (tund_is_running()) {
        if (auto_list_devices(self, devices, AUTO_MAX_PEERS) >= 0) return true;
        if (!told) LOG_WARN("Waiting for Tailscale. Open it and make sure it says Connected.");
        told = true;
        platform_sleep(3);
    }
    return false;
}

int auto_run(void) {
    auto_state_t *st = &g_auto;
    auto_device_t self;
    LOG_INFO("Looking for Tailscale...");
    if (!wait_for_tailscale(&self)) return 0;

    /* Listening on the Tailscale address only keeps TunD closed to every other network. */
    st->sockfd = net_create_bound_socket(self.ts_ip, TUND_PORT, false);
    if (!sock_valid(st->sockfd)) return -1;
    st->virt_ip = auto_virt_ip(self.ts_ip);
    st->tun.fd = -1;
    if (tun_open(&st->tun) < 0) {
        sock_close(st->sockfd);
        return -1;
    }
    if (tun_set_ip(&st->tun, st->virt_ip, htonl(AUTO_NETMASK)) < 0 ||
        tun_set_mtu(&st->tun, AUTO_MTU) < 0) {
        tun_close(&st->tun);
        sock_close(st->sockfd);
        return -1;
    }

    char ip[TUND_IP_STR_LEN];
    LOG_INFO("Ready. You are %s (%s). Start your game and use its LAN mode.",
             ip_to_str_buf(st->virt_ip, ip, sizeof(ip)), self.name);
    LOG_INFO("Waiting for other PCs running TunD on your tailnet. Ctrl+C stops.");

    pthread_mutex_init(&st->lock, NULL);
    pthread_t discovery_tid, tun_tid;
    bool discovery_ok = pthread_create(&discovery_tid, NULL, discovery_thread, st) == 0;
    bool tun_ok = pthread_create(&tun_tid, NULL, tun_thread, st) == 0;
    if (!discovery_ok || !tun_ok) {
        LOG_ERROR("Cannot start threads");
        tund_request_stop();
    }

    uint8_t buf[AUTO_HDR_SIZE + TUND_MAX_PLAINTEXT];
    while (tund_is_running()) {
        if (platform_poll_one(st->sockfd, 250) <= 0) continue;
        struct sockaddr_in from = {0};
        socklen_t from_len = sizeof(from);
        int n = (int)recvfrom(st->sockfd, (char *)buf, sizeof(buf), 0, (struct sockaddr *)&from,
                              &from_len);
        if (n > 0 && auto_virt_ip(from.sin_addr.s_addr) != 0)
            handle_packet(st, buf, n, from.sin_addr.s_addr);
    }

    if (discovery_ok) pthread_join(discovery_tid, NULL);
    if (tun_ok) pthread_join(tun_tid, NULL);
    tun_close(&st->tun);
    sock_close(st->sockfd);
    pthread_mutex_destroy(&st->lock);
    return 0;
}
