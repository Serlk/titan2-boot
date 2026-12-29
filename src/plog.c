// SPDX-License-Identifier: GPL-2.0-or-later
/* Copyright (c) 2026 serlk <22211586+Serlk@users.noreply.github.com> */
/*
 * Appending to a ramoops ring (src/plog.h) the way the kernel's
 * persistent_ram_write() does, so the kernel that boots next reads the old
 * content and the menu's log as one record. No hardware here: tests/plog-test.c
 * runs it on the host against a model of the kernel's reader.
 */
#include "plog.h"

#ifdef PLOG_TEST
void plog_test_barrier(void);
#define plog_wmb()	plog_test_barrier()
#elif defined(__aarch64__)
#define plog_wmb()	asm volatile("dsb st" ::: "memory")
#else
#define plog_wmb()	__sync_synchronize()
#endif

static const char plog_full[] = "\n[titan2-boot] pstore: log limit reached, the rest only on the UART\n";
#define PLOG_FULL_LEN	(sizeof(plog_full) - 1)

u32 plog_open(struct plog *p, u64 addr, u32 zone_size, u32 budget)
{
	p->hdr = (volatile u32 *)addr;
	p->data = (volatile u8 *)(addr + PLOG_HDR);
	p->cap = zone_size - PLOG_HDR;
	p->left = budget > PLOG_FULL_LEN ? budget : PLOG_FULL_LEN + 1;
	p->start = p->hdr[1];
	p->size = p->hdr[2];
	/* the kernel's test in persistent_ram_post_init() */
	if (p->hdr[0] == PLOG_SIG && p->size <= p->cap && p->start <= p->size) {
		/* Until the first wrap, data is contiguous. A reset can leave
		 * the cursor one store behind the published byte count.
		 */
		if (p->size < p->cap && p->start < p->size) {
			p->start = p->size;
			p->hdr[1] = p->start;
			plog_wmb();
		}
		if (p->start == p->cap)		/* full, next byte at 0: same ring */
			p->start = 0;
		return p->size;
	}
	p->start = 0;
	p->size = 0;
	p->hdr[1] = 0;
	p->hdr[2] = 0;
	plog_wmb();
	p->hdr[0] = PLOG_SIG;
	plog_wmb();
	return 0;
}

/*
 * Before the first wrap, both start == 0 and start == size describe
 * the same linear log to Linux. Publish zero before increasing size so
 * even a reset on the last free byte leaves a readable header.
 */
static void put(struct plog *p, char c)
{
	p->data[p->start] = c;
	if (++p->start >= p->cap)
		p->start = 0;
	if (p->size < p->cap) {
		p->hdr[1] = 0;
		plog_wmb();
		p->hdr[2] = ++p->size;
	}
	plog_wmb();
	p->hdr[1] = p->start;
	plog_wmb();
}

void plog_putc(struct plog *p, char c)
{
	const char *s;

	if (!p->hdr || !p->left)
		return;
	if (p->left > PLOG_FULL_LEN) {
		put(p, c);
		p->left--;
		return;
	}
	for (s = plog_full; *s; s++)
		put(p, *s);
	p->left = 0;
}

int plog_last(const struct plog *p)
{
	if (!p->size)
		return -1;
	return p->data[p->start ? p->start - 1 : p->cap - 1];
}
