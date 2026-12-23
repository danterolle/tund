#ifdef __linux__

#include "tun.h"
#include "tund.h"
#include "log.h"

#include <fcntl.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <net/route.h>
#include <linux/if_tun.h>

int tun_open(tun_device_t *dev) {
    struct ifreq ifr;
    int fd;

    fd = open("/dev/net/tun", O_RDWR);
    if (fd < 0) {
        LOG_ERROR("Cannot open /dev/net/tun: %s. Run with sudo/CAP_NET_ADMIN and ensure the tun "
                  "kernel module is available.",
                  strerror(errno));
        return -1;
    }

    memset(&ifr, 0, sizeof(ifr));
    ifr.ifr_flags = IFF_TUN | IFF_NO_PI;
    strncpy(ifr.ifr_name, "tund%d", IFNAMSIZ);

    if (ioctl(fd, TUNSETIFF, (void *)&ifr) < 0) {
        LOG_ERROR("Cannot create Linux TUN interface: %s. Run with sudo/CAP_NET_ADMIN and check "
                  "/dev/net/tun.",
                  strerror(errno));
        close(fd);
        return -1;
    }

    dev->fd = fd;
    strncpy(dev->ifname, ifr.ifr_name, TUN_IFNAME_MAX - 1);
    dev->ifname[TUN_IFNAME_MAX - 1] = '\0';
    dev->mtu = TUND_TUN_MTU;

    LOG_INFO("TUN interface created: %s (fd=%d)", dev->ifname, dev->fd);
    return 0;
}

void tun_close(tun_device_t *dev) {
    if (dev->fd >= 0) {
        LOG_INFO("Closing TUN interface: %s", dev->ifname);
        close(dev->fd);
        dev->fd = -1;
    }
}

/* Without these, discovery packets follow the default route and never reach TunD. */
static void add_group_route(int sock, tun_device_t *dev, uint32_t dest, uint32_t netmask) {
    struct rtentry route;
    memset(&route, 0, sizeof(route));

    struct sockaddr_in *dst = (struct sockaddr_in *)&route.rt_dst;
    dst->sin_family = AF_INET;
    dst->sin_addr.s_addr = htonl(dest);
    struct sockaddr_in *mask = (struct sockaddr_in *)&route.rt_genmask;
    mask->sin_family = AF_INET;
    mask->sin_addr.s_addr = htonl(netmask);
    route.rt_flags = RTF_UP;
    route.rt_dev = dev->ifname;

    if (ioctl(sock, SIOCADDRT, &route) < 0)
        LOG_WARN("Cannot add a discovery route on %s: %s. Some games may not find each other.",
                 dev->ifname, strerror(errno));
}

int tun_set_ip(tun_device_t *dev, uint32_t ip, uint32_t netmask) {
    struct ifreq ifr;
    int sock;

    sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        LOG_ERROR("Cannot open socket for Linux interface configuration: %s.", strerror(errno));
        return -1;
    }

    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, dev->ifname, IFNAMSIZ);

    struct sockaddr_in *addr = (struct sockaddr_in *)&ifr.ifr_addr;
    addr->sin_family = AF_INET;
    addr->sin_addr.s_addr = ip;
    if (ioctl(sock, SIOCSIFADDR, &ifr) < 0) {
        LOG_ERROR("Cannot set Linux TUN IP address: %s. Check privileges and whether 10.9.0.0/24 "
                  "conflicts with another interface.",
                  strerror(errno));
        close(sock);
        return -1;
    }

    addr = (struct sockaddr_in *)&ifr.ifr_netmask;
    addr->sin_family = AF_INET;
    addr->sin_addr.s_addr = netmask;
    if (ioctl(sock, SIOCSIFNETMASK, &ifr) < 0) {
        LOG_ERROR("Cannot set Linux TUN netmask: %s.", strerror(errno));
        close(sock);
        return -1;
    }

    if (ioctl(sock, SIOCGIFFLAGS, &ifr) < 0) {
        LOG_ERROR("ioctl(SIOCGIFFLAGS) failed: %s", strerror(errno));
        close(sock);
        return -1;
    }
    ifr.ifr_flags |= IFF_UP | IFF_RUNNING;
    if (ioctl(sock, SIOCSIFFLAGS, &ifr) < 0) {
        LOG_ERROR("ioctl(SIOCSIFFLAGS) failed: %s", strerror(errno));
        close(sock);
        return -1;
    }

    add_group_route(sock, dev, 0xFFFFFFFFU, 0xFFFFFFFFU); /* 255.255.255.255 */
    add_group_route(sock, dev, 0xE0000000U, 0xF0000000U); /* 224.0.0.0/4 multicast */

    close(sock);

    char ip_str[TUND_IP_STR_LEN];
    char mask_str[TUND_IP_STR_LEN];
    LOG_INFO("Configured %s: %s/%s", dev->ifname, ip_to_str_buf(ip, ip_str, sizeof(ip_str)),
             ip_to_str_buf(netmask, mask_str, sizeof(mask_str)));
    return 0;
}

int tun_set_mtu(tun_device_t *dev, int mtu) {
    struct ifreq ifr;
    int sock;

    sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) return -1;

    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, dev->ifname, IFNAMSIZ);
    ifr.ifr_mtu = mtu;

    if (ioctl(sock, SIOCSIFMTU, &ifr) < 0) {
        LOG_ERROR("Cannot set Linux TUN MTU to %d: %s.", mtu, strerror(errno));
        close(sock);
        return -1;
    }

    close(sock);
    dev->mtu = mtu;
    LOG_INFO("MTU set to %d on %s", mtu, dev->ifname);
    return 0;
}

int tun_read(tun_device_t *dev, uint8_t *buf, int bufsize) {
    struct pollfd pfd;
    pfd.fd = dev->fd;
    pfd.events = POLLIN;

    int ready = poll(&pfd, 1, 250);
    if (ready <= 0) return 0;

    return (int)read(dev->fd, buf, (size_t)bufsize);
}

int tun_write(tun_device_t *dev, const uint8_t *buf, int len) {
    return (int)write(dev->fd, buf, (size_t)len);
}

#endif /* __linux__ */
