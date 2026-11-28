# Build WFWFIX.EXE with Open Watcom and NASM, cross-compiling from Linux
# (or another Unix). Needs wcl and wlink on the PATH, WATCOM set, nasm,
# and a host C compiler for the two small build tools. INCLUDE defaults
# to $(WATCOM)/h. In DOS itself, use BUILD.BAT instead.
#
#   vxd/W87FIX.ASM --nasm/wlink/LEFIX--> vxd/W87FIX.386
#                  --BIN2C-->            W87DATA.H (embedded in WFWFIX.EXE)

INCLUDE = $(WATCOM)/h
export INCLUDE
HOSTCC ?= cc
NASM ?= nasm

SRC = WFWFIX.C NDIS.C FPU.C

all: WFWFIX.EXE test/FPUTEST.COM

WFWFIX.EXE: $(SRC) WFWFIX.H W87DATA.H
	wcl -q -bt=dos -ms -os -wx -fe=WFWFIX.EXE $(SRC)

W87DATA.H: vxd/W87FIX.386 tools/bin2c
	tools/bin2c vxd/W87FIX.386 W87DATA.H w87fix_386

vxd/W87FIX.386: vxd/W87FIX.ASM vxd/W87FIX.LNK tools/lefix
	cd vxd && $(NASM) -f obj -o W87FIX.OBJ W87FIX.ASM && wlink @W87FIX.LNK
	tools/lefix vxd/W87FIX.386

test/FPUTEST.COM: test/FPUTEST.ASM
	$(NASM) -f bin -o $@ test/FPUTEST.ASM

tools/lefix: tools/LEFIX.C
	$(HOSTCC) -O2 -o $@ tools/LEFIX.C

tools/bin2c: tools/BIN2C.C
	$(HOSTCC) -O2 -o $@ tools/BIN2C.C

clean:
	rm -f WFWFIX.EXE *.o *.obj *.err W87DATA.H tools/lefix tools/bin2c \
		vxd/W87FIX.386 vxd/W87FIX.OBJ vxd/*.err test/FPUTEST.COM

.PHONY: all clean
