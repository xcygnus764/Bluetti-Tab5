#!/usr/bin/env python3
"""One change to espressif/mdns that a Tab5 on two nets needs.
Usage: patch_mdns.py <project>/managed_components/espressif__mdns
Safe to run again.

The phone's hotspot is one net for its Wi-Fi, Bluetooth and USB. Joined over two of
them the Tab5 heard its own name from its other side, took that for a stranger and
called itself bluetti-2. Now an address of our own is no stranger.
"""
import sys, pathlib
f = pathlib.Path(sys.argv[1]) / "mdns_receive.c"
s = f.read_text()
def sub(a, b):
    global s
    if b in s: return
    if s.count(a) != 1: sys.exit("mdns_receive.c: text not found once - another version of mdns?\n" + a)
    s = s.replace(a, b)
sub("""static int check_a_collision(esp_ip4_addr_t *ip, mdns_if_t tcpip_if)
{
    esp_netif_ip_info_t if_ip_info;
    esp_netif_ip_info_t other_ip_info;
    if (!ip->addr) {
        return 1;//denial! they win
    }
""", """static int check_a_collision(esp_ip4_addr_t *ip, mdns_if_t tcpip_if)
{
    esp_netif_ip_info_t if_ip_info;
    esp_netif_ip_info_t other_ip_info;
    if (!ip->addr) {
        return 1;//denial! they win
    }
    /* Display Plus: heard from our own other side (the phone joins Wi-Fi, Bluetooth and USB) */
    for (mdns_if_t i = 0; i < MDNS_MAX_INTERFACES; i++) {
        esp_netif_t *own = i == tcpip_if ? NULL : mdns_priv_get_esp_netif(i);
        if (own && !esp_netif_get_ip_info(own, &other_ip_info) && other_ip_info.ip.addr == ip->addr) {
            return -1;
        }
    }
""")
sub("""static int check_aaaa_collision(esp_ip6_addr_t *ip, mdns_if_t tcpip_if)
{
""", """static int check_aaaa_collision(esp_ip6_addr_t *ip, mdns_if_t tcpip_if)
{
    /* Display Plus: as above */
    for (mdns_if_t i = 0; i < MDNS_MAX_INTERFACES; i++) {
        esp_ip6_addr_t o;
        esp_netif_t *own = i == tcpip_if ? NULL : mdns_priv_get_esp_netif(i);
        if (own && !esp_netif_get_ip6_linklocal(own, &o) && !memcmp(o.addr, ip->addr, sizeof(o.addr))) {
            return -1;
        }
    }
""")
f.write_text(s)
print("mdns patched")
