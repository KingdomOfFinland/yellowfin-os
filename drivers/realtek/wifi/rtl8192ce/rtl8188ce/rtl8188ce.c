/*
 * rtl8188ce.c - Realtek RTL8188CE wireless PCIe driver
 * YellowfinOS
 *
 * Initial milestone: safe PCI identification only.
 * No device registers are written and firmware is not loaded here.
 */

#include "rtl8188ce.h"
#include "klog.h"

int rtl8188ce_detect(struct pci_device *out)
{
    if (!out)
        return 0;

    if (!pci_find_device(RTL8188CE_VENDOR_ID,
                         RTL8188CE_DEVICE_ID,
                         out))
        return 0;

    return 1;
}

int rtl8188ce_probe(struct pci_device *out)
{
    struct pci_device found;
    u32 bar0;

    if (!rtl8188ce_detect(&found)) {
        kwarn("rtl8188ce", "RTL8188CE not found", 0);
        return 0;
    }

    bar0 = pci_read_config(found.bus,
                           found.slot,
                           found.function,
                           0x10);

    kinfo("rtl8188ce", "Realtek RTL8188CE detected");
    kinfo("rtl8188ce", "PCI location %x:%x.%x",
          found.bus, found.slot, found.function);
    kinfo("rtl8188ce", "PCI class %x:%x prog-if %x",
          found.class_code, found.subclass, found.prog_if);
    kinfo("rtl8188ce", "BAR0 raw value: %08x", bar0);

    if (out)
        *out = found;

    /*
     * This is identification, not operational initialization.
     * Do not enable bus mastering or touch device registers yet.
     */
    kinfo("rtl8188ce", "PCI identification complete; hardware init pending");

    return 1;
}