// The stick's USB-C plug as a network adapter: does the iPhone share its net into it?
#pragma once
#include <stdint.h>

#include "esp_netif.h"
enum usbnet_state_t {
  UN_OFF,      // no phone or computer behind the cable
  UN_SEEN,     // it has taken the USB device
  UN_LAN,      // and switched it on as a network adapter
  UN_CLIENT,   // but it asks US for an address: it wants to get the net, not give it
  UN_ADDRESS,  // it gave an address: it shares its net
};
struct usbnet_info_t {
  usbnet_state_t state;
  uint32_t in, out;  // frames
  char ip[16];
};
void usbnet_begin(void (*say)(const char *));
void usbnet_info(usbnet_info_t *o);
esp_netif_t *usbnet_netif(void);  // nullptr = no net over it
uint32_t usbnet_up(void);         // bytes sent
