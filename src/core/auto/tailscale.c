#include "auto.h"

#include <stdlib.h>

/* Fixed paths on Windows: TunD runs as Administrator and must not search the current folder. */
#ifdef _WIN32
#define popen          _popen
#define pclose         _pclose
#define STATUS_COMMAND "\"\"%ProgramFiles%\\Tailscale\\tailscale.exe\" status 2>nul\""
#else
#define STATUS_COMMAND                                                                             \
    "PATH=\"$PATH:/usr/bin:/usr/sbin:/usr/local/bin:/opt/homebrew/bin:/opt/tailscale\"; "          \
    "if command -v tailscale >/dev/null; then tailscale status; "                                  \
    "else /Applications/Tailscale.app/Contents/MacOS/Tailscale status; fi 2>/dev/null"
#endif

uint32_t auto_virt_ip(uint32_t ts_ip) {
    uint32_t host = ntohl(ts_ip);
    if ((host & AUTO_NETMASK) != AUTO_TS_SUBNET) return 0;
    return htonl(AUTO_VIRT_SUBNET | (host & ~AUTO_NETMASK));
}

uint32_t auto_ts_ip(uint32_t virt_ip) {
    return htonl(AUTO_TS_SUBNET | (ntohl(virt_ip) & ~AUTO_NETMASK));
}

/* Line format: "100.64.1.2  pc  user@  windows  active; direct ..." */
bool auto_parse_status_line(const char *line, auto_device_t *out) {
    char ip[16];
    int rest = 0;
    memset(out, 0, sizeof(*out));
    if (sscanf(line, "%15s %63s %n", ip, out->name, &rest) != 2 || rest == 0) return false;

    struct in_addr addr;
    if (inet_pton(AF_INET, ip, &addr) != 1 || auto_virt_ip(addr.s_addr) == 0) return false;
    out->ts_ip = addr.s_addr;

    /* Phones cannot run TunD, and contacting them would only drain their battery. */
    static const char *const skip[] = {" iOS ", " android ", " tvOS ", "offline"};
    for (size_t i = 0; i < sizeof(skip) / sizeof(skip[0]); i++)
        if (strstr(line + rest, skip[i])) return false;
    return true;
}

int auto_list_devices(auto_device_t *self, auto_device_t *peers, int max_peers) {
    FILE *out = popen(STATUS_COMMAND, "r");
    if (!out) return -1;

    char line[1024];
    bool have_self = false;
    int count = 0;
    while (fgets(line, sizeof(line), out)) {
        auto_device_t device;
        if (!auto_parse_status_line(line, &device)) continue;
        if (!have_self) { /* tailscale prints this device first */
            *self = device;
            have_self = true;
        } else if (count < max_peers) {
            peers[count++] = device;
        }
    }
    pclose(out);
    return have_self ? count : -1;
}
