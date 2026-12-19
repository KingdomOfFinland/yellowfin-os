#ifndef AHCI_H
#define AHCI_H

#include <stdint.h>

/*
 * AHCI driver: SATA disk I/O plus initial ATAPI optical-drive packet support.
 *
 * Finds the first AHCI controller over PCI (class 01:06:01, for example the
 * Intel ICH9M 8086:2929 in the Toshiba C660), picks the first SATA hard disk
 * on it and gives you sector read/write on that disk. It also detects ATAPI
 * optical drives and supports no-data SCSI tray-control commands.
 *
 * Needs no memory map entries: the command structures are static arrays in
 * .bss, which only works while the kernel runs with flat, identity-mapped
 * memory (virtual address == physical address), as it does now. Caller buffers
 * that are not 4-byte aligned go through an internal 64 KiB bounce buffer; with
 * paging on, build with -DAHCI_ALWAYS_BOUNCE so the controller never sees a
 * caller's virtual address.
 *
 * Disks without 48-bit LBA support are used through the 28-bit commands.
 * Sector numbers in this API are 32-bit (up to 2 TiB).
 *
 * SAFETY: writes are refused until ahci_write_from() is called. The internal
 * disk of a laptop usually holds another operating system, so nothing can
 * write to it by accident. After ahci_write_from(n), only sectors >= n can be
 * written; sector 0 (MBR) and everything before n stay protected.
 */

int         ahci_init(void);           /* 1 = disk found and ready, 0 = none (see ahci_error) */
const char *ahci_error(void);          /* reason for the last failure, "" if none */

const char *ahci_model(void);          /* model string from IDENTIFY */
uint32_t    ahci_sectors(void);        /* size in 512-byte sectors (capped at 0xFFFFFFFF) */

int         ahci_read(uint32_t lba, uint32_t count, void *buf);          /* 0 = ok, -1 = error */
int         ahci_write(uint32_t lba, uint32_t count, const void *buf);   /* 0 = ok, -1 = error or refused */
int         ahci_flush(void);          /* flush the drive's write cache */

/* ATAPI optical drive controls. */
int         ahci_atapi_present(void);
int         ahci_atapi_test_unit_ready(void);
int         ahci_atapi_eject(void);
int         ahci_atapi_load(void);

/* for logging: bit mask of implemented ports, and SStatus/signature of one port */
uint32_t    ahci_ports(void);
int         ahci_port_info(int port, uint32_t *ssts, uint32_t *sig);

/* Prints several lines through `print`: controller, version, BIOS handoff result,
   every port (SATA disk / ATAPI / empty, with raw status) and the disk in use. */
int         ahci_describe(void (*print)(const char *));

void        ahci_write_from(uint32_t first_writable_lba);   /* see SAFETY above */

#endif