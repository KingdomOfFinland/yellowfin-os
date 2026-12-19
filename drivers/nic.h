#ifndef NIC_H
#define NIC_H

#include "pci.h"

int nic_detect(struct pci_device *out);
int nic_init(struct pci_device *dev);

/* Wi-Fi discovery is separate from the active Ethernet NIC API. */
int nic_wifi_detect(struct pci_device *out);
int nic_wifi_is_detected(void);

int nic_is_ready(void);
const char *nic_name(void);

int nic_get_mac(u8 mac[6]);
int nic_send(const void *data, u16 length);
int nic_receive(void *buffer, u16 capacity);

void nic_rx_debug(void);

#endif
