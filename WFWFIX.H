/*
 * WFWFIX.H - shared declarations for WFWFIX.EXE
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
 */

#ifndef WFWFIX_H
#define WFWFIX_H

#include <stdio.h>

#define VERSION     "2.0"
#define PATHLEN     128
#define BUF_SIZE    4096
#define BAK_SUBDIR  "\\BAK\\WFWFIX"
#define OLD_BAK     "\\BAK\\NDISFIX"     /* where NDISFIX 1.x kept its backup */

/* exit codes */
#define EX_OK       0   /* done, or nothing needed */
#define EX_NO       1   /* declined, or /C found something to do */
#define EX_ERR      2   /* file missing, unknown version, write error */
#define EX_USAGE    3   /* bad command line, or Windows is running */

/* ---- WFWFIX.C: shared helpers ---- */
extern int  g_yes;                  /* /Y: don't ask */
extern char g_windir[PATHLEN];      /* Windows directory, no trailing \ */

int  windows_running(void);
int  file_exists(const char *path);
const char *base_name(const char *path);
int  copy_file(const char *src, const char *dst);
long file_size(const char *path);
void backup_dir(char *dir);         /* X:\BAK\WFWFIX on the Windows drive */
int  make_backup_dir(void);
void write_readme(void);
int  ask(const char *question);     /* Y/N; always yes with /Y */
unsigned long crc32(unsigned long crc, const unsigned char *p, unsigned n);

/* Rewrite a text file line by line. fn() gets each line without its
   newline, writes what should replace it to out, and returns nonzero if
   it changed anything. If nothing changed the file is left alone;
   otherwise the old file is first copied to the backup folder. Returns
   1 changed, 0 unchanged, -1 error. */
typedef int (*line_fn)(FILE *out, char *line, void *ctx);
int  rewrite_text(const char *path, line_fn fn, void *ctx);
char *trim(char *s);

/* ---- NDIS.C: NDIS.386 startup freeze ---- */
#define NDIS_AUTO       0   /* measure, set what suits this machine */
#define NDIS_CHECK      1
#define NDIS_RESTORE    2
#define NDIS_FORCE      3

void ndis_default_path(char *path);
void ndis_status(const char *path, unsigned long *rate);
int  ndis_run(const char *path, int mode, unsigned force_k, unsigned long *rate);
int  ndis_valid_k(unsigned long k);

/* ---- FPU.C: W87FIX.386 + WIN87EM.DLL ---- */
#define FPU_CHECK       1
#define FPU_INSTALL     2
#define FPU_REMOVE      3

void fpu_status(void);
int  fpu_installed(void);           /* 1 fully, 0 not at all, -1 partly */
int  fpu_recommended(void);       /* 1 yes, 0 no, -1 can't tell */
int  fpu_test(void);              /* WFWFIX /T */
int  fpu_run(int mode);

#endif
