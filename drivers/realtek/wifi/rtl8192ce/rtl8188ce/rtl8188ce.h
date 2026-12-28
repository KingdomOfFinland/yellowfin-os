#ifndef RTL8188CE_H
#define RTL8188CE_H

#include "pci.h"

/* Realtek RTL8188CE PCI identity. */
#define RTL8188CE_VENDOR_ID 0x10ECu
#define RTL8188CE_DEVICE_ID 0x8176u

/*
 * Locate the RTL8188CE in PCI configuration space.
 * Returns 1 when the exact PCI ID is found and fills *out.
 */
int rtl8188ce_detect(struct pci_device *out);

/*
 * Initial driver entry point.
 * Detection only for now; hardware initialization is not implemented yet.
 */
int rtl8188ce_probe(struct pci_device *out);

#endif