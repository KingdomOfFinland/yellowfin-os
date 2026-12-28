#ifndef NE2K_H
#define NE2K_H

#include "pci.h"

int ne2k_detect(struct pci_device *out);
int ne2k_init(struct pci_device *dev);

int ne2k_is_ready(void);
int ne2k_get_mac(u8 mac[6]);

int ne2k_send(const void *data, u16 length);
int ne2k_receive(void *buffer, u16 capacity);

#endif