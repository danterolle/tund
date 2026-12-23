#include "../../src/core/auto/auto.h"
#include "sitest.h"

static uint32_t ip(const char *text) {
    struct in_addr addr;
    return inet_pton(AF_INET, text, &addr) == 1 ? addr.s_addr : 0;
}

static void test_address_mapping(void) {
    CHECK(auto_virt_ip(ip("100.64.1.2")) == ip("10.64.1.2"));
    CHECK(auto_virt_ip(ip("100.127.254.9")) == ip("10.127.254.9"));
    CHECK(auto_virt_ip(ip("100.128.0.1")) == 0);
    CHECK(auto_virt_ip(ip("192.168.1.5")) == 0);
    CHECK(auto_ts_ip(ip("10.84.175.57")) == ip("100.84.175.57"));
}

static void test_status_lines(void) {
    auto_device_t d;
    CHECK(auto_parse_status_line("100.64.1.2      pc        me@      windows -  \n", &d));
    CHECK(d.ts_ip == ip("100.64.1.2") && strcmp(d.name, "pc") == 0);
    CHECK(auto_parse_status_line(
        "100.64.1.1  keita-pc  k@  linux  active; direct 1.2.3.4:41641, tx 1 rx 2\n", &d));
    CHECK(auto_parse_status_line("100.64.1.5  offline-pc  k@  windows  -\n", &d));
    CHECK(!auto_parse_status_line("100.64.1.3  deck  me@  linux  offline, last seen 2d ago\n", &d));
    CHECK(!auto_parse_status_line("100.64.1.3  deck  me@  linux  idle; offline\n", &d));
    CHECK(!auto_parse_status_line("100.90.106.8  iphone  me@  iOS  -\n", &d));
    CHECK(!auto_parse_status_line("100.90.106.9  pixel  me@  android  -\n", &d));
    CHECK(!auto_parse_status_line("\n", &d));
    CHECK(!auto_parse_status_line("# Health check:\n", &d));
    CHECK(!auto_parse_status_line("Tailscale is stopped.\n", &d));
}

int main(void) {
    test_address_mapping();
    test_status_lines();
    return sitest_finish("auto mode tests");
}
