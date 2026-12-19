#include "ahci.h"

/* ---- port and PCI access (self-contained so this file needs nothing else) ---- */

static inline void outl(uint16_t p, uint32_t v)
{
    __asm__ volatile ("outl %0, %1" : : "a"(v), "Nd"(p));
}

static inline uint32_t inl(uint16_t p)
{
    uint32_t v;
    __asm__ volatile ("inl %1, %0" : "=a"(v) : "Nd"(p));
    return v;
}

static inline uint8_t inb(uint16_t p)
{
    uint8_t v;
    __asm__ volatile ("inb %1, %0" : "=a"(v) : "Nd"(p));
    return v;
}

static inline void outb(uint16_t p, uint8_t v)
{
    __asm__ volatile ("outb %0, %1" : : "a"(v), "Nd"(p));
}

/* Waits at least `us` microseconds with PIT channel 2 in one-shot mode (1,193,182 Hz),
   the classic PC delay. It leaves the system timer (channel 0) alone and keeps the
   speaker off. If the counter never finishes, falls back to port reads (about a
   microsecond or more each). */
static void delay_us(uint32_t us)
{
    uint8_t gate = inb(0x61);

    while (us) {
        uint32_t chunk = (us > 50000u) ? 50000u : us;            /* 50 ms is under the 16-bit limit */
        uint32_t ticks = (chunk * 1193u + 999u) / 1000u + 1u;    /* rounded up */
        uint32_t guard = 0;

        outb(0x61, (uint8_t)((gate & 0xFC) | 0x01));             /* gate on, speaker off */
        outb(0x43, 0xB0);                                        /* channel 2, 16-bit, mode 0 */
        outb(0x42, (uint8_t)(ticks & 0xFF));
        outb(0x42, (uint8_t)(ticks >> 8));

        while (!(inb(0x61) & 0x20)) {                            /* OUT2 rises at the end of the count */
            if (++guard > 5000000u) {
                for (uint32_t i = 0; i < chunk * 2u; i++)
                    (void)inb(0x61);
                break;
            }
        }
        us -= chunk;
    }
    outb(0x61, gate);
}

static void delay_ms(uint32_t ms)
{
    while (ms--)
        delay_us(1000);
}

static uint32_t pci_read(int bus, int dev, int fn, int off)
{
    outl(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
                ((uint32_t)fn << 8) | ((uint32_t)off & 0xFC));
    return inl(0xCFC);
}

static void pci_write(int bus, int dev, int fn, int off, uint32_t v)
{
    outl(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) |
                ((uint32_t)fn << 8) | ((uint32_t)off & 0xFC));
    outl(0xCFC, v);
}

/* ---- AHCI registers ---- */

typedef volatile uint32_t vu32;

#define HBA_CAP   0x00
#define HBA_GHC   0x04
#define HBA_PI    0x0C
#define HBA_VS    0x10
#define HBA_CAP2  0x24
#define HBA_BOHC  0x28
#define CAP2_BOH  (1u << 0)
#define BOHC_BOS  (1u << 0)      /* BIOS owns the controller */
#define BOHC_OOS  (1u << 1)      /* OS owns the controller */
#define BOHC_BB   (1u << 4)      /* BIOS busy */
#define GHC_IE    (1u << 1)
#define GHC_AE    (1u << 31)

#define PORT_CLB  0x00
#define PORT_CLBU 0x04
#define PORT_FB   0x08
#define PORT_FBU  0x0C
#define PORT_IS   0x10
#define PORT_IE   0x14
#define PORT_CMD  0x18
#define PORT_TFD  0x20
#define PORT_SIG  0x24
#define PORT_SSTS 0x28
#define PORT_SCTL 0x2C
#define PORT_SERR 0x30
#define PORT_CI   0x38

#define CMD_ST    (1u << 0)
#define CMD_FRE   (1u << 4)
#define CMD_FR    (1u << 14)
#define CMD_CR    (1u << 15)
#define CMD_ATAPI (1u << 24)

#define TFD_ERR   (1u << 0)
#define TFD_DRQ   (1u << 3)
#define TFD_BSY   (1u << 7)
#define TFD_DF    (1u << 5)

#define IS_TFES   (1u << 30)

#define SIG_SATA  0x00000101u

enum { OP_READ, OP_WRITE, OP_FLUSH, OP_IDENT };

#define SPIN 3000000          /* polling limit: seconds on real hardware, instant in an emulator */
#define MAX_SECTORS 128       /* per command: 64 KiB, one PRD entry */

static uint8_t  clb_mem[1024] __attribute__((aligned(1024)));   /* command list: 32 slots x 32 bytes */
static uint8_t  fis_mem[256]  __attribute__((aligned(256)));    /* received FIS area */
static uint8_t  ctbl_mem[256] __attribute__((aligned(128)));    /* command table: CFIS + 1 PRD entry */
static uint16_t ident[256]    __attribute__((aligned(4)));
static uint8_t  bounce[MAX_SECTORS * 512] __attribute__((aligned(4)));   /* for unaligned caller buffers */

static uint32_t abar;                  /* HBA registers (physical == virtual) */
static int      port_no = -1;
static int      atapi_port_no = -1;
static int      port_is_atapi;
static uint32_t total_sectors;
static int      lba48;                 /* 1 = use the 48-bit (EXT) commands */
static uint32_t ctl_id, ctl_cls;       /* PCI vendor/device and class/revision dwords */
static int      ctl_bus, ctl_dev, ctl_fn;
static const char *handoff = "not needed";
static const char *linknote = "not needed";
static char     model[41];
static const char *err = "";
static uint32_t write_floor = 0xFFFFFFFFu;     /* no writes until ahci_write_from() */

#define HBA(off)  (*(vu32 *)(abar + (off)))
#define PORT(off) (*(vu32 *)(abar + 0x100 + (uint32_t)port_no * 0x80 + (off)))

const char *ahci_error(void)   { return err; }
const char *ahci_model(void)   { return model; }
uint32_t    ahci_sectors(void) { return total_sectors; }
void        ahci_write_from(uint32_t lba) { write_floor = lba; }

static void zero(void *p, uint32_t n)
{
    uint8_t *b = (uint8_t *)p;
    while (n--)
        *b++ = 0;
}

static int wait_clear(uint32_t off, uint32_t mask)
{
    for (int i = 0; i < SPIN; i++)
        if (!(PORT(off) & mask))
            return 1;
    return 0;
}

/* ---- port start / stop ---- */

static int port_stop(void)
{
    uint32_t c = PORT(PORT_CMD);

    if (c & (CMD_ST | CMD_CR | CMD_FRE | CMD_FR)) {
        PORT(PORT_CMD) = c & ~CMD_ST;
        if (!wait_clear(PORT_CMD, CMD_CR)) {
            err = "ahci: port will not stop (CR stuck)";
            return 0;
        }
        PORT(PORT_CMD) &= ~CMD_FRE;
        if (!wait_clear(PORT_CMD, CMD_FR)) {
            err = "ahci: port will not stop (FR stuck)";
            return 0;
        }
    }
    return 1;
}

static int port_start(void)
{
    uint32_t a;

    a = (uint32_t)clb_mem;
    PORT(PORT_CLB)  = a;
    PORT(PORT_CLBU) = 0;
    a = (uint32_t)fis_mem;
    PORT(PORT_FB)   = a;
    PORT(PORT_FBU)  = 0;

    PORT(PORT_SERR) = 0xFFFFFFFFu;
    PORT(PORT_IS)   = 0xFFFFFFFFu;
    PORT(PORT_IE)   = 0;                       /* polling only, no interrupts */

    if (!wait_clear(PORT_TFD, TFD_BSY | TFD_DRQ)) {
        err = "ahci: drive stays busy";
        return 0;
    }
    if (port_is_atapi) PORT(PORT_CMD) |= CMD_ATAPI;
    else PORT(PORT_CMD) &= ~CMD_ATAPI;
    PORT(PORT_CMD) |= CMD_FRE;
    PORT(PORT_CMD) |= CMD_ST;
    return 1;
}

static int port_recover(void)
{
    return port_stop() && port_start();
}

/* ---- one command, slot 0 ---- */

static uint8_t opcode(int op)
{
    switch (op) {
    case OP_READ:  return lba48 ? 0x25 : 0xC8;      /* READ DMA (EXT)  */
    case OP_WRITE: return lba48 ? 0x35 : 0xCA;      /* WRITE DMA (EXT) */
    case OP_FLUSH: return lba48 ? 0xEA : 0xE7;      /* FLUSH CACHE (EXT) */
    default:       return 0xEC;                     /* IDENTIFY */
    }
}

static int run(int op, uint32_t lba, uint32_t count, void *buf)
{
    int write = (op == OP_WRITE);
    uint8_t cmd = opcode(op);
    uint32_t *hdr = (uint32_t *)clb_mem;
    uint8_t  *f = ctbl_mem;
    uint32_t *prd = (uint32_t *)(ctbl_mem + 0x80);
    uint32_t bytes = count * 512u;
    int has_data = (op != OP_FLUSH);

    if (!wait_clear(PORT_TFD, TFD_BSY | TFD_DRQ)) {
        err = "ahci: drive busy";
        port_recover();
        return -1;
    }

    zero(ctbl_mem, sizeof(ctbl_mem));
    zero(clb_mem, 32);

    hdr[0] = 5u | (write ? (1u << 6) : 0u) | ((has_data ? 1u : 0u) << 16);
    hdr[1] = 0;
    hdr[2] = (uint32_t)ctbl_mem;
    hdr[3] = 0;

    f[0]  = 0x27;                      /* host to device register FIS */
    f[1]  = 0x80;                      /* command */
    f[2]  = cmd;
    f[7]  = (uint8_t)(0x40 | (lba48 ? 0 : ((lba >> 24) & 0x0F)));   /* LBA mode */
    f[4]  = (uint8_t)(lba);
    f[5]  = (uint8_t)(lba >> 8);
    f[6]  = (uint8_t)(lba >> 16);
    f[8]  = lba48 ? (uint8_t)(lba >> 24) : 0;      /* LBA 32..47 stay zero */
    f[12] = (uint8_t)count;
    f[13] = (uint8_t)(count >> 8);

    if (has_data) {
        if ((uint32_t)buf & 1u) {              /* AHCI needs a word-aligned buffer */
            err = "ahci: internal error, unaligned DMA buffer";
            return -1;
        }
        prd[0] = (uint32_t)buf;
        prd[1] = 0;
        prd[2] = 0;
        prd[3] = (bytes - 1u) & 0x3FFFFFu;
    }

    __asm__ volatile ("" : : : "memory");

    PORT(PORT_IS)   = 0xFFFFFFFFu;
    PORT(PORT_SERR) = 0xFFFFFFFFu;
    PORT(PORT_CI)   = 1;

    for (int i = 0; i < SPIN * 4; i++) {
        if (!(PORT(PORT_CI) & 1))
            break;
        if (PORT(PORT_IS) & IS_TFES) {
            err = "ahci: drive reported an error";
            port_recover();
            return -1;
        }
        if (i == SPIN * 4 - 1) {
            err = "ahci: command timed out";
            port_recover();
            return -1;
        }
    }

    if (PORT(PORT_TFD) & (TFD_ERR | TFD_DF)) {
        err = "ahci: drive reported an error";
        port_recover();
        return -1;
    }
    return 0;
}

/* ---- controller discovery ---- */

static int find_controller(void)
{
    for (int bus = 0; bus < 256; bus++) {
        for (int dev = 0; dev < 32; dev++) {
            for (int fn = 0; fn < 8; fn++) {
                uint32_t id = pci_read(bus, dev, fn, 0x00);
                uint32_t cls, hdr;

                if ((id & 0xFFFF) == 0xFFFF) {
                    if (fn == 0)
                        break;              /* nothing in this slot */
                    continue;
                }

                cls = pci_read(bus, dev, fn, 0x08);
                if ((cls >> 24) == 0x01 && ((cls >> 16) & 0xFF) == 0x06 &&
                    ((cls >> 8) & 0xFF) == 0x01) {
                    uint32_t bar = pci_read(bus, dev, fn, 0x24);
                    uint32_t cmd = pci_read(bus, dev, fn, 0x04) & 0xFFFFu;

                    ctl_id = id;
                    ctl_cls = cls;
                    ctl_bus = bus; ctl_dev = dev; ctl_fn = fn;

                    if (bar & 1) {
                        err = "ahci: BAR5 is an I/O port range, not memory";
                        return 0;
                    }
                    if (((bar >> 1) & 3) == 2 && pci_read(bus, dev, fn, 0x28) != 0) {
                        err = "ahci: BAR5 is above 4 GiB (this kernel is 32-bit)";
                        return 0;
                    }
                    if (((bar >> 1) & 3) == 1) {            /* "below 1 MiB" type: not valid here */
                        err = "ahci: BAR5 has an unsupported type";
                        return 0;
                    }
                    if ((bar & 0xFFFFFFF0u) == 0) {
                        err = "ahci: BAR5 not assigned by the BIOS";
                        return 0;
                    }
                    abar = bar & 0xFFFFFFF0u;       /* memory BAR: low 4 bits are flags */

                    /* memory space + bus master; write only the command half
                       (the status half is write-1-to-clear) */
                    pci_write(bus, dev, fn, 0x04, cmd | 0x6u);

                    /* sanity check: the version register must read back as something real */
                    {
                        uint32_t vs = HBA(HBA_VS);

                        if (vs == 0 || vs == 0xFFFFFFFFu) {
                            err = "ahci: controller registers do not respond";
                            return 0;
                        }
                    }
                    return 1;
                }

                if (fn == 0) {
                    hdr = pci_read(bus, dev, 0, 0x0C);
                    if (!((hdr >> 16) & 0x80))
                        break;              /* single-function device */
                }
            }
        }
    }
    err = "ahci: no AHCI controller found";
    return 0;
}

/* AHCI 1.2 BIOS/OS handoff: only needed when CAP2.BOH is set.
   Returns 0 only in strict builds (-DAHCI_STRICT_HANDOFF) when the BIOS does not let go. */
static int bios_handoff(void)
{
    int released, busy;

    if (HBA(HBA_VS) < 0x00010200u || !(HBA(HBA_CAP2) & CAP2_BOH))
        return 1;                               /* nothing to negotiate */

    if (!(HBA(HBA_BOHC) & BOHC_BOS)) {
        handoff = "BIOS did not own it";
        HBA(HBA_BOHC) |= BOHC_OOS;
        return 1;
    }

    HBA(HBA_BOHC) |= BOHC_OOS;
    for (int ms = 0; ms < 2000 && (HBA(HBA_BOHC) & BOHC_BOS); ms++)
        delay_ms(1);
    for (int ms = 0; ms < 2000 && (HBA(HBA_BOHC) & BOHC_BB); ms++)   /* BIOS finishing a command */
        delay_ms(1);

    released = !(HBA(HBA_BOHC) & BOHC_BOS);
    busy     = (HBA(HBA_BOHC) & BOHC_BB) != 0;

    if (released && !busy)
        handoff = "taken over from the BIOS";
    else if (busy)
        handoff = "BIOS still busy after 4 s";
    else
        handoff = "BIOS never released it";

#ifdef AHCI_STRICT_HANDOFF
    if (!released || busy) {
        err = "ahci: the BIOS did not hand over the controller";
        return 0;
    }
#endif
    return 1;
}

static void read_identify(void)
{
    int i;
    uint64_t n;

    lba48 = ((ident[83] >> 14) == 1) && (ident[83] & (1u << 10));
#ifdef AHCI_FORCE_LBA28            /* test hook: exercise the 28-bit path on a modern disk */
    lba48 = 0;
#endif
    if (lba48) {
        n = ident[100] | ((uint32_t)ident[101] << 16);
        n |= ((uint64_t)ident[102] << 32) | ((uint64_t)ident[103] << 48);
    } else {
        n = ident[60] | ((uint32_t)ident[61] << 16);
    }
    total_sectors = (n > 0xFFFFFFFFull) ? 0xFFFFFFFFu : (uint32_t)n;

    for (i = 0; i < 20; i++) {
        model[i * 2]     = (char)(ident[27 + i] >> 8);
        model[i * 2 + 1] = (char)(ident[27 + i] & 0xFF);
    }
    model[40] = 0;
    for (i = 39; i >= 0 && model[i] == ' '; i--)
        model[i] = 0;
}

/* SATA link reset (COMRESET). Used only when the link is up but the BIOS left no
   usable device signature behind. The port must be stopped. FIS receive is turned on
   first, because the drive's signature arrives as a FIS after the reset. */
static int comreset(void)
{
    uint32_t sctl = PORT(PORT_SCTL);

    PORT(PORT_FB)   = (uint32_t)fis_mem;
    PORT(PORT_FBU)  = 0;
    PORT(PORT_CMD) |= CMD_FRE;

    PORT(PORT_SCTL) = (sctl & ~0xFu) | 1u;          /* DET = 1: start the reset */
    delay_us(2000);                                 /* the spec asks for at least 1 ms */
    PORT(PORT_SCTL) = sctl & ~0xFu;                 /* DET = 0: release */

    for (int i = 0; i < SPIN; i++)
        if ((PORT(PORT_SSTS) & 0xF) == 3)
            break;
    if ((PORT(PORT_SSTS) & 0xF) != 3)
        return 0;

    PORT(PORT_SERR) = 0xFFFFFFFFu;
    if (!wait_clear(PORT_TFD, TFD_BSY | TFD_DRQ))
        return 0;
    return 1;
}

uint32_t ahci_ports(void)
{
    return abar ? HBA(HBA_PI) : 0;
}

int ahci_port_info(int n, uint32_t *ssts, uint32_t *sig)
{
    int save = port_no;

    if (!abar || n < 0 || n > 31 || !(HBA(HBA_PI) & (1u << n)))
        return 0;
    port_no = n;
    *ssts = PORT(PORT_SSTS);
    *sig  = PORT(PORT_SIG);
    port_no = save;
    return 1;
}

int ahci_init(void)
{
    uint32_t pi;
    int n;
    int selected_disk = -1;
#ifdef AHCI_TEST_DELAY
    delay_us(3000000);                  /* test hook: measure the delay from outside */
#endif

    err = "";
    port_no = -1;
    atapi_port_no = -1;
    port_is_atapi = 0;
    total_sectors = 0;
    model[0] = 0;
    handoff = "not needed";
    linknote = "not needed";

    if (!find_controller())
        return 0;

    if (!bios_handoff())
        return 0;
    HBA(HBA_GHC) = (HBA(HBA_GHC) | GHC_AE) & ~GHC_IE;     /* AHCI mode, no interrupts */
    pi = HBA(HBA_PI);

    for (n = 0; n < 32; n++) {
        uint32_t ssts;

        if (!(pi & (1u << n)))
            continue;
        port_no = n;
        ssts = PORT(PORT_SSTS);
        if ((ssts & 0xF) != 3)                  /* no device / no link */
            continue;
        if (((ssts >> 8) & 0xF) != 1) {         /* asleep: ask the link to wake up */
            PORT(PORT_CMD) = (PORT(PORT_CMD) & 0x0FFFFFFFu) | (1u << 28);
            for (int i = 0; i < SPIN && ((PORT(PORT_SSTS) >> 8) & 0xF) != 1; i++)
                ;
            if (((PORT(PORT_SSTS) >> 8) & 0xF) != 1)
                continue;
        }
#ifdef AHCI_FORCE_COMRESET                      /* test hook: always exercise the link reset */
        if (port_stop() && comreset())
            linknote = "link reset performed";
#else
        if ((PORT(PORT_SIG) & 0xFFFFu) != 0x0101u) {   /* no usable signature: reset the link */
            if (port_stop() && comreset())
                linknote = "link reset performed (signature was missing)";
            else
                linknote = "link reset FAILED";
        }
#endif
        if (PORT(PORT_SIG) == 0xEB140101u) {
            if (atapi_port_no < 0) atapi_port_no = n;
            continue;
        }
        if (PORT(PORT_SIG) != SIG_SATA)
            continue;

        if (!port_stop() || !port_start()) {
            port_no = -1;
            return 0;
        }
        if (run(OP_IDENT, 0, 1, ident) != 0) {
            port_no = -1;
            return 0;
        }
        read_identify();
        selected_disk = n;
    }

    if (selected_disk >= 0) {
        port_no = selected_disk;
        port_is_atapi = 0;
        return 1;
    }

    port_no = -1;
    err = "ahci: no SATA hard disk on the controller";
    return 0;
}

/* ---- ATAPI packet commands: no-data SCSI commands ---- */

static int atapi_packet_nodata(const uint8_t *cdb)
{
    int disk_port = port_no, rc = -1;
    uint32_t *hdr;
    uint8_t *fis;
    int j;

    if (atapi_port_no < 0) { err = "ahci: no ATAPI optical drive found"; return -1; }
    if (disk_port < 0) { err = "ahci: SATA disk port is not initialized"; return -1; }
    if (!port_stop()) return -1;

    port_no = atapi_port_no;
    port_is_atapi = 1;
    if (!port_start()) goto restore_disk;
    if (!wait_clear(PORT_TFD, TFD_BSY | TFD_DRQ)) {
        err = "ahci: ATAPI device busy";
        goto stop_atapi;
    }

    zero(ctbl_mem, sizeof(ctbl_mem));
    zero(clb_mem, 32);
    hdr = (uint32_t *)clb_mem;
    fis = ctbl_mem;
    hdr[0] = 5u | (1u << 5); /* CFL=5, ATAPI command; no data phase */
    hdr[1] = 0;
    hdr[2] = (uint32_t)ctbl_mem;
    hdr[3] = 0;
    fis[0] = 0x27;
    fis[1] = 0x80;
    fis[2] = 0xA0; /* ATA PACKET */
    fis[3] = 0;
    for (j = 0; j < 12; j++) ctbl_mem[0x40 + j] = cdb[j];

    __asm__ volatile ("" : : : "memory");
    PORT(PORT_IS) = 0xFFFFFFFFu;
    PORT(PORT_SERR) = 0xFFFFFFFFu;
    PORT(PORT_CI) = 1;
    for (int i = 0; i < SPIN * 4; i++) {
        if (!(PORT(PORT_CI) & 1u)) break;
        if (PORT(PORT_IS) & IS_TFES) {
            err = "ahci: ATAPI command failed (task-file error)";
            goto stop_atapi;
        }
        if (i == SPIN * 4 - 1) {
            err = "ahci: ATAPI command timed out";
            goto stop_atapi;
        }
    }
    if (PORT(PORT_TFD) & (TFD_ERR | TFD_DF)) {
        err = "ahci: ATAPI device reported an error";
        goto stop_atapi;
    }
    rc = 0;

stop_atapi:
    if (!port_stop()) rc = -1;
restore_disk:
    port_no = disk_port;
    port_is_atapi = 0;
    if (!port_start()) {
        err = "ahci: could not restore SATA disk port after ATAPI command";
        port_no = -1;
        return -1;
    }
    return rc;
}

int ahci_atapi_present(void) { return atapi_port_no >= 0; }
int ahci_atapi_test_unit_ready(void)
{
    uint8_t cdb[12] = { 0 };
    return atapi_packet_nodata(cdb);
}
int ahci_atapi_eject(void)
{
    uint8_t cdb[12] = { 0 };
    cdb[0] = 0x1B; cdb[4] = 0x02;
    return atapi_packet_nodata(cdb);
}
int ahci_atapi_load(void)
{
    uint8_t cdb[12] = { 0 };
    cdb[0] = 0x1B; cdb[4] = 0x03;
    return atapi_packet_nodata(cdb);
}

/* ---- sector access ---- */

#ifdef AHCI_ALWAYS_BOUNCE
#define NEEDS_BOUNCE(p) 1
#else
#define NEEDS_BOUNCE(p) (((uint32_t)(p) & 3u) != 0)
#endif

static void copy(void *d, const void *s, uint32_t n)
{
    uint8_t *dd = (uint8_t *)d;
    const uint8_t *ss = (const uint8_t *)s;

    while (n--)
        *dd++ = *ss++;
}

int ahci_read(uint32_t lba, uint32_t count, void *buf)
{
    uint8_t *p = (uint8_t *)buf;

    if (port_no < 0) { err = "ahci: not initialised"; return -1; }
    if (lba >= total_sectors || count > total_sectors - lba) {
        err = "ahci: read past end of disk";
        return -1;
    }
    while (count) {
        uint32_t n = (count > MAX_SECTORS) ? MAX_SECTORS : count;

        if (NEEDS_BOUNCE(p)) {
            if (run(OP_READ, lba, n, bounce) != 0)
                return -1;
            copy(p, bounce, n * 512u);
        } else if (run(OP_READ, lba, n, p) != 0) {
            return -1;
        }
        lba += n;
        count -= n;
        p += n * 512u;
    }
    return 0;
}

int ahci_write(uint32_t lba, uint32_t count, const void *buf)
{
    const uint8_t *p = (const uint8_t *)buf;

    if (port_no < 0) { err = "ahci: not initialised"; return -1; }
    if (lba < write_floor) {
        err = "ahci: write refused (below the write floor, see ahci_write_from)";
        return -1;
    }
    if (lba >= total_sectors || count > total_sectors - lba) {
        err = "ahci: write past end of disk";
        return -1;
    }
    while (count) {
        uint32_t n = (count > MAX_SECTORS) ? MAX_SECTORS : count;

        if (NEEDS_BOUNCE(p)) {
            copy(bounce, p, n * 512u);
            if (run(OP_WRITE, lba, n, bounce) != 0)
                return -1;
        } else if (run(OP_WRITE, lba, n, (void *)p) != 0) {
            return -1;
        }
        lba += n;
        count -= n;
        p += n * 512u;
    }
    return 0;
}

int ahci_flush(void)
{
    if (port_no < 0) { err = "ahci: not initialised"; return -1; }
    return run(OP_FLUSH, 0, 0, 0);
}

/* ---- diagnostics: one line per piece of information, through any print function ---- */

static char *cat(char *d, const char *s)
{
    while (*s)
        *d++ = *s++;
    *d = 0;
    return d;
}

static char *cat_hex(char *d, uint32_t v, int digits)
{
    for (int i = (digits - 1) * 4; i >= 0; i -= 4)
        *d++ = "0123456789ABCDEF"[(v >> i) & 15];
    *d = 0;
    return d;
}

static char *cat_dec(char *d, uint32_t n)
{
    char t[11];
    int i = 0;

    if (!n)
        t[i++] = '0';
    while (n) { t[i++] = (char)('0' + n % 10); n /= 10; }
    while (i)
        *d++ = t[--i];
    *d = 0;
    return d;
}

int ahci_describe(void (*print)(const char *))
{
    char line[120], *e;

    if (!abar) {
        print(err[0] ? err : "ahci: no controller");
        return 0;
    }

    e = cat(line, "AHCI controller ");
    e = cat_hex(e, ctl_id & 0xFFFF, 4);
    e = cat(e, ":");
    e = cat_hex(e, ctl_id >> 16, 4);
    e = cat(e, " rev ");
    e = cat_hex(e, ctl_cls & 0xFF, 2);
    e = cat(e, " at ");
    e = cat_hex(e, (uint32_t)ctl_bus, 2);
    e = cat(e, ":");
    e = cat_hex(e, (uint32_t)ctl_dev, 2);
    e = cat(e, ".");
    e = cat_dec(e, (uint32_t)ctl_fn);
    e = cat(e, ", registers at 0x");
    e = cat_hex(e, abar, 8);
    cat(e, "");
    print(line);

    e = cat(line, "  CAP   0x");
    cat_hex(e, HBA(HBA_CAP), 8);
    print(line);

    e = cat(line, "  GHC   0x");
    cat_hex(e, HBA(HBA_GHC), 8);
    print(line);

    e = cat(line, "  PI    0x");
    cat_hex(e, HBA(HBA_PI), 8);
    print(line);

    e = cat(line, "  VS    0x");
    cat_hex(e, HBA(HBA_VS), 8);
    print(line);

    e = cat(line, "  CAP2  0x");
    cat_hex(e, HBA(HBA_CAP2), 8);
    print(line);

    e = cat(line, "  handoff: ");
    cat(e, handoff);
    print(line);

    e = cat(line, "  link reset: ");
    cat(e, linknote);
    print(line);

    for (int n = 0; n < 32; n++) {
        uint32_t ssts, sig;
        const char *kind;

        if (!ahci_port_info(n, &ssts, &sig))
            continue;

        if ((ssts & 0xF) != 3)
            kind = "no device";
        else if (sig == SIG_SATA)
            kind = "SATA disk";
        else if (sig == 0xEB140101u)
            kind = "ATAPI (optical drive)";
        else
            kind = "device of unknown type";

        e = cat(line, "  port ");
        e = cat_dec(e, (uint32_t)n);
        e = cat(e, ": ");
        e = cat(e, kind);
        e = cat(e, "  (SStatus 0x");
        e = cat_hex(e, ssts, 3);
        e = cat(e, ", signature 0x");
        e = cat_hex(e, sig, 8);
        e = cat(e, ")");
        if (n == port_no)
            e = cat(e, "  <- in use");
        print(line);
    }

    if (port_no >= 0) {
        e = cat(line, "  disk: ");
        e = cat(e, model);
        e = cat(e, ", ");
        e = cat_dec(e, total_sectors);
        e = cat(e, " sectors, ");
        e = cat(e, lba48 ? "LBA48" : "LBA28");
        print(line);
        return 1;
    }

    print(err[0] ? err : "ahci: no disk selected");
    return 0;
}