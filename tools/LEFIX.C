/*
 * LEFIX.C - make a VxD linked by Open Watcom's wlink loadable by
 * Windows 3.1x: every object gets base address 0 and the executable and
 * writable flags, as the Microsoft linker would have set them. Same job
 * as the fixlink tool.
 *
 * Copyright (C) 2026 Leif Burrow
 * GPL-3.0-or-later; see LICENSE.
 *
 * Usage:  LEFIX file.386
 */

#include <stdio.h>
#include <stdlib.h>

static unsigned char buf[65535U];

static unsigned long get32(const unsigned char *p)
{
	return (unsigned long)p[0] | ((unsigned long)p[1] << 8) |
		((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

static void put32(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)v;
	p[1] = (unsigned char)(v >> 8);
	p[2] = (unsigned char)(v >> 16);
	p[3] = (unsigned char)(v >> 24);
}

int main(int argc, char **argv)
{
	FILE *f;
	size_t n;
	unsigned long le, objtab, nobj, i, o;

	if (argc != 2) {
		fprintf(stderr, "usage: LEFIX file.386\n");
		return 2;
	}
	f = fopen(argv[1], "rb");
	if (!f) {
		perror(argv[1]);
		return 2;
	}
	n = fread(buf, 1, sizeof buf, f);
	fclose(f);
	if (n < 0x40 || n == sizeof buf) {
		fprintf(stderr, "%s: bad size\n", argv[1]);
		return 2;
	}
	le = get32(buf + 0x3C);
	if (le + 0xC4 > n || buf[le] != 'L' || buf[le + 1] != 'E') {
		fprintf(stderr, "%s: not an LE file\n", argv[1]);
		return 2;
	}
	objtab = le + get32(buf + le + 0x40);
	nobj = get32(buf + le + 0x44);
	if (objtab + nobj * 24 > n) {
		fprintf(stderr, "%s: bad object table\n", argv[1]);
		return 2;
	}
	for (i = 0; i < nobj; i++) {
		o = objtab + i * 24;
		put32(buf + o + 4, 0);                              /* base */
		put32(buf + o + 8, get32(buf + o + 8) | 0x0006);    /* exec + write */
	}
	f = fopen(argv[1], "wb");
	if (!f || fwrite(buf, 1, n, f) != n || fclose(f) != 0) {
		fprintf(stderr, "%s: write failed\n", argv[1]);
		return 2;
	}
	return 0;
}
