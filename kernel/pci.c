#include "pci.h"
#include "klog.h"

static u32 pci_address(u8 bus, u8 slot, u8 function, u8 offset)
{
    return 0x80000000u
        | ((u32)bus << 16)
        | ((u32)slot << 11)
        | ((u32)function << 8)
        | (offset & 0xFC);
}

static u32 pci_read32(u8 bus, u8 slot, u8 function, u8 offset)
{
    u32 address = pci_address(bus, slot, function, offset);
    u32 value;

    __asm__ volatile ("outl %0, %1" : : "a"(address), "Nd"((u16)0xCF8));
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"((u16)0xCFC));

    return value;
}

u32 pci_read_config(u8 bus, u8 slot, u8 function, u8 offset)
{
    return pci_read32(bus, slot, function, offset);
}

u16 pci_read16(u8 bus, u8 slot, u8 function, u8 offset)
{
    u32 value = pci_read32(bus, slot, function, offset);
    return (u16)(value >> ((offset & 2u) * 8u));
}

u8 pci_read8(u8 bus, u8 slot, u8 function, u8 offset)
{
    u32 value = pci_read32(bus, slot, function, offset);
    return (u8)(value >> ((offset & 3u) * 8u));
}

void pci_write32(u8 bus, u8 slot, u8 function, u8 offset, u32 value)
{
    u32 address = pci_address(bus, slot, function, offset);

    __asm__ volatile ("outl %0, %1" : : "a"(address), "Nd"((u16)0xCF8));
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"((u16)0xCFC));
}

void pci_write16(u8 bus, u8 slot, u8 function, u8 offset, u16 value)
{
    u32 address = pci_address(bus, slot, function, offset);

    __asm__ volatile ("outl %0, %1" : : "a"(address), "Nd"((u16)0xCF8));
    __asm__ volatile ("outw %0, %1"
                      : : "a"(value), "Nd"((u16)(0xCFC + (offset & 2u))));
}

void pci_enable(u8 bus, u8 slot, u8 function, u16 bits)
{
    u16 command = pci_read16(bus, slot, function, 0x04);
    pci_write16(bus, slot, function, 0x04, (u16)(command | bits));
}

int pci_device_matches_id(const struct pci_device *dev,
                          const struct pci_device_id *id)
{
    if (!dev || !id)
        return 0;

    if (id->vendor_id != PCI_ANY_ID &&
        dev->vendor_id != id->vendor_id)
        return 0;

    if (id->device_id != PCI_ANY_ID &&
        dev->device_id != id->device_id)
        return 0;

    if (id->class_code != PCI_ANY_CLASS &&
        dev->class_code != id->class_code)
        return 0;

    if (id->subclass != PCI_ANY_SUBCLASS &&
        dev->subclass != id->subclass)
        return 0;

    return 1;
}

/*
 * Scan PCI configuration space.
 * Additional functions are scanned only when function 0 advertises
 * a multifunction device in header-type bit 7.
 *
 * Entries are checked in array order, so put more-specific IDs first.
 */
int pci_find_id(const struct pci_device_id *ids,
                u32 count,
                struct pci_device *out,
                u32 *matched_index)
{
    u16 bus;
    u8 slot;

    if (!ids || count == 0 || !out)
        return 0;

    for (bus = 0; bus < 256; bus++) {
        for (slot = 0; slot < 32; slot++) {
            u32 id0 = pci_read32((u8)bus, slot, 0, 0);
            u32 header0;
            u8 max_functions;
            u8 function;

            if ((id0 & 0xFFFFu) == 0xFFFFu)
                continue;

            header0 = pci_read32((u8)bus, slot, 0, 0x0C);
            max_functions = ((header0 >> 23) & 1u) ? 8 : 1;

            for (function = 0; function < max_functions; function++) {
                u32 id;
                u32 classreg;
                u32 header;
                struct pci_device dev;
                u32 i;

                if (function == 0) {
                    id = id0;
                    header = header0;
                } else {
                    id = pci_read32((u8)bus, slot, function, 0);
                    if ((id & 0xFFFFu) == 0xFFFFu)
                        continue;

                    header = pci_read32((u8)bus, slot, function, 0x0C);
                }

                classreg = pci_read32((u8)bus, slot, function, 8);

                dev.bus = (u8)bus;
                dev.slot = slot;
                dev.function = function;
                dev.vendor_id = (u16)(id & 0xFFFFu);
                dev.device_id = (u16)(id >> 16);
                dev.class_code = (u8)(classreg >> 24);
                dev.subclass = (u8)(classreg >> 16);
                dev.prog_if = (u8)(classreg >> 8);
                dev.header_type = (u8)(header >> 16);

                for (i = 0; i < count; i++) {
                    if (!pci_device_matches_id(&dev, &ids[i]))
                        continue;

                    *out = dev;

                    if (matched_index)
                        *matched_index = i;

                    return 1;
                }
            }
        }
    }

    return 0;
}

int pci_find_device(u16 vendor_id, u16 device_id,
                    struct pci_device *out)
{
    const struct pci_device_id id = {
        vendor_id,
        device_id,
        PCI_ANY_CLASS,
        PCI_ANY_SUBCLASS
    };

    return pci_find_id(&id, 1, out, (u32 *)0);
}

/*
 * Return a BAR's size when it fits in u32.
 * A 64-bit BAR larger than 4 GiB cannot be represented by this API,
 * so this function returns 0 for that case.
 *
 * BAR probing temporarily disables I/O and memory decoding and restores
 * the original BAR values and command register before returning.
 */
u32 pci_bar_size(u8 bus, u8 slot, u8 function, int n)
{
    u8 offset;
    u16 command;
    u32 original_low;
    u32 mask_low;
    u32 size;

    if (n < 0 || n > 5)
        return 0;

    offset = (u8)(0x10 + n * 4);
    command = pci_read16(bus, slot, function, 0x04);
    original_low = pci_read32(bus, slot, function, offset);

    if (original_low & 1u) {
        /* I/O BAR */
        pci_write16(bus, slot, function, 0x04,
                    (u16)(command & ~(u16)3u));

        pci_write32(bus, slot, function, offset, 0xFFFFFFFFu);
        mask_low = pci_read32(bus, slot, function, offset);

        pci_write32(bus, slot, function, offset, original_low);
        pci_write16(bus, slot, function, 0x04, command);

        mask_low &= 0xFFFFFFFCu;
        if (mask_low == 0)
            return 0;

        size = (u32)(~mask_low + 1u);
        return size;
    } else {
        u32 bar_type = (original_low >> 1) & 3u;

        if (bar_type == 3u)
            return 0;

        if (bar_type == 2u) {
            u32 original_high;
            u32 mask_high;
            unsigned long long mask64;
            unsigned long long size64;

            if (n == 5)
                return 0;

            original_high = pci_read32(bus, slot, function,
                                       (u8)(offset + 4));

            pci_write16(bus, slot, function, 0x04,
                        (u16)(command & ~(u16)3u));

            pci_write32(bus, slot, function, offset, 0xFFFFFFFFu);
            pci_write32(bus, slot, function, (u8)(offset + 4),
                        0xFFFFFFFFu);

            mask_low = pci_read32(bus, slot, function, offset);
            mask_high = pci_read32(bus, slot, function,
                                   (u8)(offset + 4));

            pci_write32(bus, slot, function, offset, original_low);
            pci_write32(bus, slot, function, (u8)(offset + 4),
                        original_high);
            pci_write16(bus, slot, function, 0x04, command);

            mask64 = ((unsigned long long)mask_high << 32)
                   | (unsigned long long)(mask_low & 0xFFFFFFF0u);

            if (mask64 == 0)
                return 0;

            size64 = (~mask64) + 1ULL;
            if (size64 > 0xFFFFFFFFULL)
                return 0;

            return (u32)size64;
        }

        /* 32-bit memory BAR (also covers the legacy below-1-MiB type). */
        pci_write16(bus, slot, function, 0x04,
                    (u16)(command & ~(u16)3u));

        pci_write32(bus, slot, function, offset, 0xFFFFFFFFu);
        mask_low = pci_read32(bus, slot, function, offset);

        pci_write32(bus, slot, function, offset, original_low);
        pci_write16(bus, slot, function, 0x04, command);

        if (bar_type == 1u) {
            mask_low &= 0x000FFFF0u;
            if (mask_low == 0)
                return 0;

            size = (u32)(((~mask_low) & 0x000FFFFFu) + 1u);
            return size;
        }

        mask_low &= 0xFFFFFFF0u;
        if (mask_low == 0)
            return 0;

        size = (u32)(~mask_low + 1u);
        return size;
    }
}

void pci_dump_ide(u8 bus, u8 slot, u8 function)
{
    u8 prog_if = pci_read8(bus, slot, function, 0x09);
    int n;

    kinfo("pci", "%x:%x.%x prog-if %x cmd %x",
          bus, slot, function, prog_if,
          pci_read16(bus, slot, function, 0x04));

    for (n = 0; n < 6; n++) {
        kinfo("pci", "  bar%d %x", n,
              pci_read_config(bus, slot, function,
                              (u8)(0x10 + n * 4)));
    }

    kinfo("pci", "  ide_tim %x %x",
          pci_read16(bus, slot, function, 0x40),
          pci_read16(bus, slot, function, 0x42));
}