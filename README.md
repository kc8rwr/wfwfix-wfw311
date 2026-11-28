# WFWFIX for Windows for Workgroups 3.11

A DOS tool that fixes two problems **Windows for Workgroups 3.11** has on
fast CPUs and in virtual machines. You can apply either fix, or both, from
a menu:

- **NDIS.386 startup freeze:** Windows freezes on a black screen just
  after the startup logo. The fix is tuned to the computer it runs on.
- **FPU errors crash programs in WIN87EM.DLL:** a program that hits a
  floating-point error dies with a GPF in `WIN87EM.DLL`. Netscape does
  this all the time. WFWFIX installs a small VxD, `W87FIX.386`, which it
  carries inside itself, and patches `WIN87EM.DLL` to use it.

WFWFIX was called NDISFIX up to version 1.2, when it only had the first
fix.

## Usage

Exit Windows (or press F8 at boot and skip `WIN`), then run WFWFIX from
the DOS prompt:

```
WFWFIX
```

It finds Windows, shows the state of both fixes (and whether this computer
needs them), and offers a menu:

```
 1  Set NDIS.386 for this computer
 2  Put back the original NDIS.386
 3  Install the FPU error fix
 4  Remove the FPU error fix
 5  Do both 1 and 3
 T  FPU test details
 Q  Quit
```

Each choice shows what it will change and asks first. For scripts, the same
things are available from the command line:

```
WFWFIX [/W:dir]                    menu
WFWFIX [/W:dir] /S                 status of both fixes
WFWFIX /T                          FPU test: is the FPU fix needed?
WFWFIX NDIS [/C | /R | /K:n] [/Y] [path\NDIS.386]
WFWFIX FPU [/C | /R] [/Y] [/W:dir]

  NDIS  measure this computer and set NDIS.386 to suit it
        /C check only, /R restore the original timing,
        /K:n use multiplier n (n divides 1000) instead of measuring
  FPU   install the FPU error fix; /C check only, /R remove it
  /Y    don't ask before changing files
  /W    the Windows directory
```

WFWFIX looks for Windows in `%WINDIR%`, then in the `PATH` directory that
has `WIN.COM`, then in `C:\WINDOWS`; use `/W:dir` if yours is elsewhere. It
refuses to change anything while Windows is running.

### Backups

Copies of everything WFWFIX changes go to `\BAK\WFWFIX` on the Windows
drive, with a `README.TXT` explaining them and how to restore by hand:

- `NDIS.386` and `WIN87EM.DLL`: the originals, saved before the first
  change. If a file was already patched by another tool, the backup of
  `NDIS.386` still gets Microsoft's original code. A backup made by NDISFIX
  1.x in `\BAK\NDISFIX` is still used.
- `SYSTEM.INI` and `AUTOEXEC.BAT`: the version from just before WFWFIX
  last changed them.

### Exit codes

| Code | Meaning |
| --- | --- |
| 0 | Done, or no change needed |
| 1 | Check only (`/C`) found a change to make, `/T` found the FPU fix is needed, or the user answered N |
| 2 | Unknown file version, file not found, or a write error |
| 3 | Bad options, or Windows is running |

## The NDIS.386 startup freeze

With networking enabled, WfW 3.11 can freeze on a black screen right after
the startup logo. It doesn't happen every time: often a reset or two gets it
going, so it looks like flaky hardware or a VM that needs to "warm up".
Starting Windows with `win /n` (no network) avoids it.

The cause is in Microsoft's network driver, `NDIS.386`. At startup it
measures how fast the CPU runs an empty loop, by timing 1,048,576 loop
passes against a millisecond clock and dividing by the result. On a modern
CPU the loop finishes in under a millisecond, the measured time is 0, the
divide faults, and Windows halts without a message.

You need this fix if you run WfW 3.11 **with networking** on a fast PC or
in a VM (VirtualBox, VMware, QEMU and so on). Plain Windows 3.1, or WfW
without networking, never loads `NDIS.386` and isn't affected.

### How it works

WFWFIX finds the calibration routine by its instruction sequence rather
than by fixed offsets, and changes nothing unless it finds exactly one copy.

It multiplies the loop count by **k** and divides the routine's "× 1000"
step by k. The loop then runs long enough to measure, and both values
NDIS stores keep their exact meaning: the measured microseconds for
1,048,576 loops, which NDIS's delay routine divides by for waits of 17 µs
to 10 ms, and the loops per microsecond. k is chosen from the numbers that
divide 1000 (1, 2, 4, 5, 8, 10, 20, 25, 40, 50, 100, 125, 200, 250, 500,
1000). WFWFIX times the same kind of loop on the current computer and
picks the smallest k that gives the loop at least 20 ms. k = 1 is
Microsoft's original code.

From k = 8 up, the multiplier fits a shorter instruction, and the bytes
saved hold a check that turns an elapsed time of 0 into 1, so the divide
can never fault, however fast computers get.

Only the first 21 bytes of the 39-byte routine change. The instruction that
holds a relocated address is never moved.

### Moving to different hardware

Run WFWFIX again after moving an installation to another computer. On a
faster machine it raises the setting if needed. On a genuine 386, 486 or
early Pentium it puts back Microsoft's original timing, because there the
patched driver still works but makes Windows take several seconds longer
to start.

### patcher9x

[patcher9x](https://github.com/JHRobotics/patcher9x) fixes this bug too,
along with several Windows 95/98/Me bugs, and can patch the compressed
`NDIS.38_` on install disks. Its WfW patch uses a fixed 100× multiplier
with the same zero check; the zero check in WFWFIX follows its example.

WFWFIX adds tuning to the machine and restoring the original timing on
slow hardware. It recognises a driver patched by patcher9x, so you can
re-tune or restore one with WFWFIX.

## FPU errors crash programs in WIN87EM.DLL

When a Windows program causes a floating-point error (a divide by zero, an
invalid operation, and so on, with that exception unmasked), the program
dies with a general protection fault in `WIN87EM.DLL`. Netscape Navigator
hits this constantly. The usual workaround, Microsoft's `HIDE87.COM`, hides
the FPU from Windows so everything runs on the slow software emulator.

### The cause

When the FPU reports an error, `WIN87EM.DLL` reads the FPU's record of the
faulting instruction, its code segment and offset (FCS:FIP), and the
operand's segment and offset (FDS:FOO). It then loads FCS to look at the
instruction. But the segments come back as 0, so loading them faults:

- Intel CPUs since Haswell don't store the FPU segments in protected
  mode; they always write 0 (they say so with CPUID leaf 7, EBX bit 13,
  "FCS/FDS deprecated"). A VM runs on the host CPU, so the guest gets
  this too.
- VirtualBox also saves and restores the guest's FPU in 64-bit format,
  which has no room for the segments.

Real 386/486/Pentium hardware isn't affected.

### The fix

`W87FIX.386` is a VxD loaded by `device=W87FIX.386` in the `[386Enh]`
section of `SYSTEM.INI`. It:

- switches the CPU to report FPU errors as exception 16 the moment they
  happen (CR0.NE), instead of through IRQ 13, which needs hardware a VM
  doesn't really have;
- works out the lost segments: the code segment is checked against the
  opcode the FPU recorded; the data segment comes from the instruction's
  prefix or its default segment;
- for DOS programs in a DOS box, puts the repaired values back in the FPU
  and passes the error on as IRQ 13, as they expect;
- for Windows programs, leaves the repaired values at `0040:00F0` and
  passes the error on to `WIN87EM.DLL`, then clears the error when the
  handler retries the instruction.

VirtualBox may zero the FPU's segments again before `WIN87EM.DLL` reads
them, so `WIN87EM.DLL` gets a 60-byte patch: in the two places it reads a
segment, it takes the value from `0040:00F0` when the FPU's is 0. Without
`W87FIX.386` nothing is written there, so the patched DLL behaves like the
original. WFWFIX recognises only the WfW 3.11 `WIN87EM.DLL` (12,800 bytes)
and changes nothing if yours is different. Removing the fix undoes the
patch in place, with the backup as a fallback.

Windows looks for a VxD in the Windows directory before `SYSTEM`, so a
copy of `W87FIX.386` left in `C:\WINDOWS` (from installing by hand, say)
would be loaded instead of the one WFWFIX installs. WFWFIX moves such a
copy to `\BAK\WFWFIX\W87FIX.OLD`, and replaces `device=` lines that point
at another copy with a single `device=W87FIX.386`.

### Is it needed here?

WFWFIX tests before installing, and `WFWFIX /T` shows the details:

- it reads the CPUID bit above;
- it runs an FPU instruction at a known address, keeps the VM busy for
  about three seconds, and checks that the FPU's record of the instruction
  still has its segment. If the segment is missing at the very first
  check, the cause is the CPU itself (with DOS in V86 mode, under EMM386
  or similar, the CPU's protected-mode behaviour reaches DOS programs
  too); if it goes missing later, it was dropped when the VM was switched
  out;
- it notes whether this is VirtualBox and whether DOS runs in V86 mode.

It reports the fix as needed, not needed, or "can't tell"; you can install
it either way. `HIDE87` doesn't hide anything from this test: it only
changes what the BIOS reports, and the FPU still works underneath.

### HIDE87

With `HIDE87` loaded, Windows doesn't use the FPU, so the fix would never be
used. If `AUTOEXEC.BAT` runs `HIDE87` before `WIN`, WFWFIX offers to move it
to just after `WIN`, where it still covers DOS programs once you leave
Windows. If `SHOW87.COM` is next to it, WFWFIX also puts `SHOW87` just
before `WIN`:

```
REM [WFWFIX] LH C:\DOS\HIDE87.COM
REM [WFWFIX+] next line added by WFWFIX
C:\DOS\SHOW87.COM
WIN
REM [WFWFIX+] next line added by WFWFIX
LH C:\DOS\HIDE87.COM
```

The `REM [WFWFIX]` lines let "remove" put `AUTOEXEC.BAT` back as it was. If
you exit to DOS and type `WIN` again, `HIDE87` is still loaded; run
`SHOW87` first.

`W87FIX.386` only works while Windows runs. If the test finds that DOS
programs outside Windows are affected too and you don't have `HIDE87`,
WFWFIX suggests getting it and loading it after `WIN`.

### Checking it works

Run `FPUTEST.COM` (from the releases, or built from `test/FPUTEST.ASM`) in
a DOS box inside Windows. It causes a divide by zero with that exception
unmasked and reports whether the IRQ 13 handler was called, as DOS programs
expect:

```
FPUTEST: 1/0 with divide-by-zero unmasked...
IRQ13 (INT 75h) handler WAS called.
FPU status word in handler: B084
```

The status word should have bits 2 (zero divide) and 7 (error summary)
set. Run it only in a DOS box: W87FIX.386 is what makes it work.

### Debug log

`W87FIX.386` can log what it does to a serial port. Add `W87FIXLog=n` under
`[386Enh]` in `SYSTEM.INI`, where n is the COM port (1 to 4). In
VirtualBox, set that serial port to "Raw File" to capture the log. It's off
by default (0); please include a log with bug reports.

## Building

WFWFIX is C for [Open Watcom](https://github.com/open-watcom/open-watcom-v2),
and the VxD is assembled with [NASM](https://www.nasm.us/). The build
assembles `vxd/W87FIX.ASM`, links it with `wlink`, fixes up the result with
`tools/LEFIX` (like fixlink, so Windows 3.1 will load a VxD linked by
`wlink`), turns it into `W87DATA.H` with `tools/BIN2C`, and compiles
`WFWFIX.C`, `NDIS.C` and `FPU.C` into `WFWFIX.EXE` with the VxD inside.

From Linux, with Open Watcom set up, NASM and a host C compiler:

```
make
```

In DOS, after running Open Watcom's `OWSETENV.BAT`, with `NASM.EXE` on the
`PATH`:

```
BUILD
```

Prebuilt `WFWFIX.EXE` files, `W87FIX.386` on its own and `FPUTEST.COM`
are attached to the [releases](../../releases). WFWFIX installs the VxD itself, so you only
need `W87FIX.386` separately to install by hand.

## Testing and limitations

NDIS fix: tested on the `NDIS.386` from a WfW 3.11 VirtualBox VM (27,846
bytes, the size of Microsoft's 1994 and 1995 network updates), which froze
at startup before the fix and boots reliably after it. Patching,
re-tuning, restoring, backups, and files patched by patcher9x were also
tested in DOSBox at various speeds. Other builds of `NDIS.386`, such as the
original 1993 release or other language editions, haven't been tested. If
their calibration routine differs, WFWFIX reports an unknown build and
leaves the file alone.

FPU fix: tested in a WfW 3.11 VirtualBox VM, with Netscape browsing,
Calmira as the shell, and a DOS test program causing FPU errors in a DOS
box. Installing, removing, the `SYSTEM.INI` and `AUTOEXEC.BAT` changes and
the `WIN87EM.DLL` patch were also tested in DOSBox. The fix hasn't been
tried in other hypervisors, or in standard mode.

The "Windows is running" check hasn't been tested inside a real Windows
DOS box; don't rely on it as the only safeguard.

## Notes

WFWFIX contains no Microsoft code. You patch your own copies of
`NDIS.386` and `WIN87EM.DLL`; please don't redistribute patched copies.

Running WfW directly on a modern PC through its CSM (legacy BIOS) mode
rather than in a VM? You may also need
[CREGFIX](https://github.com/mintsuki/cregfix), which cleans up CPU
registers that some modern firmware leaves set.

The code was written with Claude (Anthropic) and reviewed and tested by
the author.

## Licence

GNU General Public License, version 3 or later. See [LICENSE](LICENSE).
