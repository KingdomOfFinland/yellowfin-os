/*
 * YellowfinOS - Intel GM45 (GMA 4500MHD) graphics: probe + read-only dump.
 *
 * Step 1 of the GM45 driver. NO register writes in this file.
 * Goal: learn what the BIOS programmed (native panel timings, panel fitter,
 * where the plane scans out from) before touching anything.
 */

#include <stdint.h>
#include "gm45.h"
#include "plane.h"
#include "pci.h"
#include "klog.h"

#define GM45_MMIO_SIZE   0x80000u        /* 512 KB register window */

/* Per-pipe registers: pipe A = 0, pipe B = 1 */
#define PIPE_TIMING(p)   (0x60000u + (p) * 0x1000u)
#define   T_HTOTAL   0x00u
#define   T_HBLANK   0x04u
#define   T_HSYNC    0x08u
#define   T_VTOTAL   0x0Cu
#define   T_VBLANK   0x10u
#define   T_VSYNC    0x14u
#define   T_PIPESRC  0x1Cu
#define PIPE_CONF(p)     (0x70008u + (p) * 0x1000u)
#define DPLL(p)          (0x6014u + (p) * 4u)
#define FP0(p)           (0x6040u + (p) * 8u)
#define FP1(p)           (0x6044u + (p) * 8u)

#define LVDS_REG         0x61180u
#define PFIT_CONTROL     0x61230u
#define PFIT_PGM_RATIOS  0x61234u
#define PP_STATUS        0x61200u
#define PP_CONTROL       0x61204u
#define BLC_PWM_CTL2     0x61250u
#define BLC_PWM_CTL      0x61254u
#define VGACNTRL         0x71400u

#define GM45_REFCLK_KHZ  96000u

static uintptr_t        g_mmio;
static struct pci_device g_dev;
static uint32_t         g_gmadr;
static uint32_t         g_vbe_lfb;
static uint32_t         g_vbe_pitch, g_vbe_w, g_vbe_h;
static int              g_native_active;

static const struct pci_device_id gm45_ids[] = {
    { 0x8086u, 0x2A42u, PCI_ANY_CLASS, PCI_ANY_SUBCLASS },
};

uintptr_t gm45_mmio_base(void) { return g_mmio; }

uint32_t gm45_read(uint32_t off)
{
    if (!g_mmio || off >= GM45_MMIO_SIZE || (off & 3u))
        return 0xFFFFFFFFu;
    return *(volatile const uint32_t *)(g_mmio + off);
}

/* VBE mode info block left by stage2 at 0x9000 */
static void log_vbe(void)
{
    g_vbe_lfb   = *(volatile const uint32_t *)(uintptr_t)0x9028;
    g_vbe_pitch = *(volatile const uint16_t *)(uintptr_t)0x9010;
    g_vbe_w     = *(volatile const uint16_t *)(uintptr_t)0x9012;
    g_vbe_h     = *(volatile const uint16_t *)(uintptr_t)0x9014;
    kinfo("gm45", "VBE lfb=%08x pitch=%u width=%u height=%u",
          g_vbe_lfb, g_vbe_pitch, g_vbe_w, g_vbe_h);
}

int gm45_probe(void)
{
    u32 bar0, bar2, bar4;
    u16 cmd;

    g_mmio = 0;
    g_native_active = 0;
    log_vbe();

    if (!pci_find_id(gm45_ids, 1, &g_dev, (u32 *)0)) {
        kwarn("gm45", "8086:2a42 not found");
        return -1;
    }

    cmd  = pci_read16(g_dev.bus, g_dev.slot, g_dev.function, 0x04);
    bar0 = pci_read_config(g_dev.bus, g_dev.slot, g_dev.function, 0x10);
    bar2 = pci_read_config(g_dev.bus, g_dev.slot, g_dev.function, 0x18);
    bar4 = pci_read_config(g_dev.bus, g_dev.slot, g_dev.function, 0x20);

    kinfo("gm45", "found %x:%x.%x id %04x:%04x rev %x class %02x%02x cmd %04x",
          g_dev.bus, g_dev.slot, g_dev.function,
          g_dev.vendor_id, g_dev.device_id,
          pci_read8(g_dev.bus, g_dev.slot, g_dev.function, 0x08),
          g_dev.class_code, g_dev.subclass, cmd);
    kinfo("gm45", "bar0(mmio)=%08x bar2(gmadr)=%08x bar4(io)=%08x", bar0, bar2, bar4);

    if (bar0 & 1u) {
        kerr("gm45", "bar0 is an I/O bar, unexpected");
        return -1;
    }
    if (((bar0 >> 1) & 3u) == 2u) {
        u32 hi = pci_read_config(g_dev.bus, g_dev.slot, g_dev.function, 0x14);
        if (hi) {
            kerr("gm45", "bar0 above 4 GiB (%08x), cannot map", hi);
            return -1;
        }
    }
    bar0 &= 0xFFFFFFF0u;
    if (!bar0) {
        kerr("gm45", "bar0 is zero (BIOS did not assign it)");
        return -1;
    }

    /* Strictly read-only stage: never touch the PCI command register. */
    if (!(cmd & 0x2u)) {
        kwarn("gm45", "PCI memory decoding is off, not touching it");
        return -1;
    }

    g_gmadr = bar2 & 0xFFFFFFF0u;
    g_mmio  = (uintptr_t)bar0;

    {
        uint32_t t = gm45_read(PIPE_CONF(0));
        if (t == 0xFFFFFFFFu) {
            kerr("gm45", "MMIO reads all-ones, mapping is wrong");
            g_mmio = 0;
            return -1;
        }
        kok("gm45", "mmio at %08x, PIPEACONF %08x", bar0, t);
    }
    return 0;
}

/* Rough dot clock estimate from DPLL/FP (gen4 formula, 96 MHz ref). 0 = unknown. */
static uint32_t est_dot_khz(uint32_t dpll, uint32_t fp, int is_lvds, uint32_t lvds)
{
    uint32_t m1 = (fp >> 8) & 0x3Fu;
    uint32_t m2 =  fp       & 0xFFu;
    uint32_t n  = (fp >> 16) & 0x3Fu;
    uint32_t p1bits = (dpll >> 16) & 0xFFu;
    uint32_t p1 = 0, p2, m, i;

    for (i = 0; i < 8; i++)
        if (p1bits & (1u << i)) { p1 = i + 1; break; }

    if (is_lvds)
        p2 = (((lvds >> 4) & 3u) == 3u) ? 7u : 14u;
    else
        p2 = (dpll & (1u << 24)) ? 5u : 10u;

    if (!p1)
        return 0;

    m = 5u * (m1 + 2u) + (m2 + 2u);
    return (GM45_REFCLK_KHZ * m) / ((n + 2u) * p1 * p2);
}

static void log_pipe(unsigned p)
{
    const char *nm = p ? "B" : "A";
    uint32_t tb    = PIPE_TIMING(p);
    uint32_t htot  = gm45_read(tb + T_HTOTAL);
    uint32_t hblk  = gm45_read(tb + T_HBLANK);
    uint32_t hsync = gm45_read(tb + T_HSYNC);
    uint32_t vtot  = gm45_read(tb + T_VTOTAL);
    uint32_t vblk  = gm45_read(tb + T_VBLANK);
    uint32_t vsync = gm45_read(tb + T_VSYNC);
    uint32_t src   = gm45_read(tb + T_PIPESRC);
    uint32_t conf  = gm45_read(PIPE_CONF(p));
    uint32_t dpll  = gm45_read(DPLL(p));
    uint32_t lvds  = gm45_read(LVDS_REG);

    uint32_t ha = (htot & 0xFFFFu) + 1u, ht = (htot >> 16) + 1u;
    uint32_t hs = (hsync & 0xFFFFu) + 1u, he = (hsync >> 16) + 1u;
    uint32_t va = (vtot & 0xFFFFu) + 1u, vt = (vtot >> 16) + 1u;
    uint32_t vs = (vsync & 0xFFFFu) + 1u, ve = (vsync >> 16) + 1u;

    kinfo("gm45", "pipe%s conf=%08x en=%u state=%u src=%ux%u dpll=%08x",
          nm, conf, (conf >> 31) & 1u, (conf >> 30) & 1u,
          (src >> 16) + 1u, (src & 0xFFFFu) + 1u, dpll);
    kinfo("gm45", "pipe%s raw htot=%08x hblk=%08x hsync=%08x", nm, htot, hblk, hsync);
    kinfo("gm45", "pipe%s raw vtot=%08x vblk=%08x vsync=%08x", nm, vtot, vblk, vsync);
    kinfo("gm45", "pipe%s H: active %u sync %u-%u total %u", nm, ha, hs, he, ht);
    kinfo("gm45", "pipe%s V: active %u sync %u-%u total %u", nm, va, vs, ve, vt);

    if (conf & 0x80000000u) {
        uint32_t fp   = gm45_read((dpll & (1u << 8)) ? FP1(p) : FP0(p));
        int is_lvds   = (lvds & 0x80000000u) && (((lvds >> 30) & 1u) == p);
        uint32_t khz  = est_dot_khz(dpll, fp, is_lvds, lvds);
        uint32_t per  = (ht * vt + 500u) / 1000u;

        kinfo("gm45", "pipe%s fp=%08x lvds_pipe=%u est dot %u kHz", nm, fp, is_lvds ? 1u : 0u, khz);
        if (khz && per) {
            uint32_t r100 = (khz * 100u) / per;
            kinfo("gm45", "pipe%s est refresh %u.%02u Hz", nm, r100 / 100u, r100 % 100u);
        }
    }
}

void gm45_dump(void)
{
    struct yf_plane_info pi;
    uint32_t lvds, pfit;

    if (!g_mmio) {
        kwarn("gm45", "dump: not probed");
        return;
    }

    log_pipe(0);
    log_pipe(1);

    if (yf_plane_read(g_mmio, 0, &pi) == 0) {
        yf_plane_log("planeA", &pi);
        if (g_vbe_lfb)
            kinfo("gm45", "vbe_lfb=%08x gmadr=%08x lfb-gmadr=%08x surfA=%08x linoffA=%08x",
                  g_vbe_lfb, g_gmadr, g_vbe_lfb - g_gmadr, pi.surface, pi.linear_offset);
    }
    if (yf_plane_read(g_mmio, 1, &pi) == 0)
        yf_plane_log("planeB", &pi);

    lvds = gm45_read(LVDS_REG);
    pfit = gm45_read(PFIT_CONTROL);
    kinfo("gm45", "lvds=%08x en=%u pipe=%s", lvds, (lvds >> 31) & 1u,
          ((lvds >> 30) & 1u) ? "B" : "A");
    kinfo("gm45", "pfit ctl=%08x en=%u ratios=%08x", pfit, (pfit >> 31) & 1u,
          gm45_read(PFIT_PGM_RATIOS));
    kinfo("gm45", "panel pp_status=%08x pp_control=%08x",
          gm45_read(PP_STATUS), gm45_read(PP_CONTROL));
    kinfo("gm45", "backlight blc_ctl=%08x blc_ctl2=%08x",
          gm45_read(BLC_PWM_CTL), gm45_read(BLC_PWM_CTL2));
    kinfo("gm45", "vgacntrl=%08x (bit31 = VGA disabled)", gm45_read(VGACNTRL));
    kinfo("gm45", "host bridge GGC=%04x BSM=%08x",
          (uint32_t)pci_read16(0, 0, 0, 0x52), pci_read_config(0, 0, 0, 0x5C));
}

void gm45_status(void)
{
    if (!g_mmio) {
        kwarn("gm45", "no GPU detection result available");
        return;
    }
    kinfo("gm45", "%04x:%04x bar0=%08x pipeA=%08x planeA=%08x lvds=%08x",
          g_dev.vendor_id, g_dev.device_id, (uint32_t)g_mmio,
          gm45_read(PIPE_CONF(0)), gm45_read(0x70180u), gm45_read(LVDS_REG));
}

/* ------------------------------------------------------------------
 * First GPU register WRITE: move plane B's scanout, then move it back.
 * Only DSPBSURF is ever written, and only through write_surf_b().
 * ------------------------------------------------------------------ */

#define DSPBCNTR     0x71180u
#define DSPBSURF     0x7119Cu
#define FLIP_OFFSET  0x400000u      /* new framebuffer: 4 MiB into the aperture */

#define DSPBSTRIDE   0x71188u
#define DSPBPOS      0x7118Cu
#define DSPBSIZE     0x71190u
#define PIPEBSRC     0x6101Cu

/* The ONLY place the driver writes a GPU register. Whitelisted offsets only. */
static int gpu_write(uint32_t off, uint32_t v)
{
    if (!g_mmio)
        return -1;
    switch (off) {
    case DSPBSURF:
    case DSPBSTRIDE:
    case DSPBSIZE:
    case DSPBPOS:
    case PIPEBSRC:
    case PFIT_CONTROL:
        *(volatile uint32_t *)(g_mmio + off) = v;
        return 0;
    default:
        kerr("gm45", "refusing write to %05x", off);
        return -1;
    }
}

static void write_surf_b(uint32_t v)
{
    gpu_write(DSPBSURF, v);
}

static uint64_t rdtsc64(void)
{
    uint32_t lo, hi;
    __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

int gm45_flip_test(void)
{
    volatile uint32_t *old_fb, *new_fb;
    uint32_t ctl, orig, bytes, words, pages, i, bad, x, row;
    uint64_t t0;

    if (!g_mmio || !g_gmadr || !g_vbe_lfb || !g_vbe_pitch || !g_vbe_h) {
        kwarn("flip", "probe first (no MMIO / VBE info)");
        return -1;
    }

    ctl  = gm45_read(DSPBCNTR);
    orig = gm45_read(DSPBSURF);
    bytes = g_vbe_pitch * g_vbe_h;
    words = bytes >> 2;
    pages = (bytes + 0xFFFu) >> 12;

    kinfo("flip", "planeB ctl=%08x surf=%08x fb bytes=%u new offset=%08x",
          ctl, orig, bytes, FLIP_OFFSET);

    if (!(ctl & 0x80000000u) || (ctl & (1u << 10))) {
        kerr("flip", "plane B is off or tiled, aborting");
        return -1;
    }
    if (g_vbe_lfb - g_gmadr != orig) {
        kerr("flip", "VBE lfb is not at plane B surface %08x, aborting", orig);
        return -1;
    }
    if (FLIP_OFFSET < orig + bytes) {
        kerr("flip", "new framebuffer would overlap the old one, aborting");
        return -1;
    }

    old_fb = (volatile uint32_t *)(uintptr_t)g_vbe_lfb;
    new_fb = (volatile uint32_t *)(uintptr_t)(g_gmadr + FLIP_OFFSET);

    /* 1. Is the whole new region really mapped, with no aliasing? */
    for (i = 0; i < pages; i++) {
        new_fb[i * 1024u]         = 0xA5000000u | i;
        new_fb[i * 1024u + 1023u] = ~(0xA5000000u | i);
    }
    bad = 0;
    for (i = 0; i < pages; i++) {
        if (new_fb[i * 1024u] != (0xA5000000u | i) ||
            new_fb[i * 1024u + 1023u] != ~(0xA5000000u | i))
            bad++;
    }
    if (bad) {
        kerr("flip", "%u of %u pages do not read back, region not mapped, aborting",
             bad, pages);
        return -1;
    }
    kok("flip", "%u pages read back clean", pages);

    /* 2. Copy the current screen, then mark the copy with a green bar. */
    kinfo("flip", "copying screen (can take a second or two)");
    for (i = 0; i < words; i++)
        new_fb[i] = old_fb[i];
    for (row = 0; row < 24 && row < g_vbe_h; row++)
        for (x = 0; x < g_vbe_w; x++)
            new_fb[row * (g_vbe_pitch >> 2) + x] = 0x0000FF00u;

    /* 3. Flip, hold, flip back. */
    kinfo("flip", "flipping to offset %08x for a few seconds", FLIP_OFFSET);
    write_surf_b(FLIP_OFFSET);
    kinfo("flip", "surf now %08x", gm45_read(DSPBSURF));
    t0 = rdtsc64();
    while (rdtsc64() - t0 < 7000000000ULL)
        ;
    write_surf_b(orig);

    if (gm45_read(DSPBSURF) == orig)
        kok("flip", "back at %08x", orig);
    else
        kerr("flip", "surf readback %08x, expected %08x", gm45_read(DSPBSURF), orig);
    return 0;
}

/* ------------------------------------------------------------------
 * Native-mode test: show a full 1366x768 (panel native) image with the
 * panel fitter OFF for a few seconds, then restore everything.
 * Needs the panel's active size from the pipe B timing registers.
 * ------------------------------------------------------------------ */

#define NATIVE_OFFSET 0x800000u      /* 8 MiB into the aperture */

int gm45_native_test(void)
{
    uint32_t ctl, o_surf, o_stride, o_size, o_pos, o_src, o_pfit;
    uint32_t w, h, stride, bytes, pages, i, bad, x, y, wold, wnew;
    volatile uint32_t *old_fb, *new_fb;
    uint64_t t0;

    if (!g_mmio || !g_gmadr || !g_vbe_lfb || !g_vbe_pitch || !g_vbe_h) {
        kwarn("native", "probe first (no MMIO / VBE info)");
        return -1;
    }

    ctl      = gm45_read(DSPBCNTR);
    o_surf   = gm45_read(DSPBSURF);
    o_stride = gm45_read(DSPBSTRIDE);
    o_size   = gm45_read(DSPBSIZE);
    o_pos    = gm45_read(DSPBPOS);
    o_src    = gm45_read(PIPEBSRC);
    o_pfit   = gm45_read(PFIT_CONTROL);

    w = (gm45_read(PIPE_TIMING(1) + T_HTOTAL) & 0xFFFFu) + 1u;
    h = (gm45_read(PIPE_TIMING(1) + T_VTOTAL) & 0xFFFFu) + 1u;
    stride = (w * 4u + 63u) & ~63u;
    bytes  = stride * h;
    pages  = (bytes + 0xFFFu) >> 12;

    kinfo("native", "panel active %ux%u stride %u bytes %u", w, h, stride, bytes);
    kinfo("native", "orig src=%08x stride=%u size=%08x pos=%08x pfit=%08x surf=%08x",
          o_src, o_stride, o_size, o_pos, o_pfit, o_surf);
    kinfo("native", "plane B ctl=%08x (format %x, pipe select %u, tiled %u)",
          ctl, (ctl >> 26) & 15u, (ctl >> 24) & 1u, (ctl >> 10) & 1u);
    kinfo("native", "new framebuffer at aperture 0x%08x..0x%08x",
          NATIVE_OFFSET, NATIVE_OFFSET + bytes);
    if (((ctl >> 26) & 15u) != 6u)
        kwarn("native", "plane B format is not BGRX8888, colours may look wrong");

    if (!(ctl & 0x80000000u) || (ctl & (1u << 10))) {
        kerr("native", "plane B is off or tiled, aborting");
        return -1;
    }
    if (g_vbe_lfb - g_gmadr != o_surf) {
        kerr("native", "VBE lfb is not at plane B surface, aborting");
        return -1;
    }
    if (w < 640 || w > 2048 || h < 480 || h > 1200) {
        kerr("native", "implausible panel size, aborting");
        return -1;
    }
    if (NATIVE_OFFSET < o_surf + g_vbe_pitch * g_vbe_h) {
        kerr("native", "new framebuffer would overlap the old one, aborting");
        return -1;
    }

    old_fb = (volatile uint32_t *)(uintptr_t)g_vbe_lfb;
    new_fb = (volatile uint32_t *)(uintptr_t)(g_gmadr + NATIVE_OFFSET);

    for (i = 0; i < pages; i++) {
        new_fb[i * 1024u]         = 0xB6000000u | i;
        new_fb[i * 1024u + 1023u] = ~(0xB6000000u | i);
    }
    bad = 0;
    for (i = 0; i < pages; i++) {
        if (new_fb[i * 1024u] != (0xB6000000u | i) ||
            new_fb[i * 1024u + 1023u] != ~(0xB6000000u | i))
            bad++;
    }
    if (bad) {
        kerr("native", "%u of %u pages do not read back, aborting", bad, pages);
        return -1;
    }
    kok("native", "%u pages read back clean", pages);

    /* dark blue background, red 4 px border on the full panel area,
     * and the current 1024x768 desktop copied 1:1 into the top-left */
    kinfo("native", "drawing test image (a few seconds)");
    wold = g_vbe_pitch >> 2;
    wnew = stride >> 2;
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            uint32_t px = 0x00101040u;
            if (y < 4 || y >= h - 4 || x < 4 || x >= w - 4)
                px = 0x00FF0000u;
            else if (y < g_vbe_h && x < g_vbe_w)
                px = old_fb[y * wold + x];
            new_fb[y * wnew + x] = px;
        }
    }

    kinfo("native", "switching to native for ~6 s");
    gpu_write(PIPEBSRC, ((w - 1u) << 16) | (h - 1u));
    gpu_write(DSPBSTRIDE, stride);
    gpu_write(DSPBSIZE, ((h - 1u) << 16) | (w - 1u));
    gpu_write(DSPBPOS, 0);
    gpu_write(PFIT_CONTROL, 0);
    gpu_write(DSPBSURF, NATIVE_OFFSET);       /* latches the plane registers */

    t0 = rdtsc64();
    while (rdtsc64() - t0 < 14000000000ULL)
        ;

    gpu_write(PIPEBSRC, o_src);
    gpu_write(DSPBSTRIDE, o_stride);
    gpu_write(DSPBSIZE, o_size);
    gpu_write(DSPBPOS, o_pos);
    gpu_write(PFIT_CONTROL, o_pfit);
    gpu_write(DSPBSURF, o_surf);

    kinfo("native", "restored src=%08x stride=%u size=%08x pos=%08x pfit=%08x surf=%08x",
          gm45_read(PIPEBSRC), gm45_read(DSPBSTRIDE), gm45_read(DSPBSIZE),
          gm45_read(DSPBPOS), gm45_read(PFIT_CONTROL), gm45_read(DSPBSURF));
    if (gm45_read(PIPEBSRC) == o_src && gm45_read(DSPBSTRIDE) == o_stride &&
        gm45_read(DSPBSIZE) == o_size && gm45_read(PFIT_CONTROL) == o_pfit &&
        gm45_read(DSPBSURF) == o_surf)
        kok("native", "all registers restored");
    else
        kwarn("native", "some registers differ from the originals");
    return 0;
}

/* Permanent desktop mode: reuse BIOS-programmed panel timings, but scan out
 * from a tested 1366x768 BGRX framebuffer in the GMADR aperture.
 * Returns 1 and fills outputs on success; 0 leaves VBE untouched. */
int gm45_native_mode(uint32_t *fb, uint32_t *width, uint32_t *height,
                     uint32_t *pitch)
{
    uint32_t ctl, old_surf, old_stride, old_size, old_pos, old_src, old_pfit;
    uint32_t w, h, stride, bytes, words, i;

    if (!fb || !width || !height || !pitch || !g_mmio || !g_gmadr ||
        !g_vbe_lfb || !g_vbe_pitch || !g_vbe_h)
        return 0;
    if (g_native_active) {
        *fb = g_gmadr + NATIVE_OFFSET;
        *width = 1366u;
        *height = 768u;
        *pitch = 5504u;
        return 1;
    }

    ctl        = gm45_read(DSPBCNTR);
    old_surf   = gm45_read(DSPBSURF);
    old_stride = gm45_read(DSPBSTRIDE);
    old_size   = gm45_read(DSPBSIZE);
    old_pos    = gm45_read(DSPBPOS);
    old_src    = gm45_read(PIPEBSRC);
    old_pfit   = gm45_read(PFIT_CONTROL);
    w = (gm45_read(PIPE_TIMING(1) + T_HTOTAL) & 0xFFFFu) + 1u;
    h = (gm45_read(PIPE_TIMING(1) + T_VTOTAL) & 0xFFFFu) + 1u;

    if (w != 1366u || h != 768u) {
        kwarn("gm45", "native mode expected 1366x768, BIOS reports %ux%u", w, h);
        return 0;
    }

    stride = (w * 4u + 63u) & ~63u;
    bytes = stride * h;
    if (!(ctl & 0x80000000u) || (ctl & (1u << 10)) ||
        ((ctl >> 26) & 15u) != 6u) {
        kwarn("gm45", "plane B is not enabled, linear, BGRX8888");
        return 0;
    }
    if (g_vbe_lfb - g_gmadr != old_surf) {
        kwarn("gm45", "VBE framebuffer does not match plane B surface");
        return 0;
    }
    if (NATIVE_OFFSET < old_surf + g_vbe_pitch * g_vbe_h) {
        kwarn("gm45", "native framebuffer overlaps current VBE surface");
        return 0;
    }

    /* The 8 MiB aperture offset was page-tested by gm45_native_test(). */
    words = bytes >> 2;
    {
        volatile uint32_t *p = (volatile uint32_t *)(uintptr_t)(g_gmadr + NATIVE_OFFSET);
        for (i = 0; i < words; i++)
            p[i] = 0;
    }

    gpu_write(PIPEBSRC, ((w - 1u) << 16) | (h - 1u));
    gpu_write(DSPBSTRIDE, stride);
    gpu_write(DSPBSIZE, ((h - 1u) << 16) | (w - 1u));
    gpu_write(DSPBPOS, 0);
    gpu_write(PFIT_CONTROL, 0);
    gpu_write(DSPBSURF, NATIVE_OFFSET);

    {
        uint32_t rb_src = gm45_read(PIPEBSRC);
        uint32_t rb_stride = gm45_read(DSPBSTRIDE);
        uint32_t rb_size = gm45_read(DSPBSIZE);
        uint32_t rb_surf = gm45_read(DSPBSURF);
        uint32_t ex_src = ((w - 1u) << 16) | (h - 1u);
        uint32_t ex_size = ((h - 1u) << 16) | (w - 1u);

        if (rb_src != ex_src || rb_stride != stride ||
            rb_size != ex_size || rb_surf != NATIVE_OFFSET) {
            kwarn("gm45", "native readback mismatch; restoring VBE plane");
            kinfo("gm45", "PIPEBSRC  got=%08x expected=%08x", rb_src, ex_src);
            kinfo("gm45", "DSPBSTRIDE got=%08x expected=%08x", rb_stride, stride);
            kinfo("gm45", "DSPBSIZE  got=%08x expected=%08x", rb_size, ex_size);
            kinfo("gm45", "DSPBSURF  got=%08x expected=%08x", rb_surf, NATIVE_OFFSET);
            kinfo("gm45", "DSPBPOS=%08x PFIT_CONTROL=%08x",
                  gm45_read(DSPBPOS), gm45_read(PFIT_CONTROL));
            gpu_write(PIPEBSRC, old_src);
            gpu_write(DSPBSTRIDE, old_stride);
            gpu_write(DSPBSIZE, old_size);
            gpu_write(DSPBPOS, old_pos);
            gpu_write(PFIT_CONTROL, old_pfit);
            gpu_write(DSPBSURF, old_surf);
            return 0;
        }
    }

    g_native_active = 1;
    *fb = g_gmadr + NATIVE_OFFSET;
    *width = w;
    *height = h;
    *pitch = stride;
    kok("gm45", "native desktop mode active: %ux%u pitch=%u fb=%08x",
        w, h, stride, *fb);
    return 1;
}
