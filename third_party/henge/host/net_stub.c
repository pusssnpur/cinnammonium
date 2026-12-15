#include "net_slirp.h"

uint64_t hv_net_tx_frames = 0;
uint64_t hv_net_rx_frames = 0;

void hv_net_set_share_socket(const char *path) { (void)path; }
int hv_net_attach(HvMachine *m, HvVirtioNet *n) {
    (void)m;
    (void)n;
    return -1;
}
void hv_net_detach(void) {}
void hv_net_poll(void) {}
void hv_net_set_mdns_handler(hv_net_mdns_tx_cb cb) { (void)cb; }
void hv_net_inject_mdns_ipv4(const uint8_t *payload, uint32_t len, uint32_t src_ip_be, uint16_t src_port) {
    (void)payload;
    (void)len;
    (void)src_ip_be;
    (void)src_port;
}
