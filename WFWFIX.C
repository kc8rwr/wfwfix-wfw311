/*
 * WFWFIX.C - fixes for Windows for Workgroups 3.11 on fast PCs and in
 * virtual machines: menu, command line and shared helpers.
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
 * The fixes:
 *   NDIS  NDIS.386 startup freeze (black screen after the logo)  NDIS.C
 *   FPU   floating-point errors crash programs in WIN87EM.DLL    FPU.C
 *         (W87FIX.386 VxD, carried inside this program, plus a
 *         small WIN87EM.DLL patch)
 *
 * Build (Open Watcom), see Makefile / BUILD.BAT:
 *   wcl -bt=dos -ms -os -fe=WFWFIX.EXE WFWFIX.C NDIS.C FPU.C
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <conio.h>
#include <dos.h>
#include <i86.h>
#include <io.h>
#include <direct.h>
#include "WFWFIX.H"

int  g_yes = 0;
char g_windir[PATHLEN] = "";

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

int windows_running(void)
{
	union REGS r;
	r.x.ax = 0x1600;                /* enhanced-mode Windows check */
	int86(0x2F, &r, &r);
	return r.h.al != 0x00 && r.h.al != 0x80;
}

int file_exists(const char *path)
{
	return access(path, 0) == 0;
}

long file_size(const char *path)
{
	struct find_t ff;
	if (_dos_findfirst(path, _A_NORMAL | _A_RDONLY | _A_HIDDEN | _A_SYSTEM |
			   _A_ARCH, &ff) != 0)
		return -1;
	return (long)ff.size;
}

const char *base_name(const char *path)
{
	const char *p = path, *s;
	for (s = path; *s; s++)
		if (*s == '\\' || *s == '/' || *s == ':')
			p = s + 1;
	return p;
}

char *trim(char *s)
{
	char *e;
	while (*s && isspace((unsigned char)*s))
		s++;
	e = s + strlen(s);
	while (e > s && isspace((unsigned char)e[-1]))
		*--e = '\0';
	return s;
}

int copy_file(const char *src, const char *dst)
{
	static unsigned char buf[BUF_SIZE];
	FILE *in, *out;
	size_t n;
	int ok = 1;

	in = fopen(src, "rb");
	if (!in)
		return -1;
	out = fopen(dst, "wb");
	if (!out) {
		fclose(in);
		return -1;
	}
	while ((n = fread(buf, 1, sizeof buf, in)) > 0)
		if (fwrite(buf, 1, n, out) != n) {
			ok = 0;
			break;
		}
	if (ferror(in))
		ok = 0;
	fclose(in);
	if (fclose(out) != 0)
		ok = 0;
	if (!ok)
		remove(dst);
	return ok ? 0 : -1;
}

void backup_dir(char *dir)
{
	sprintf(dir, "%c:%s", g_windir[0], BAK_SUBDIR);
}

int make_backup_dir(void)
{
	char dir[PATHLEN];

	sprintf(dir, "%c:\\BAK", g_windir[0]);
	mkdir(dir);                     /* fine if it already exists */
	backup_dir(dir);
	mkdir(dir);
	return file_exists(dir) ? 0 : -1;
}

int ask(const char *question)
{
	int k;

	if (g_yes)
		return 1;
	printf("%s (Y/N) ", question);
	fflush(stdout);
	do
		k = toupper(getch());
	while (k != 'Y' && k != 'N' && k != 27 && k != 3);
	printf("%c\n", k == 'Y' ? 'Y' : 'N');
	return k == 'Y';
}

unsigned long crc32(unsigned long crc, const unsigned char *p, unsigned n)
{
	int i;

	crc = ~crc;
	while (n--) {
		crc ^= *p++;
		for (i = 0; i < 8; i++)
			crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1)));
	}
	return ~crc;
}

int rewrite_text(const char *path, line_fn fn, void *ctx)
{
	static char line[512];
	char tmp[PATHLEN], bak[PATHLEN];
	char *dot;
	FILE *in, *out;
	int changed = 0, cont = 0, ok = 1, nl;
	size_t l;

	strcpy(tmp, path);
	dot = strrchr(tmp, '.');
	if (dot && dot > base_name(tmp))
		strcpy(dot, ".$$$");
	else
		strcat(tmp, ".$$$");

	in = fopen(path, "r");
	if (!in)
		return -1;
	out = fopen(tmp, "w");
	if (!out) {
		fclose(in);
		return -1;
	}
	while (fgets(line, sizeof line, in)) {
		l = strlen(line);
		nl = l && line[l - 1] == '\n';
		if (nl)
			line[--l] = '\0';
		if (cont || (!nl && !feof(in))) {
			/* part of a line too long to look at: copy it as is */
			fputs(line, out);
			if (nl)
				fputc('\n', out);
			cont = !nl;
			continue;
		}
		if (fn(out, line, ctx))
			changed = 1;
	}
	if (ferror(in) || ferror(out))
		ok = 0;
	fclose(in);
	if (fclose(out) != 0)
		ok = 0;
	if (!ok || !changed) {
		remove(tmp);
		return ok ? 0 : -1;
	}

	/* keep the previous version, then swap the new one in */
	if (make_backup_dir() == 0) {
		backup_dir(bak);
		strcat(bak, "\\");
		strcat(bak, base_name(path));
		copy_file(path, bak);
	}
	if (remove(path) != 0) {
		remove(tmp);
		return -1;
	}
	if (rename(tmp, path) != 0) {
		printf("ERROR: could not rename %s to %s - do that by hand!\n",
		       tmp, path);
		return -1;
	}
	return 1;
}

void write_readme(void)
{
	char dir[PATHLEN], path[PATHLEN];
	FILE *f;

	backup_dir(dir);
	sprintf(path, "%s\\README.TXT", dir);
	f = fopen(path, "w");           /* text mode: CR/LF line endings */
	if (!f) {
		printf("Warning: could not write %s\n", path);
		return;
	}
	fprintf(f,
"WFWFIX backup - what this folder is\n"
"===================================\n"
"\n"
"This folder was made by WFWFIX.EXE, which fixes problems Windows for\n"
"Workgroups 3.11 has on fast computers and in virtual machines. It\n"
"keeps copies of the files WFWFIX changed:\n"
"\n"
"  NDIS.386      the original network driver, saved before WFWFIX\n"
"                first changed it (NDISFIX 1.x kept it in \\BAK\\NDISFIX)\n"
"  WIN87EM.DLL   the original floating-point support library\n"
"  SYSTEM.INI    SYSTEM.INI as it was before WFWFIX last changed it\n"
"  AUTOEXEC.BAT  AUTOEXEC.BAT as it was before WFWFIX last changed it\n"
"\n"
"Not every file is here; only the ones WFWFIX has changed.\n"
"\n"
"The NDIS.386 fix\n"
"----------------\n"
"When Windows starts, NDIS.386 does a quick speed test of the computer.\n"
"On fast computers and in virtual machines that test finishes too fast\n"
"to measure, and Windows can freeze on a black screen just after the\n"
"startup logo. WFWFIX makes the test run longer. On genuine old\n"
"hardware the patched driver still works but Windows starts more\n"
"slowly; if you move this installation to an old PC, restore it.\n"
"\n"
"The FPU error fix\n"
"-----------------\n"
"Some CPUs and VirtualBox lose part of the FPU's record of the last\n"
"floating-point instruction, and WIN87EM.DLL crashes (a GPF in\n"
"WIN87EM) when a program has a floating-point error. WFWFIX installs\n"
"W87FIX.386 in %s\\SYSTEM, adds device=W87FIX.386 to [386Enh] in\n"
"SYSTEM.INI and patches WIN87EM.DLL to use what W87FIX.386 recovers.\n"
"\n"
"How to change or undo things\n"
"----------------------------\n"
"Easiest: exit Windows to DOS and run WFWFIX, which has a menu. Or:\n"
"\n"
"  WFWFIX NDIS /R     put NDIS.386 back to the original\n"
"  WFWFIX FPU /R      remove the FPU error fix\n"
"\n"
"By hand, from DOS (not a DOS box inside Windows):\n"
"\n"
"  COPY %s\\NDIS.386 %s\\SYSTEM\n"
"  COPY %s\\WIN87EM.DLL %s\\SYSTEM\n"
"\n"
"and for the FPU fix also remove the device=W87FIX.386 line from\n"
"[386Enh] in %s\\SYSTEM.INI.\n",
		g_windir, dir, g_windir, dir, g_windir, g_windir);
	fclose(f);
}

/* ------------------------------------------------------------------ */
/* Finding Windows                                                     */
/* ------------------------------------------------------------------ */

static int has_win(const char *dir)
{
	char p[PATHLEN];
	if (strlen(dir) > PATHLEN - 10)
		return 0;
	sprintf(p, "%s%sWIN.COM", dir, dir[strlen(dir) - 1] == '\\' ? "" : "\\");
	return file_exists(p);
}

/* /W:dir, else %WINDIR% (set inside Windows), else the PATH entry that
   has WIN.COM, else C:\WINDOWS */
static void find_windir(void)
{
	char tmp[PATHLEN];
	char *env, *path, *p, *e;
	size_t l;

	if (!g_windir[0]) {
		env = getenv("WINDIR");
		if (env && strlen(env) < PATHLEN)
			strcpy(g_windir, env);
	}
	if (!g_windir[0] && (env = getenv("PATH")) != NULL && strlen(env) < 512) {
		path = strdup(env);
		for (p = path; p && *p && !g_windir[0]; p = e) {
			e = strchr(p, ';');
			if (e)
				*e++ = '\0';
			if (*p && strlen(p) < PATHLEN && has_win(p))
				strcpy(g_windir, p);
		}
		free(path);
	}
	if (!g_windir[0])
		strcpy(g_windir, "C:\\WINDOWS");
	if (_fullpath(tmp, g_windir, PATHLEN))
		strcpy(g_windir, tmp);
	strupr(g_windir);
	l = strlen(g_windir);
	if (l > 3 && g_windir[l - 1] == '\\')
		g_windir[l - 1] = '\0';
}

/* ------------------------------------------------------------------ */
/* Menu                                                                */
/* ------------------------------------------------------------------ */

static void show_status(const char *ndis, unsigned long *rate)
{
	printf("Windows:  %s%s\n\n", g_windir,
	       has_win(g_windir) ? "" : "  (WIN.COM not found here! Use /W:dir)");
	printf(" NDIS.386 startup freeze fix\n");
	ndis_status(ndis, rate);
	printf(" FPU error fix (W87FIX.386 + WIN87EM.DLL patch)\n");
	fpu_status();
}

static int menu(void)
{
	char ndis[PATHLEN];
	unsigned long rate = 0;
	int k, inst;

	ndis_default_path(ndis);
	for (;;) {
		show_status(ndis, &rate);
		inst = fpu_installed();
		printf("\n"
		       " 1  Set NDIS.386 for this computer\n"
		       " 2  Put back the original NDIS.386\n"
		       " 3  %s the FPU error fix\n"
		       " 4  Remove the FPU error fix\n"
		       " 5  Do both 1 and 3\n"
		       " T  FPU test details\n"
		       " Q  Quit\n"
		       "\nChoose: ", inst == 0 ? "Install" : "Install or repair");
		fflush(stdout);
		k = toupper(getch());
		if (k == 0)                     /* function key: ignore */
			getch();
		printf("%c\n", isprint(k) ? k : ' ');
		switch (k) {
		case '1': ndis_run(ndis, NDIS_AUTO, 0, &rate); break;
		case '2': ndis_run(ndis, NDIS_RESTORE, 0, &rate); break;
		case '3': fpu_run(FPU_INSTALL); break;
		case '4': fpu_run(FPU_REMOVE); break;
		case '5':
			ndis_run(ndis, NDIS_AUTO, 0, &rate);
			fpu_run(FPU_INSTALL);
			break;
		case 'T': fpu_test(); break;
		case 'Q': case 27: case 3:
			return EX_OK;
		default:
			continue;
		}
		printf("\nPress a key for the menu...");
		fflush(stdout);
		if (getch() == 0)
			getch();
		printf("\n\n");
	}
}

/* ------------------------------------------------------------------ */
/* Command line                                                        */
/* ------------------------------------------------------------------ */

static void usage(void)
{
	printf(
"Usage:  WFWFIX [/W:dir]                   menu\n"
"        WFWFIX [/W:dir] /S                status of both fixes\n"
"        WFWFIX /T                         FPU test: is the FPU fix needed?\n"
"        WFWFIX NDIS [/C | /R | /K:n] [/Y] [path\\NDIS.386]\n"
"        WFWFIX FPU [/C | /R] [/Y] [/W:dir]\n"
"\n"
"  NDIS  NDIS.386 startup freeze: measure this computer and set the\n"
"        driver to suit it. /C check only, /R restore the original,\n"
"        /K:n use multiplier n (1 2 4 5 8 10 20 25 40 50 100 125 200\n"
"        250 500 1000) instead of measuring.\n"
"  FPU   floating-point error fix: install W87FIX.386 and patch\n"
"        WIN87EM.DLL. /C check only, /R remove it.\n"
"  /Y    don't ask before changing files\n"
"  /W    the Windows directory (default: found from PATH, or C:\\WINDOWS)\n"
"\n"
"Copies of changed files are kept in \\BAK\\WFWFIX on the Windows drive.\n"
"Run it from DOS, not from a DOS box inside Windows.\n");
}

int main(int argc, char **argv)
{
	char ndis[PATHLEN] = "";
	int what = 0;                   /* 0 menu, 'N' NDIS, 'F' FPU, 'S', 'T' */
	int check = 0, restore = 0, i;
	unsigned force_k = 0;
	unsigned long rate = 0;

	printf("WFWFIX " VERSION " - fixes for Windows for Workgroups 3.11 "
	       "on fast PCs and VMs\n\n");

	for (i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (a[0] == '/' || a[0] == '-') {
			switch (toupper((unsigned char)a[1])) {
			case 'C': check = 1; break;
			case 'R': restore = 1; break;
			case 'Y': g_yes = 1; break;
			case 'S': what = 'S'; break;
			case 'T': what = 'T'; break;
			case 'W':
				if ((a[2] != ':' && a[2] != '=') || !a[3] ||
				    strlen(a + 3) >= PATHLEN - 24) {
					usage();
					return EX_USAGE;
				}
				strcpy(g_windir, a + 3);
				break;
			case 'K':
				if ((a[2] == ':' || a[2] == '=') &&
				    isdigit((unsigned char)a[3]))
					force_k = (unsigned)atoi(a + 3);
				if (!ndis_valid_k(force_k)) {
					printf("/K needs a multiplier that divides 1000: "
					       "1 2 4 5 8 10 20 25 40 50 100 125 200 250 500 1000\n");
					return EX_USAGE;
				}
				break;
			default:
				usage();
				return a[1] == '?' ? EX_OK : EX_USAGE;
			}
		} else if (!what && stricmp(a, "NDIS") == 0) {
			what = 'N';
		} else if (!what && stricmp(a, "FPU") == 0) {
			what = 'F';
		} else if (what == 'N' && !ndis[0] && strlen(a) < PATHLEN) {
			strcpy(ndis, a);
		} else {
			usage();
			return EX_USAGE;
		}
	}
	if (check + restore + (force_k != 0) > 1 ||
	    (force_k && what != 'N') ||
	    ((check || restore) && what != 'N' && what != 'F')) {
		usage();
		return EX_USAGE;
	}

	find_windir();
	if (what == 'N') {
		if (!ndis[0])
			ndis_default_path(ndis);
		strupr(ndis);
	}

	if (what == 'T')
		return fpu_test();
	if (what == 'S') {
		ndis_default_path(ndis);
		show_status(ndis, &rate);
		return EX_OK;
	}
	if (!check && windows_running()) {
		if (what == 0) {
			ndis_default_path(ndis);
			show_status(ndis, &rate);
			printf("\n");
		}
		printf("Windows is running. Exit Windows and run WFWFIX from the DOS\n"
		       "prompt to change anything: Windows has these files in use.\n");
		return EX_USAGE;
	}
	switch (what) {
	case 'N':
		return ndis_run(ndis, check ? NDIS_CHECK : restore ? NDIS_RESTORE :
				force_k ? NDIS_FORCE : NDIS_AUTO, force_k, &rate);
	case 'F':
		return fpu_run(check ? FPU_CHECK : restore ? FPU_REMOVE : FPU_INSTALL);
	default:
		return menu();
	}
}
