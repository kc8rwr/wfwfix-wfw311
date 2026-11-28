/*
 * NDIS.C - fix the divide-by-zero startup freeze in the Windows for
 * Workgroups 3.11 NDIS.386 driver on fast CPUs and virtual machines,
 * tuned to the machine it runs on. (This was NDISFIX.EXE up to 1.2.)
 *
 * Copyright (C) 2026 Leif Burrow
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * The problem
 * -----------
 * During startup NDIS.386 calibrates its delay loops (39 bytes):
 *
 *     +0  B9 00001000h    mov  ecx, 100000h    ; 1,048,576 loops
 *     +5  90              nop
 *     +6  E2 FE           loop $
 *     +8  CD 20 3F000100  VxDCall Get_System_Time
 *     +14 2B C2           sub  eax, edx        ; elapsed milliseconds
 *     +16 B9 000003E8h    mov  ecx, 1000
 *     +21 F7 E1           mul  ecx             ; elapsed microseconds
 *     +23 A3 xxxxxxxx     mov  [elapsed_us], eax   (address has a fixup)
 *     +28 8B C8           mov  ecx, eax
 *     +30 B8 00001000h    mov  eax, 100000h
 *     +35 2B D2           sub  edx, edx
 *     +37 F7 F1           div  ecx             ; loops per microsecond
 *
 * On a modern CPU the loop can finish within one millisecond, the
 * divide faults, and Windows halts on a black screen after the logo.
 *
 * [elapsed_us] must keep meaning "microseconds for 100000h loops":
 * NDIS's delay routine divides by it for waits of 17 us to 10 ms.
 *
 * The fix
 * -------
 * The loop count is multiplied by k and the 1000 divided by k, where k
 * divides 1000 evenly. [elapsed_us] and the loops-per-microsecond
 * result keep their exact meaning; only the measuring window is longer.
 * We time the same kind of loop on this machine and pick the smallest
 * k giving the loop at least TARGET_MS milliseconds. A machine that
 * does not need the fix gets k = 1, the original code.
 *
 * For k >= 8 the multiplier fits a shorter instruction (push imm8 /
 * pop ecx), and the bytes saved, plus the nop, hold a guard that turns
 * an elapsed time of 0 into 1, so the divide can never fault:
 *
 *     +0  B9 nnnnnnnn     mov  ecx, 100000h * k
 *     +5  E2 FE           loop $
 *     +7  CD 20 3F000100  VxDCall Get_System_Time
 *     +13 2B C2           sub  eax, edx
 *     +15 75 01           jnz  +1
 *     +17 40              inc  eax
 *     +18 6A mm           push 1000 / k
 *     +20 59              pop  ecx
 *     +21 ...             unchanged from here on
 *
 * The bytes from +21 on, including the fixup at +24, never move. The
 * guard idea comes from patcher9x (github.com/JHRobotics/patcher9x).
 * patcher9x's own WfW patch is this guard form with k = 100, except
 * that its "sub eax, edx" is encoded 29 D0 instead of 2B C2; both
 * encodings are accepted, so a patcher9x-patched file can be re-tuned
 * or restored too.
 *
 * The routine is found by searching for its instruction sequence, not
 * by fixed offsets, and nothing is changed unless exactly one copy is
 * found. No Microsoft code is included; users patch their own copy.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dos.h>
#include <i86.h>
#include "WFWFIX.H"

#define ORIG_COUNT  0x00100000UL   /* Microsoft's loop count */
#define TARGET_MS   20UL           /* minimum loop time we aim for */
#define RISKY_MS    5UL            /* below this, warn about freezes */
#define GUARD_K     8              /* k from which the guard form is used */
#define SIG_LEN     39

/* multipliers that divide 1000 evenly */
static const unsigned ks[] = {1, 2, 4, 5, 8, 10, 20, 25, 40, 50, 100,
	125, 200, 250, 500, 1000};
#define NKS (sizeof ks / sizeof ks[0])

/* What was found in the file */
typedef struct {
	unsigned      k;         /* loop multiplier, 1 = original */
	unsigned char call[6];   /* Get_System_Time call, kept as found */
	unsigned char addr[4];   /* [elapsed_us] address, kept as found */
} routine_t;

/* ------------------------------------------------------------------ */
/* Recognising and building the routine                                */
/* ------------------------------------------------------------------ */

static unsigned long get32(const unsigned char *p)
{
	return  (unsigned long)p[0]        | ((unsigned long)p[1] << 8) |
		((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

static void put32(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)v;         p[1] = (unsigned char)(v >> 8);
	p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}

int ndis_valid_k(unsigned long k)
{
	unsigned i;
	for (i = 0; i < NKS; i++)
		if (ks[i] == k)
			return 1;
	return 0;
}

static int is_call(const unsigned char *p)
{
	static const unsigned char disk[6] = {0xCD,0x20,0x3F,0x00,0x01,0x00};
	return memcmp(p, disk, 6) == 0 ||           /* VxDCall on disk */
		(p[0] == 0xFF && p[1] == 0x15);      /* resolved in memory */
}

/* +21 to +38, the same in every form apart from the address */
static int tail_ok(const unsigned char *p)
{
	return p[21] == 0xF7 && p[22] == 0xE1 &&    /* mul ecx */
		p[23] == 0xA3 &&                     /* mov [elapsed_us], eax */
		p[28] == 0x8B && p[29] == 0xC8 &&    /* mov ecx, eax */
		p[30] == 0xB8 &&                     /* mov eax, n */
		p[35] == 0x2B && p[36] == 0xD2 &&    /* sub edx, edx */
		p[37] == 0xF7 && p[38] == 0xF1;      /* div ecx */
}

/* Does a known form of the routine start at p? */
static int match(const unsigned char *p, routine_t *r)
{
	unsigned long c, m, d;

	if (p[0] != 0xB9 || !tail_ok(p))
		return 0;
	c = get32(p + 1);
	d = get32(p + 31);

	if (p[5] == 0x90) {
		/* plain form: mov ecx,c / nop / loop / call / sub / mov ecx,m */
		if (p[6] != 0xE2 || p[7] != 0xFE || !is_call(p + 8) ||
		    p[14] != 0x2B || p[15] != 0xC2 || p[16] != 0xB9)
			return 0;
		m = get32(p + 17);
		if (d != ORIG_COUNT || m == 0 || 1000UL % m != 0 ||
		    !ndis_valid_k(1000UL / m) || 1000UL / m >= GUARD_K ||
		    c != ORIG_COUNT * (1000UL / m))
			return 0;
		r->k = (unsigned)(1000UL / m);          /* 1 = Microsoft's original */
		memcpy(r->call, p + 8, 6);
		memcpy(r->addr, p + 24, 4);
		return 1;
	}

	/* guard form: mov ecx,c / loop / call / sub / jnz / inc / push m / pop */
	if (p[5] != 0xE2 || p[6] != 0xFE || !is_call(p + 7) ||
	    !((p[13] == 0x2B && p[14] == 0xC2) ||   /* sub eax, edx (ours) */
	      (p[13] == 0x29 && p[14] == 0xD0)) ||  /* sub eax, edx (patcher9x) */
	    p[15] != 0x75 || p[16] != 0x01 ||
	    p[17] != 0x40 || p[18] != 0x6A || p[20] != 0x59)
		return 0;
	m = p[19];
	if (d != ORIG_COUNT || m == 0 || m > 127 || 1000UL % m != 0 ||
	    !ndis_valid_k(1000UL / m) || 1000UL / m < GUARD_K ||
	    c != ORIG_COUNT * (1000UL / m))
		return 0;
	r->k = (unsigned)(1000UL / m);
	memcpy(r->call, p + 7, 6);
	memcpy(r->addr, p + 24, 4);
	return 1;
}

/* Build the 39 bytes for multiplier k (k = 1 is Microsoft's code). */
static void build(unsigned char *b, unsigned k, const routine_t *r)
{
	unsigned long m = 1000UL / k;

	b[0] = 0xB9;
	put32(b + 1, ORIG_COUNT * k);
	if (k < GUARD_K) {
		b[5] = 0x90;
		b[6] = 0xE2; b[7] = 0xFE;
		memcpy(b + 8, r->call, 6);
		b[14] = 0x2B; b[15] = 0xC2;
		b[16] = 0xB9;
		put32(b + 17, m);
	} else {
		b[5] = 0xE2; b[6] = 0xFE;
		memcpy(b + 7, r->call, 6);
		b[13] = 0x2B; b[14] = 0xC2;
		b[15] = 0x75; b[16] = 0x01;
		b[17] = 0x40;
		b[18] = 0x6A; b[19] = (unsigned char)m;
		b[20] = 0x59;
	}
	b[21] = 0xF7; b[22] = 0xE1;
	b[23] = 0xA3;
	memcpy(b + 24, r->addr, 4);
	b[28] = 0x8B; b[29] = 0xC8;
	b[30] = 0xB8;
	put32(b + 31, ORIG_COUNT);
	b[35] = 0x2B; b[36] = 0xD2;
	b[37] = 0xF7; b[38] = 0xF1;
}

/* Scan a file. Returns number of matches (-1 on read error); fills in
   the offset and details of the first one. */
static int scan(const char *path, long *offset, routine_t *r, long *size)
{
	static unsigned char buf[BUF_SIZE + SIG_LEN];
	FILE *f;
	size_t keep = 0, got, i, avail;
	long base = 0;              /* file offset of buf[0] */
	int found = 0;
	routine_t t;

	f = fopen(path, "rb");
	if (!f)
		return -1;
	for (;;) {
		got = fread(buf + keep, 1, BUF_SIZE, f);
		avail = keep + got;
		if (avail >= SIG_LEN) {
			for (i = 0; i + SIG_LEN <= avail; i++) {
				if (match(buf + i, &t)) {
					if (found == 0) {
						*offset = base + (long)i;
						*r = t;
					}
					found++;
				}
			}
			/* keep the last SIG_LEN-1 bytes for matches spanning reads */
			memmove(buf, buf + avail - (SIG_LEN - 1), SIG_LEN - 1);
			base += (long)(avail - (SIG_LEN - 1));
			keep = SIG_LEN - 1;
		} else {
			keep = avail;
		}
		if (got < BUF_SIZE)
			break;
	}
	*size = base + (long)keep;
	if (ferror(f))
		found = -1;
	fclose(f);
	return found;
}

/* Write the routine for multiplier k, then rescan to confirm. */
static int set_k(const char *path, long offset, const routine_t *r,
		 unsigned k)
{
	unsigned char b[SIG_LEN];
	routine_t r2;
	long off2, size;
	FILE *f;
	int ok;

	build(b, k, r);
	f = fopen(path, "r+b");
	if (!f)
		return -1;
	ok = fseek(f, offset, SEEK_SET) == 0 && fwrite(b, 1, SIG_LEN, f) == SIG_LEN;
	if (fclose(f) != 0)
		ok = 0;
	if (!ok)
		return -1;
	if (scan(path, &off2, &r2, &size) != 1 || off2 != offset ||
	    r2.k != k)
		return -1;
	return 0;
}

/* ------------------------------------------------------------------ */
/* Timing                                                              */
/* ------------------------------------------------------------------ */

/* Spin "loop $" with a 32-bit ECX count, like NDIS.386 does. */
void spin(unsigned long n);
#pragma aux spin =      \
	0x66 0x51           /* push ecx            */ \
	0x52                /* push dx  (high)     */ \
	0x50                /* push ax  (low)      */ \
	0x66 0x59           /* pop  ecx (= dx:ax)  */ \
	0x67 0xE2 0xFD      /* loop $   using ECX  */ \
	0x66 0x59           /* pop  ecx            */ \
	parm [dx ax] modify [];

/* BIOS tick counter at 0040:006C, about 18.2 ticks per second */
static unsigned long ticks(void)
{
	volatile unsigned long __far *t =
		(volatile unsigned long __far *)MK_FP(0x40, 0x6C);
	unsigned long a, b;
	do {                    /* re-read in case the timer fires mid-read */
		a = *t;
		b = *t;
	} while (a != b);
	return a;
}

static unsigned long elapsed_ticks(unsigned long n)
{
	unsigned long t0, t1;

	t0 = ticks();
	while (ticks() == t0)   /* start on a tick edge */
		;
	t0 = ticks();
	spin(n);
	t1 = ticks();
	if (t1 < t0)            /* passed midnight */
		t1 += 0x1800B0UL;
	return t1 - t0;
}

/* Loop iterations per millisecond on this machine. */
static unsigned long measure_rate(void)
{
	unsigned long n = 0x10000UL, t, ms;

	for (;;) {
		t = elapsed_ticks(n);
		if (t >= 8 || n >= 0x80000000UL)
			break;
		n <<= 1;
	}
	ms = t * 54925UL / 1000UL;      /* one tick is 54.925 ms */
	if (ms == 0)
		ms = 1;
	return n / ms;
}

/* Measure once per run; the menu asks for it more than once. */
static unsigned long get_rate(unsigned long *rate)
{
	if (*rate == 0) {
		printf("Measuring this computer's speed...");
		fflush(stdout);
		*rate = measure_rate();
		printf(" done\n");
	}
	return *rate;
}

/* Smallest k giving the loop at least TARGET_MS on this machine. */
static unsigned choose_k(unsigned long rate)
{
	unsigned long need;
	unsigned i;

	if (rate > 0xFFFFFFFFUL / TARGET_MS)
		need = 0xFFFFFFFFUL;
	else
		need = rate * TARGET_MS;
	for (i = 0; i < NKS; i++)
		if (ORIG_COUNT * ks[i] >= need)
			return ks[i];
	return ks[NKS - 1];
}

static unsigned long loop_ms(unsigned k, unsigned long rate)
{
	return rate ? ORIG_COUNT * k / rate : 0;
}

static void describe_k(unsigned k)
{
	if (k == 1)
		printf("original");
	else
		printf("patched, %ux", k);
}

/* ------------------------------------------------------------------ */
/* Backup                                                              */
/* ------------------------------------------------------------------ */

/* Make sure an original copy exists in the backup folder. A backup
   made by NDISFIX 1.x in \BAK\NDISFIX counts. If there is no backup yet
   and the driver is already patched (for example by patcher9x), the
   copy gets Microsoft's code written back into it, so the backup is
   always the original. */
static int ensure_backup(const char *target, long offset, const routine_t *r,
			 char *backup)
{
	char dir[PATHLEN];

	sprintf(backup, "%c:%s\\%s", g_windir[0], OLD_BAK, base_name(target));
	if (file_exists(backup)) {
		printf("Original already saved as %s\n", backup);
		return 0;
	}
	backup_dir(dir);
	sprintf(backup, "%s\\%s", dir, base_name(target));
	if (file_exists(backup)) {
		printf("Original already saved as %s\n", backup);
		return 0;
	}
	if (make_backup_dir() != 0) {
		printf("ERROR: could not create %s\n", dir);
		return -1;
	}
	if (copy_file(target, backup) != 0) {
		printf("ERROR: could not copy the driver to %s\n", backup);
		return -1;
	}
	if (r->k != 1 && set_k(backup, offset, r, 1) != 0) {
		printf("ERROR: could not restore the original code in %s\n", backup);
		remove(backup);
		return -1;
	}
	printf("Original saved as %s\n", backup);
	return 0;
}

/* ------------------------------------------------------------------ */
/* Entry points                                                        */
/* ------------------------------------------------------------------ */

void ndis_default_path(char *path)
{
	sprintf(path, "%s\\SYSTEM\\NDIS.386", g_windir);
}

/* One or two indented lines for the menu */
void ndis_status(const char *path, unsigned long *rate)
{
	routine_t cur;
	long offset, size;
	unsigned want;
	int n;

	n = scan(path, &offset, &cur, &size);
	if (n < 0) {
		printf("   %s not found (no network support installed?)\n", path);
		return;
	}
	if (n != 1) {
		printf("   %s: unknown version, can't be fixed\n", path);
		return;
	}
	if (*rate == 0)
		*rate = measure_rate();
	want = choose_k(*rate);
	printf("   Now: ");
	describe_k(cur.k);
	printf(".  Best for this computer: ");
	describe_k(want);
	printf(".\n");
	if (cur.k == want)
		printf("   Nothing to do.\n");
	else if (loop_ms(cur.k, *rate) < RISKY_MS && cur.k < GUARD_K)
		printf("   At risk of the black-screen freeze on this computer.\n");
}

int ndis_run(const char *path, int mode, unsigned force_k, unsigned long *rate)
{
	char backup[PATHLEN];
	long offset = 0, size = 0;
	routine_t cur;
	unsigned want;
	int n;

	printf("\n-- NDIS.386 startup freeze fix --\n");
	n = scan(path, &offset, &cur, &size);
	if (n < 0) {
		printf("Can't read %s\n", path);
		if (!file_exists(path))
			printf("If NDIS.386 is somewhere else, give its path:  "
			       "WFWFIX NDIS path\\NDIS.386\n");
		return EX_ERR;
	}
	printf("File:     %s (%ld bytes)\n", path, size);
	if (n != 1) {
		printf("\nFound %d copies of the timing routine; expected exactly one.\n"
		       "This isn't a version of NDIS.386 that WFWFIX knows, so it has\n"
		       "been left alone.\n", n);
		return EX_ERR;
	}
	printf("Routine:  at offset %lXh\n", offset);
	printf("Current:  ");
	describe_k(cur.k);
	printf("\n");

	if (mode == NDIS_RESTORE) {
		want = 1;
	} else if (mode == NDIS_FORCE) {
		want = force_k;
	} else {
		get_rate(rate);
		want = choose_k(*rate);
		printf("Startup test would take about %lu ms with the current setting",
		       loop_ms(cur.k, *rate));
		if (loop_ms(cur.k, *rate) < RISKY_MS)
			printf(" -\nshort enough to risk the black-screen freeze");
		printf(".\n");
		printf("Best for this computer: ");
		describe_k(want);
		printf(", about %lu ms.\n", loop_ms(want, *rate));
		if (want == ks[NKS - 1] && loop_ms(want, *rate) < TARGET_MS)
			printf("Note: this computer is faster than WFWFIX can fully "
			       "allow for,\nbut the patch's zero check still prevents "
			       "the freeze.\n");
	}

	if (want == cur.k) {
		printf("No change needed.\n");
		return EX_OK;
	}
	if (mode == NDIS_CHECK) {
		printf("Run WFWFIX NDIS without /C to change it.\n");
		return EX_NO;
	}

	printf("\nThis will change NDIS.386 from ");
	describe_k(cur.k);
	printf(" to ");
	describe_k(want);
	printf(".\n");
	if (!ask("Continue?")) {
		printf("Nothing changed.\n");
		return EX_NO;
	}

	if (ensure_backup(path, offset, &cur, backup) != 0) {
		printf("Nothing changed.\n");
		return EX_ERR;
	}
	write_readme();

	if (set_k(path, offset, &cur, want) != 0) {
		printf("ERROR: writing %s failed. If Windows won't start, restore the\n"
		       "original from DOS:  COPY %s %s\n", path, backup, path);
		return EX_ERR;
	}
	if (want == 1)
		printf("Done. NDIS.386 has its original timing back.\n");
	else
		printf("Done. NDIS.386 is patched for this computer.\n");
	return EX_OK;
}
