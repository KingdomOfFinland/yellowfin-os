#include "nic.h"
#include "e1000.h"
#include "copy-sh/ne2k/ne2k.h"
#include "realtek/wifi/rtl8192ce/rtl8188ce/rtl8188ce.h"
#include "klog.h"

struct nic_ops {
    const char *name;
    int (*probe)(void);
    int (*is_ready)(void);
    int (*get_mac)(u8 mac[6]);
    int (*send)(const void *, u16);
    int (*receive)(void *, u16);
    void (*rx_debug)(void);
};

static int wifi_detected;

static int e1000_probe(void)
{
    struct pci_device dev;
    if (!e1000_detect(&dev))
        return 0;
    pci_enable(dev.bus, dev.slot, dev.function, 0x02);
    return e1000_init(&dev);
}

static int ne2k_probe(void)
{
    struct pci_device dev;
    if (!ne2k_detect(&dev))
        return 0;
    pci_enable(dev.bus, dev.slot, dev.function, 0x02);
    return ne2k_init(&dev);
}

static const struct nic_ops drivers[] = {
    {
        "e1000", e1000_probe, e1000_is_ready, e1000_get_mac,
        e1000_send, e1000_receive, e1000_rx_debug
    },
    {
        "ne2k", ne2k_probe, ne2k_is_ready, ne2k_get_mac,
        ne2k_send, ne2k_receive, 0
    }
};

static const struct nic_ops *nic;

/* Wi-Fi discovery is separate from the active Ethernet NIC. */
int nic_wifi_detect(struct pci_device *out)
{
    struct pci_device found;
    wifi_detected = rtl8188ce_detect(&found);
    if (wifi_detected && out)
        *out = found;
    return wifi_detected;
}

int nic_wifi_is_detected(void)
{
    return wifi_detected;
}

int nic_detect(struct pci_device *out)
{
    if (!out)
        return 0;
    if (e1000_detect(out))
        return 1;
    if (ne2k_detect(out))
        return 1;
    return 0;
}

int nic_init(struct pci_device *dev)
{
    u32 i;
    struct pci_device wifi_dev;

    nic = 0;

    /* Identify Wi-Fi without enabling bus mastering or touching registers. */
    if (nic_wifi_detect(&wifi_dev)) {
        kinfo("nic", "RTL8188CE Wi-Fi adapter detected");
        kinfo("nic", "wireless initialization is not implemented yet");
    }

    if (dev) {
        struct pci_device found;
        if (e1000_detect(&found) &&
            found.vendor_id == dev->vendor_id &&
            found.device_id == dev->device_id) {
            if (e1000_init(dev)) {
                nic = &drivers[0];
                kinfo("nic", "using %s", nic->name);
                return 1;
            }
        }
        if (ne2k_detect(&found) &&
            found.vendor_id == dev->vendor_id &&
            found.device_id == dev->device_id) {
            if (ne2k_init(dev)) {
                nic = &drivers[1];
                kinfo("nic", "using %s", nic->name);
                return 1;
            }
        }
    }

    for (i = 0; i < sizeof(drivers) / sizeof(drivers[0]); i++) {
        if (drivers[i].probe()) {
            nic = &drivers[i];
            kinfo("nic", "using %s", nic->name);
            return 1;
        }
    }

    kwarn("nic", "no supported Ethernet network card found", 0);
    return 0;
}

int nic_is_ready(void) { return nic && nic->is_ready(); }
const char *nic_name(void) { return nic ? nic->name : "none"; }
int nic_get_mac(u8 mac[6]) { return nic ? nic->get_mac(mac) : 0; }
int nic_send(const void *data, u16 length) { return nic ? nic->send(data, length) : 0; }
int nic_receive(void *buffer, u16 capacity) { return nic ? nic->receive(buffer, capacity) : 0; }

void nic_rx_debug(void)
{
    if (nic && nic->rx_debug)
        nic->rx_debug();
}