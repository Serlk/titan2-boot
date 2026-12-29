/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (c) 2026 serlk <22211586+Serlk@users.noreply.github.com> */
/*
 * The menu's log in a ramoops zone (the kernel's struct persistent_ram_buffer,
 * fs/pstore/ram_core.c, no ECC): u32 sig "DBGC", u32 start, u32 size, then
 * the text ring. start is where the next byte goes, size the valid bytes
 * (up to the ring size); the kernel reads the zone as data[start..size) then
 * data[0..start) and drops it when start > size or size > the ring size.
 */
#ifndef TITAN2_BOOT_PLOG_H
#define TITAN2_BOOT_PLOG_H

#include "io.h"

#define PLOG_SIG	0x43474244	/* PERSISTENT_RAM_SIG; console/pmsg zones: xor 0 */
#define PLOG_HDR	12

struct plog {
	volatile u32 *hdr;	/* sig, start, size */
	volatile u8 *data;
	u32 cap;		/* ring size: the zone minus the header */
	u32 start, size;	/* as in the header */
	u32 left;		/* bytes this session may still write */
};

/*
 * Open the zone at addr (zone_size bytes) to append to it. A valid ring is
 * kept as it is (the previous boot's console): the menu's log goes behind it.
 * Anything else is started empty. At most budget bytes are written in this
 * session, the last of them a line saying the limit was reached, so at least
 * cap - budget bytes of what was there stay readable. Returns the bytes kept.
 */
u32 plog_open(struct plog *p, u64 addr, u32 zone_size, u32 budget);
void plog_putc(struct plog *p, char c);
/* the last byte in the ring, -1 if it is empty */
int plog_last(const struct plog *p);

#endif
