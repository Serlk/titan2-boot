// SPDX-License-Identifier: GPL-2.0-or-later
/* Copyright (c) 2026 serlk <22211586+Serlk@users.noreply.github.com> */
/*
 * Host test of src/plog.c: the menu appends its log to the ramoops console
 * zone (0x40000 bytes as on the phone) and the next kernel must read the
 * previous boot's console and the menu's log as one record. The kernel side
 * is a model of fs/pstore/ram_core.c (Linux, GPL-2.0): persistent_ram_write()
 * (size, then start, then the bytes), persistent_ram_post_init() (the header
 * test) and persistent_ram_save_old() (data[start..size) + data[0..start)),
 * with the PRZ_FLAG_ZAP_OLD of the console zone (cleared after the save).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "plog.h"

#define ZONE	0x40000
#define CAP	(ZONE - PLOG_HDR)
#define BUDGET	0x10000

static u32 zone_mem[ZONE / 4];
static u8 *const zone = (u8 *)zone_mem;
static int fails;

static int watch_wrap, published, stale_cursor;

/* Observe the header at each ordered store boundary during the first wrap. */
void plog_test_barrier(void)
{
	if (watch_wrap && zone_mem[2] == CAP) {
		published++;
		if (zone_mem[1] != 0)
			stale_cursor++;
	}
}

static u32 hdr(int i)
{
	return zone_mem[i];
}

/* the kernel writing its console: persistent_ram_write() */
static void kernel_write(const char *s, size_t n)
{
	u32 size = hdr(2), start = hdr(1);
	size_t i;

	for (i = 0; i < n; i++) {
		if (size < CAP)
			size++;
		zone[PLOG_HDR + start] = s[i];
		if (++start >= CAP)
			start = 0;
	}
	zone_mem[2] = size;
	zone_mem[1] = start;
}

/*
 * The next kernel's ramoops probe for the console zone: returns the old
 * record (console-ramoops-0) in a malloc'ed buffer, *len bytes, or NULL when
 * the zone holds none; then clears the zone as PRZ_FLAG_ZAP_OLD does.
 */
static char *kernel_probe(size_t *len)
{
	u32 sig = hdr(0), start = hdr(1), size = hdr(2);
	char *old = NULL;

	*len = 0;
	if (sig == PLOG_SIG && !(size == 0 && start == 0)) {
		if (size > CAP || start > size) {
			printf("  kernel: found existing invalid buffer, size %u, start %u\n", size, start);
		} else {
			old = malloc(size + 1);
			memcpy(old, zone + PLOG_HDR + start, size - start);
			memcpy(old + size - start, zone + PLOG_HDR, start);
			old[size] = 0;
			*len = size;
		}
	}
	zone_mem[0] = PLOG_SIG;
	zone_mem[1] = 0;
	zone_mem[2] = 0;
	return old;
}

/* the menu's run: open, a separator as io.c's pstore_log_start() writes it, the text */
static u32 menu_run(const char *text, size_t n)
{
	struct plog p;
	u32 kept = plog_open(&p, (u64)zone, ZONE, BUDGET);
	size_t i;

	if (kept && plog_last(&p) != '\n')
		plog_putc(&p, '\n');
	for (i = 0; i < n; i++)
		plog_putc(&p, text[i]);
	return kept;
}

static void check(const char *what, int ok)
{
	if (!ok) {
		printf("FAIL %s\n", what);
		fails++;
	}
}

/* a kernel console text: numbered lines, n bytes, the last one a newline */
static char *kernel_text(size_t n, unsigned int seed)
{
	char *t = malloc(n + 1);
	size_t i = 0;
	unsigned int line = 0;

	while (i < n) {
		char l[64];
		int k = snprintf(l, sizeof(l), "[%6u.%06u] k%u line %u\n", line / 100, seed, seed, line);

		if (i + k > n)
			k = n - i;
		memcpy(t + i, l, k);
		i += k;
		line++;
	}
	t[n - 1] = '\n';
	t[n] = 0;
	return t;
}

static int ends_with(const char *s, size_t n, const char *suf, size_t m)
{
	return n >= m && !memcmp(s + n - m, suf, m);
}

int main(void)
{
	static const char menu[] = "[titan2-boot] pstore log, timer us 0x1234\n"
				   "[titan2-boot] UFS: HS-G4\n[titan2-boot] starting Linux\n";
	size_t mlen = sizeof(menu) - 1, len;
	char *k, *old, *big;
	u32 kept;

	/* 1: cold boot, random DRAM: the menu starts the zone, the record is its log */
	srand(1);
	for (len = 0; len < ZONE / 4; len++)
		zone_mem[len] = rand();
	kept = menu_run(menu, mlen);
	old = kernel_probe(&len);
	check("1 cold: nothing kept", kept == 0);
	check("1 cold: record is the menu log", old && len == mlen && !memcmp(old, menu, mlen));
	free(old);

	/* 2: the crashed kernel wrote 5000 bytes (no wrap): its log, then the menu's */
	k = kernel_text(5000, 2);
	kernel_write(k, 5000);
	kept = menu_run(menu, mlen);
	old = kernel_probe(&len);
	check("2 short: kept all", kept == 5000);
	check("2 short: kernel log first", old && len >= 5000 && !memcmp(old, k, 5000));
	check("2 short: menu log last", old && ends_with(old, len, menu, mlen));
	check("2 short: nothing between (k ends in \\n)", len == 5000 + mlen);
	free(old);
	free(k);

	/* 3: the kernel's last line has no newline: one is put between */
	kernel_write("[  1.0] oops, no newline", 24);
	menu_run(menu, mlen);
	old = kernel_probe(&len);
	check("3 no-nl: separator", old && len == 24 + 1 + mlen && old[24] == '\n' &&
	      !memcmp(old, "[  1.0] oops, no newline", 24) && ends_with(old, len, menu, mlen));
	free(old);

	/* 4: the kernel wrapped the ring (1 MiB of console): its newest CAP - menu bytes stay */
	big = kernel_text(1 << 20, 4);
	kernel_write(big, 1 << 20);
	check("4 wrapped: kernel state full", hdr(2) == CAP && hdr(1) <= hdr(2));
	kept = menu_run(menu, mlen);
	old = kernel_probe(&len);
	check("4 wrapped: kept CAP", kept == CAP);
	check("4 wrapped: record is CAP", len == CAP);
	check("4 wrapped: newest kernel bytes before the menu",
	      old && !memcmp(old, big + (1 << 20) - (CAP - mlen), CAP - mlen));
	check("4 wrapped: menu last", old && ends_with(old, len, menu, mlen));
	free(old);

	/* 5: a menu that writes far more than its budget: exactly BUDGET bytes, the end note last */
	kernel_write(big, 1 << 20);
	{
		char *spam = kernel_text(200000, 5);
		static const char note[] = "pstore: log limit reached, the rest only on the UART\n";

		menu_run(spam, 200000);
		old = kernel_probe(&len);
		check("5 budget: record full", len == CAP);
		check("5 budget: kernel tail kept (CAP - BUDGET)",
		      old && !memcmp(old, big + (1 << 20) - (CAP - BUDGET), CAP - BUDGET));
		check("5 budget: menu's first bytes after it",
		      old && !memcmp(old + CAP - BUDGET, spam, 100));
		check("5 budget: the note is last", old && ends_with(old, len, note, sizeof(note) - 1));
		free(old);
		free(spam);
	}

	/* 6: start == size == CAP (a ring the kernel left full at the wrap point) */
	kernel_write(big, 1 << 20);
	zone_mem[1] = CAP;	/* same content as start 0 */
	zone[PLOG_HDR + CAP - 1] = '\n';	/* its last byte: no separator */
	{
		char *want = malloc(CAP);

		memcpy(want, zone + PLOG_HDR, CAP);
		kept = menu_run(menu, mlen);
		old = kernel_probe(&len);
		check("6 start==CAP: kept", kept == CAP);
		check("6 start==CAP: content", old && len == CAP &&
		      !memcmp(old, want + mlen, CAP - mlen) && ends_with(old, len, menu, mlen));
		free(old);
		free(want);
	}

	/* 7: an invalid header (start > size) the kernel would drop: the menu starts anew */
	kernel_write(k = kernel_text(3000, 7), 3000);
	zone_mem[1] = 4000;
	kept = menu_run(menu, mlen);
	old = kernel_probe(&len);
	check("7 invalid: nothing kept", kept == 0);
	check("7 invalid: record is the menu log", old && len == mlen && !memcmp(old, menu, mlen));
	free(old);
	free(k);

	/* 8: kernel, menu, menu (a reboot from the menu), then the kernel reads all three */
	kernel_write(k = kernel_text(4000, 8), 4000);
	menu_run(menu, mlen);
	menu_run("[titan2-boot] second run\n", 25);
	old = kernel_probe(&len);
	check("8 two runs", old && len == 4000 + mlen + 25 && !memcmp(old, k, 4000) &&
	      !memcmp(old + 4000, menu, mlen) && ends_with(old, len, "second run\n", 11));
	free(old);
	free(k);

	/* 9: the header after every byte stays readable by the kernel (start <= size <= CAP) */
	kernel_write(big, 300000);
	{
		struct plog p;
		int i, bad = 0;

		plog_open(&p, (u64)zone, ZONE, BUDGET);
		for (i = 0; i < 70000; i++) {
			plog_putc(&p, 'x');
			if (hdr(0) != PLOG_SIG || hdr(2) > CAP || hdr(1) > hdr(2) || hdr(1) >= CAP)
				bad++;
		}
		check("9 header valid after each byte", !bad);
	}
	/* 10: reset after publishing size, before publishing the next offset */
	{
		struct plog p;

		zone_mem[0] = PLOG_SIG;
		zone_mem[1] = 1;
		zone_mem[2] = 2;
		memcpy(zone + PLOG_HDR, "AB_", 3);
		kept = plog_open(&p, (u64)zone, ZONE, BUDGET);
		check("10 recovered partial ring", kept == 2 && hdr(1) == 2 &&
		      plog_last(&p) == 'B');
		plog_putc(&p, 'C');
		old = kernel_probe(&len);
		check("10 append after interrupted header", old && len == 3 &&
		      !memcmp(old, "ABC", 3));
		free(old);
	}
	/* 11: reset at the first wrap, just before or after publishing size */
	{
		struct plog p;

		zone_mem[0] = PLOG_SIG;
		zone_mem[1] = 0;
		zone_mem[2] = CAP - 1;
		memset(zone + PLOG_HDR, 'A', CAP - 1);
		zone[PLOG_HDR + CAP - 1] = 'B';
		kept = plog_open(&p, (u64)zone, ZONE, BUDGET);
		check("11 before size: resume linear log", kept == CAP - 1 &&
		      plog_last(&p) == 'A');
		watch_wrap = 1;
		plog_putc(&p, 'B');
		watch_wrap = 0;
		check("11 cursor at size publication", published && !stale_cursor);
		check("11 after size: first wrap", hdr(1) == 0 && hdr(2) == CAP);
		kept = plog_open(&p, (u64)zone, ZONE, BUDGET);
		check("11 after size: keep last byte", kept == CAP && plog_last(&p) == 'B');
		plog_putc(&p, 'C');
		old = kernel_probe(&len);
		check("11 append after first wrap", old && len == CAP &&
		      old[0] == 'A' && old[CAP - 2] == 'B' && old[CAP - 1] == 'C');
		free(old);
	}
	free(big);

	printf(fails ? "plog-test: %d FAILED\n" : "plog-test: all ok\n", fails);
	return fails != 0;
}
