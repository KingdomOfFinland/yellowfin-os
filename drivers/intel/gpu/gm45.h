#ifndef GM45_H
#define GM45_H

#include <stdint.h>

/*
 * Intel GM45 (GMA 4500MHD, PCI 8086:2a42) - read-only for now.
 * Deliberately no register-write function exists yet.
 */

/* Find the GPU and locate BAR0 (MMIO). Reads the VBE mode info the bootloader
 * left at 0x9000. Returns 0 on success, -1 on failure. */
int       gm45_probe(void);

/* One-line summary; re-reads a few live registers if the probe succeeded. */
void      gm45_status(void);

/* Log pipes, planes, panel/LVDS, panel fitter, backlight. */
void      gm45_dump(void);

/* First GPU write. Copies the screen to aperture offset 4 MiB, flips plane B to it
 * (a green bar appears at the top) for ~3 s, then flips back. Run after gm45_probe(). */
int       gm45_flip_test(void);

/* Riskier: pipe B source size + panel fitter off. Shows 1366x768 native for ~6 s
 * (red border on the panel edges, desktop copy top-left), then restores. */
int       gm45_native_test(void);

/* Enable the tested 1366x768 panel mode for the desktop. Returns 1 on success. */
int       gm45_native_mode(uint32_t *fb, uint32_t *width, uint32_t *height,
                           uint32_t *pitch);

uintptr_t gm45_mmio_base(void);
uint32_t  gm45_read(uint32_t off);   /* 0xFFFFFFFF if out of range / not probed */

#endif