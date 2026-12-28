
/*
 * ne2k.c - NE2000 / DP8390-compatible network driver
 * YellowfinOS
 *
 * Initial implementation:
 * - PCI detection by Ethernet class
 * - I/O BAR validation
 * - Hardware reset
 * - PROM MAC address reading
 *
 * Packet TX/RX will be implemented after hardware validation.
 */

#include "ne2k.h"
#include "ne2k_regs.h"
#include "klog.h"

/* NE2000 I/O registers */
#define NE2K_DATA       0x10
#define NE2K_RESET      0x1F

/* Driver state */
static u16 ne2k_io_base;
static u8 ne2k_mac[6];
static int ne2k_ready;

/* Port I/O */

static inline u8 ne2k_inb(u16 port)
{
    u8 value;

    __asm__ volatile (
        "inb %1, %0"
        : "=a"(value)
        : "Nd"(port)
    );

    return value;
}

static inline void ne2k_outb(u16 port, u8 value)
{
    __asm__ volatile (
        "outb %0, %1"
        :
        : "a"(value), "Nd"(port)
    );
}

/* Register access */

static u8 ne2k_read(u8 reg)
{
    return ne2k_inb(ne2k_io_base + reg);
}

static void ne2k_write(u8 reg, u8 value)
{
    ne2k_outb(ne2k_io_base + reg, value);
}

/* PCI detection */

int ne2k_detect(struct pci_device *out)
{
    u16 bus;
    u8 slot;
    u8 function;

    if (!out)
        return 0;

    for (bus = 0; bus < 256; bus++) {
        for (slot = 0; slot < 32; slot++) {
            u32 id0;

            id0 = pci_read_config(
                (u8)bus, slot, 0, 0
            );

            if ((id0 & 0xFFFFu) == 0xFFFFu)
                continue;

            for (function = 0; function < 8; function++) {
                u32 id;
                u32 classreg;
                u32 header;
                u32 bar0;

                if (function == 0) {
                    id = id0;
                } else {
                    id = pci_read_config(
                        (u8)bus, slot, function, 0
                    );

                    if ((id & 0xFFFFu) == 0xFFFFu)
                        continue;
                }

                classreg = pci_read_config(
                    (u8)bus, slot, function, 0x08
                );

                /* Ethernet controller: class 02, subclass 00 */
                if (((classreg >> 24) & 0xFF) != 0x02)
                    continue;

                if (((classreg >> 16) & 0xFF) != 0x00)
                    continue;

                bar0 = pci_read_config(
                    (u8)bus, slot, function, 0x10
                );

                if (bar0 == 0 || bar0 == 0xFFFFFFFFu)
                    continue;

                /* NE2000-compatible PCI devices use I/O space. */
                if (!(bar0 & 1u))
                    continue;

                ne2k_io_base = (u16)(bar0 & 0xFFFCu);

                header = pci_read_config(
                    (u8)bus, slot, function, 0x0C
                );

                out->bus = (u8)bus;
                out->slot = slot;
                out->function = function;
                out->vendor_id = (u16)(id & 0xFFFFu);
                out->device_id = (u16)(id >> 16);
                out->class_code = (u8)(classreg >> 24);
                out->subclass = (u8)(classreg >> 16);
                out->prog_if = (u8)(classreg >> 8);
                out->header_type = (u8)(header >> 16);

                kinfo("ne2k", "PCI Ethernet controller found");
                kinfo("ne2k", "Vendor: %04x Device: %04x",
                      out->vendor_id, out->device_id);
                kinfo("ne2k", "I/O base: %04x", ne2k_io_base);

                return 1;
            }
        }
    }

    kwarn("ne2k", "No compatible PCI Ethernet controller found", 0);
    return 0;
}

/* Read the station MAC address from the NE2000 PROM */

static int ne2k_read_prom(void)
{
    u8 prom[32];
    u32 i;
    u32 wait;

    /* Stop the controller before accessing PROM. */
    ne2k_write(NE2K_CR,
               NE2K_CR_STOP | NE2K_CR_RD2 | NE2K_CR_PAGE0);

    ne2k_write(NE2K_DCR, 0x48);
    ne2k_write(NE2K_RBCR0, 32);
    ne2k_write(NE2K_RBCR1, 0);
    ne2k_write(NE2K_RSAR0, 0);
    ne2k_write(NE2K_RSAR1, 0);

    ne2k_write(NE2K_ISR, 0xFF);

    /* Begin remote DMA read. */
    ne2k_write(NE2K_CR,
               NE2K_CR_START | NE2K_CR_RD0 | NE2K_CR_PAGE0);

    for (i = 0; i < 32; i++)
        prom[i] = ne2k_read(NE2K_DATA);

    /* Wait for remote DMA completion. */
    for (wait = 0; wait < 1000000u; wait++) {
        if (ne2k_read(NE2K_ISR) & NE2K_ISR_RDC)
            break;
    }

    if (wait == 1000000u) {
        kwarn("ne2k", "PROM read timed out", 0);
        return 0;
    }

    ne2k_write(NE2K_ISR, NE2K_ISR_RDC);

    /* NE2000 PROM stores each MAC byte in alternating positions. */
    for (i = 0; i < 6; i++)
        ne2k_mac[i] = prom[i * 2];

    kinfo("ne2k", "MAC: %02x:%02x:%02x:%02x:%02x:%02x",
          ne2k_mac[0], ne2k_mac[1], ne2k_mac[2],
          ne2k_mac[3], ne2k_mac[4], ne2k_mac[5]);

    return 1;
}

/* Hardware initialization */

int ne2k_init(struct pci_device *dev)
{
    u8 reset_value;
    u32 wait;
    u32 i;

    if (!dev || !ne2k_io_base)
        return 0;

    ne2k_ready = 0;

    /* Enable PCI I/O decoding. */
    pci_enable(
        dev->bus,
        dev->slot,
        dev->function,
        0x01
    );

    /* Reset the controller. */
    reset_value = ne2k_inb(ne2k_io_base + NE2K_RESET);
    ne2k_outb(ne2k_io_base + NE2K_RESET, reset_value);

    for (wait = 0; wait < 1000000u; wait++) {
        if (ne2k_read(NE2K_ISR) & NE2K_ISR_RST)
            break;
    }

    if (wait == 1000000u) {
        kwarn("ne2k", "Hardware reset timed out", 0);
        return 0;
    }

    ne2k_write(NE2K_ISR, 0xFF);

    if (!ne2k_read_prom())
        return 0;

    /* Configure the receive ring and controller. */
    ne2k_write(NE2K_CR,
               NE2K_CR_STOP | NE2K_CR_RD2 | NE2K_CR_PAGE0);

    ne2k_write(NE2K_DCR, 0x49);
    ne2k_write(NE2K_RBCR0, 0);
    ne2k_write(NE2K_RBCR1, 0);

    ne2k_write(NE2K_RCR, NE2K_RCR_MON);
    ne2k_write(NE2K_TCR, NE2K_TCR_LB_NORMAL);

    ne2k_write(NE2K_PSTART, NE2K_RX_START);
    ne2k_write(NE2K_PSTOP, NE2K_RX_STOP);
    ne2k_write(NE2K_BNRY, NE2K_RX_START);

    ne2k_write(NE2K_TPSR, NE2K_TX_START);

    /* Program the MAC address and receive ring pointer. */
    ne2k_write(NE2K_CR,
               NE2K_CR_STOP | NE2K_CR_RD2 | NE2K_CR_PAGE1);

    for (i = 0; i < 6; i++)
        ne2k_write((u8)(NE2K_PAR0 + i), ne2k_mac[i]);

    ne2k_write(NE2K_CURR, NE2K_RX_START + 1);

    for (i = 0; i < 8; i++)
        ne2k_write((u8)(NE2K_MAR0 + i), 0x00);

    /* Return to page zero and start the controller. */
    ne2k_write(NE2K_CR,
               NE2K_CR_START | NE2K_CR_RD2 | NE2K_CR_PAGE0);

    ne2k_write(NE2K_RCR, NE2K_RCR_AB);
    ne2k_write(NE2K_IMR, 0x00);
    ne2k_write(NE2K_ISR, 0xFF);

    ne2k_ready = 1;

    kok("ne2k", "controller initialized");
    kok("ne2k", "network interface ready");

    return 1;
}

/* Interface API */

int ne2k_is_ready(void)
{
    return ne2k_ready;
}

int ne2k_get_mac(u8 mac[6])
{
    u32 i;

    if (!ne2k_ready || !mac)
        return 0;

    for (i = 0; i < 6; i++)
        mac[i] = ne2k_mac[i];

    return 1;
}

static inline u16 ne2k_inw(u16 port)
{
    u16 v;
    __asm__ volatile ("inw %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

static inline void ne2k_outw(u16 port, u16 v)
{
    __asm__ volatile ("outw %0, %1" : : "a"(v), "Nd"(port));
}

/* port 0x80 read is about 1 us */
static void ne2k_delay_us(u32 us)
{
    while (us--)
        ne2k_inb(0x80);
}

static int ne2k_dma_wait(void)
{
    u32 wait;

    for (wait = 0; wait < 1000000u; wait++) {
        if (ne2k_read(NE2K_ISR) & NE2K_ISR_RDC) {
            ne2k_write(NE2K_ISR, NE2K_ISR_RDC);
            return 1;
        }
    }
    kwarn("ne2k", "remote DMA timed out", 0);
    return 0;
}

/* Read len bytes from NIC memory (word mode, count rounded up to even). */
static int ne2k_dma_read(u16 addr, void *buf, u16 len)
{
    u8 *p = (u8 *)buf;
    u16 n = (u16)((len + 1) & ~1u);
    u16 i;

    ne2k_write(NE2K_RBCR0, (u8)(n & 0xFF));
    ne2k_write(NE2K_RBCR1, (u8)(n >> 8));
    ne2k_write(NE2K_RSAR0, (u8)(addr & 0xFF));
    ne2k_write(NE2K_RSAR1, (u8)(addr >> 8));
    ne2k_write(NE2K_CR, NE2K_CR_START | NE2K_CR_RD0 | NE2K_CR_PAGE0);

    for (i = 0; i < n; i += 2) {
        u16 w = ne2k_inw((u16)(ne2k_io_base + NE2K_DATA));
        p[i] = (u8)w;
        if ((u16)(i + 1) < len)
            p[i + 1] = (u8)(w >> 8);
    }
    return ne2k_dma_wait();
}

static u8 ne2k_read_curr(void)
{
    u8 curr;

    ne2k_write(NE2K_CR, NE2K_CR_START | NE2K_CR_RD2 | NE2K_CR_PAGE1);
    curr = ne2k_read(NE2K_CURR);
    ne2k_write(NE2K_CR, NE2K_CR_START | NE2K_CR_RD2 | NE2K_CR_PAGE0);
    return curr;
}

/* Ring overflow: restart the receiver and drop what is in the ring. */
static void ne2k_overflow(void)
{
    u8 b;

    ne2k_write(NE2K_CR, NE2K_CR_STOP | NE2K_CR_RD2 | NE2K_CR_PAGE0);
    ne2k_delay_us(2000);                 /* chip needs >= 1.6 ms */
    ne2k_write(NE2K_RBCR0, 0);
    ne2k_write(NE2K_RBCR1, 0);
    ne2k_write(NE2K_TCR, NE2K_TCR_LB0);  /* loopback while restarting */
    ne2k_write(NE2K_CR, NE2K_CR_START | NE2K_CR_RD2 | NE2K_CR_PAGE0);

    b = (u8)(ne2k_read_curr() - 1);
    if (b < NE2K_RX_START)
        b = NE2K_RX_STOP - 1;
    ne2k_write(NE2K_BNRY, b);

    ne2k_write(NE2K_ISR, NE2K_ISR_OVW);
    ne2k_write(NE2K_TCR, NE2K_TCR_LB_NORMAL);
}

int ne2k_send(const void *data, u16 length)
{
    const u8 *p = (const u8 *)data;
    u16 total, i;
    u32 wait;

    if (!ne2k_ready || !data || length == 0 ||
        length > NE2K_MAX_FRAME - 4)      /* no FCS: 1514 max */
        return 0;

    total = length < NE2K_MIN_FRAME ? NE2K_MIN_FRAME : length;
    total = (u16)((total + 1) & ~1u);     /* word mode: even count */

    /* previous transmit still running? */
    for (wait = 0; wait < 1000000u; wait++) {
        if (!(ne2k_read(NE2K_CR) & NE2K_CR_TXP))
            break;
    }
    if (wait == 1000000u)
        return 0;

    /* copy the frame into the TX buffer (zero padded) */
    ne2k_write(NE2K_RBCR0, (u8)(total & 0xFF));
    ne2k_write(NE2K_RBCR1, (u8)(total >> 8));
    ne2k_write(NE2K_RSAR0, 0);
    ne2k_write(NE2K_RSAR1, NE2K_TX_START);
    ne2k_write(NE2K_CR, NE2K_CR_START | NE2K_CR_RD1 | NE2K_CR_PAGE0);

    for (i = 0; i < total; i += 2) {
        u16 lo = (i < length) ? p[i] : 0;
        u16 hi = ((u16)(i + 1) < length) ? p[i + 1] : 0;
        ne2k_outw((u16)(ne2k_io_base + NE2K_DATA), (u16)(lo | (hi << 8)));
    }
    if (!ne2k_dma_wait())
        return 0;

    ne2k_write(NE2K_TPSR, NE2K_TX_START);
    ne2k_write(NE2K_TBCR0, (u8)(total & 0xFF));
    ne2k_write(NE2K_TBCR1, (u8)(total >> 8));
    ne2k_write(NE2K_CR, NE2K_CR_START | NE2K_CR_RD2 | NE2K_CR_TXP);

    return 1;                             /* 1 = queued */
}

/* Returns frame length (no FCS), or 0 if nothing is waiting. */
int ne2k_receive(void *buffer, u16 capacity)
{
    u8 *out = (u8 *)buffer;
    u8 isr, curr, bnry, page, next, hdr[4];
    u16 count, len;
    u32 addr, end;

    if (!ne2k_ready || !buffer)
        return 0;

    isr = ne2k_read(NE2K_ISR);
    if (isr & NE2K_ISR_OVW) {
        ne2k_overflow();
        return 0;
    }
    if (isr)
        ne2k_write(NE2K_ISR, isr);        /* clear sticky bits */

    curr = ne2k_read_curr();
    bnry = ne2k_read(NE2K_BNRY);
    page = (u8)(bnry + 1);
    if (page >= NE2K_RX_STOP)
        page = NE2K_RX_START;
    if (page == curr)
        return 0;                         /* ring empty */

    addr = (u32)page << 8;
    if (!ne2k_dma_read((u16)addr, hdr, NE2K_HEADER_SIZE))
        return 0;

    next  = hdr[1];
    count = (u16)(hdr[2] | (hdr[3] << 8)); /* includes the 4-byte header */

    if (!(hdr[0] & 0x01) ||
        next < NE2K_RX_START || next >= NE2K_RX_STOP ||
        count < NE2K_MIN_FRAME + NE2K_HEADER_SIZE ||
        count > NE2K_MAX_FRAME + NE2K_HEADER_SIZE) {
        /* corrupt header: resync to the newest packet */
        bnry = (u8)(curr - 1);
        if (bnry < NE2K_RX_START)
            bnry = NE2K_RX_STOP - 1;
        ne2k_write(NE2K_BNRY, bnry);
        return 0;
    }

    len = (u16)(count - NE2K_HEADER_SIZE);

    if (len <= capacity) {
        addr += NE2K_HEADER_SIZE;
        end = (u32)NE2K_RX_STOP << 8;

        if (addr + len > end) {            /* wraps around the ring */
            u16 first = (u16)(end - addr);
            ne2k_dma_read((u16)addr, out, first);
            ne2k_dma_read((u16)((u32)NE2K_RX_START << 8),
                          out + first, (u16)(len - first));
        } else {
            ne2k_dma_read((u16)addr, out, len);
        }
    } else {
        len = 0;                           /* too big for the caller: drop */
    }

    bnry = (u8)(next - 1);
    if (bnry < NE2K_RX_START)
        bnry = NE2K_RX_STOP - 1;
    ne2k_write(NE2K_BNRY, bnry);

    return len;
}
