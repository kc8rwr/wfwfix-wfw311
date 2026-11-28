; W87FIX.386 - x87 error fix for Windows 3.1x 386 enhanced mode in VirtualBox
;
; Copyright (C) 2026 Leif Burrow
;
; This program is free software: you can redistribute it and/or modify
; it under the terms of the GNU General Public License as published by
; the Free Software Foundation, either version 3 of the License, or
; (at your option) any later version.
;
; This program is distributed in the hope that it will be useful,
; but WITHOUT ANY WARRANTY; without even the implied warranty of
; MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
; GNU General Public License for more details.
;
; You should have received a copy of the GNU General Public License
; along with this program.  If not, see <https://www.gnu.org/licenses/>.
;
; The problem
; -----------
; When VirtualBox saves and restores the guest's FPU state it loses the
; FPU's code and data selectors (FCS and FDS read back as 0). WIN87EM.DLL's
; floating-point error handler loads FCS:FIP to look at the faulting
; instruction, gets selector 0, and the program dies with a GPF in
; WIN87EM. Errors also arrive as FERR/IRQ13, which needs IGNNE# hardware.
;
; What this VxD does
; ------------------
; - Sets CR0.NE so x87 errors arrive as exception 10h (#MF) at the moment
;   they happen, instead of through IRQ13.
; - V86 mode (DOS boxes): hooks IDT gate 10h; an x87 error is routed
;   through VMM's fault-0 path, the selectors are repaired from the
;   client's CS and the instruction's segment, and the error is passed
;   to the VM as INT 75h (IRQ13), as DOS programs expect.
; - Windows programs: hooks the System VM's protected-mode INT 10h vector,
;   tells a #MF apart from a software INT 10h, repairs FCS/FDS (verifying
;   the candidate CS against the FPU's opcode, or building a private
;   selector that points at a copy of the opcode), writes the repaired
;   values to 0040:00F0 ('W8', FCS, FDS, FIP, FOO, count) for the patched
;   WIN87EM.DLL, and jumps to WIN87EM's INT 75h handler. When the handler
;   retries the instruction, the pending error is cleared as IGNNE# would.
;
; SYSTEM.INI, [386Enh]:
;   device=W87FIX.386
;   W87FIXLog=n      optional: debug log to COMn (1-4), default 0 = off
	bits 32

%macro VMMCall 1
	int 20h
	dd 00010000h + %1
%endmacro
Get_Cur_VM_Handle   equ 01h
Set_Global_Time_Out equ 3Ch
Get_Sys_VM_Handle   equ 03h
Allocate_PM_Call_Back equ 0Ch
Set_PM_Int_Vector   equ 45h
Simulate_Far_Jmp    equ 49h
Simulate_Iret       equ 47h
_Allocate_LDT_Selector equ 78h
_SetDescriptor      equ 7Ch
Get_V86_Int_Vector  equ 42h
Get_PM_Int_Vector   equ 44h
Map_Flat            equ 1Ch
Simulate_Int        equ 46h
Hook_V86_Fault      equ 7Fh
Hook_PM_Fault       equ 80h
Get_Profile_Decimal_Int equ 0ABh

; Client_Reg_Struc offsets (EBP)
Client_EIP    equ 24h
Client_ESP    equ 30h
Client_CS     equ 28h
Client_EFlags equ 2Ch
Client_SS     equ 34h
Client_ES     equ 38h
Client_DS     equ 3Ch
Client_FS     equ 40h
Client_GS     equ 44h

; 32-bit protected-mode FNSTENV image
ENV_SW   equ 04h
ENV_FIP  equ 0Ch
ENV_FCS  equ 10h
ENV_FOP  equ 12h
ENV_FOO  equ 14h
ENV_FOS  equ 18h

segment _LTEXT public class=CODE use32 align=16

global W87FIX_DDB
W87FIX_DDB:
	dd 0                    ; DDB_Next
	dw 030Ah                ; DDB_SDK_Version (3.10)
	dw 0                    ; DDB_Req_Device_Number (undefined)
	db 1, 0                 ; version 1.0
	dw 0                    ; DDB_Flags
	db 'W87FIX  '           ; DDB_Name
	dd 80000000h            ; DDB_Init_Order (undefined: after VMCPD)
	dd Control              ; DDB_Control_Proc
	dd 0, 0, 0, 0, 0, 0, 0  ; API procs, API CS:IPs, ref data, service table

old_pm:   dd 0
old_v86:  dd 0
hooked:   dd 0
nlog:     dd 0
last_cs:  dd 0
last_eip: dd 0
repeat:   dd 0
idt10:    dd 0                  ; linear address of IDT gate 10h
orig10:   dd 0                  ; original gate 10h target
gate0:    dd 0                  ; VMM's gate 0 (#DE) target
fpu_flag: dd 0
jmptgt:   dd 0
cb10:     dd 0                  ; our PM callback, seg:off (hi:lo)
old10s:   dd 0                  ; previous PM INT 10h vector selector
old10o:   dd 0                  ; ... offset
fr_ip:    dd 0
fr_cs:    dd 0
npm:      dd 0
arm_cs:   dd 0                  ; IGNNE# emulation: where we last handed an error to WIN87EM
arm_ip:   dd -1
syn_sel:  dd 0                  ; private LDT selector aimed at the opcode bytes we write
pm_ok:    dd 0                  ; System VM has started protected mode
idt_seen: dd 0, 0, 0, 0       ; IDT bases already hooked
orig10s:  dd 0, 0, 0, 0       ; per-IDT original gate 10h target
gate0s:   dd 0, 0, 0, 0       ; per-IDT gate 0 (#DE) target
nf0:      dd 0
logport:  dd 0                  ; debug log UART base, 0 = logging off

Control:
	cmp eax, 0              ; Sys_Critical_Init
	je .init
	cmp eax, 5              ; System_Exit
	je .exit
	cmp eax, 6              ; Sys_Critical_Exit
	je .exit
	cmp eax, 15h            ; Begin_PM_App
	jne .n16
	push ebx
	push eax
	mov eax, ebx
	VMMCall Get_Sys_VM_Handle
	cmp eax, ebx
	pop eax
	pop ebx
	jne .other
	mov dword [pm_ok], 1
	push esi
	mov esi, s_bpm
	call puts
	pop esi
	clc
	ret
.n16:   cmp eax, 16h            ; End_PM_App
	jne .n2
	push eax
	mov eax, ebx
	push ebx
	VMMCall Get_Sys_VM_Handle
	cmp eax, ebx
	pop ebx
	pop eax
	jne .other
	mov dword [pm_ok], 0
	clc
	ret
.n2:    cmp eax, 2              ; Init_Complete
	jne .other
	pushad
	mov esi, s_ic
	call puts
	call nl
	call arm_tick
	popad
	clc
	ret
.other: clc
	ret
.init:
	xor eax, eax            ; W87FIXLog=n: log to COMn
	xor esi, esi            ; [386Enh]
	mov edi, s_logkey
	VMMCall Get_Profile_Decimal_Int
	cmp eax, 4
	ja .nolog
	movzx eax, word [comports+eax*2]
	mov [logport], eax
.nolog:
	xor eax, eax            ; fault 0 (#DE): our #MF traffic is routed through it
	mov esi, MF_PM
	VMMCall Hook_PM_Fault
	jc .done
	mov [old_pm], esi
	xor eax, eax
	mov esi, MF_V86
	VMMCall Hook_V86_Fault
	jc .done
	mov [old_v86], esi
	xor edx, edx
	mov esi, PMInt10
	VMMCall Allocate_PM_Call_Back
	jc .nocb
	mov [cb10], eax
.nocb:  mov esi, s_sci
	call patch_idt
	mov dword [hooked], 1
	mov eax, cr0
	or eax, 20h             ; CR0.NE: report x87 errors as #MF
	mov cr0, eax
	call log_init
.done:  clc                     ; never refuse to load: worst case, legacy path
	ret
.exit:
	cmp dword [hooked], 0
	je .done
	mov dword [hooked], 0
	mov eax, cr0
	and eax, ~20h           ; back to IRQ13 reporting for plain DOS
	mov cr0, eax
	mov edx, [idt10]
	mov eax, [orig10]
	pushfd
	cli
	mov [edx], ax
	shr eax, 16
	mov [edx+6], ax
	popfd
	clc
	ret

; Read the active IDT, log it, and hook gate 10h if it isn't ours yet. ESI = label.
patch_idt:
	pushad
	sub esp, 8
	sidt [esp]
	mov ebx, [esp+2]        ; IDT base (linear)
	add esp, 8
	; already handled this IDT?
	mov edi, idt_seen
	mov ecx, 4
.seen:  cmp [edi], ebx
	je .q
	cmp dword [edi], 0
	je .new
	add edi, 4
	loop .seen
	jmp .q                  ; table full
.new:   mov [edi], ebx
	call puts
	mov esi, s_base
	call puts
	mov eax, ebx
	call hex8
	call log_gates
	lea edx, [ebx+10h*8]
	mov al, [edx+5]
	and al, 0Eh
	cmp al, 0Eh             ; 32-bit interrupt (E) or trap (F) gate only
	je .is32
	mov esi, s_not32
	call puts
	jmp .q
.is32:  movzx eax, word [edx+6]
	shl eax, 16
	mov ax, [edx]
	cmp eax, Raw10
	je .already
	cmp dword [orig10], 0
	je .first
	cmp [orig10], eax
	je .first
	push esi
	mov esi, s_diff10
	call puts
	pop esi
.first: mov [orig10], eax
	mov [idt10], edx
	movzx eax, word [ebx+0*8+6]
	shl eax, 16
	mov ax, [ebx+0*8]
	mov [gate0], eax
	mov ecx, edi
	sub ecx, idt_seen       ; index*4
	mov eax, [orig10]
	mov [orig10s+ecx], eax
	mov eax, [gate0]
	mov [gate0s+ecx], eax
	mov eax, Raw10
	pushfd
	cli
	mov [edx], ax
	shr eax, 16
	mov [edx+6], ax
	popfd
	mov esi, s_patched
	call puts
	jmp short .q
.already:
	mov esi, s_already
	call puts
.q:     popad
	ret

arm_tick:
	mov eax, 1000           ; ms
	xor edx, edx
	mov esi, Tick
	VMMCall Set_Global_Time_Out
	ret

; Heartbeat: keep the System VM's protected-mode INT 10h vector pointed at us.
Tick:   pushad
	cmp dword [cb10], 0
	je .rearm
	cmp dword [pm_ok], 0
	je .rearm
	VMMCall Get_Sys_VM_Handle       ; EBX = System VM
	cmp dword [syn_sel], 0
	jne .havesel
	mov edx, [ebx+4]                ; descriptor: base = 0040:00FC in this VM, limit 3, data RW DPL3
	add edx, 4FCh
	mov eax, edx
	shl eax, 16
	or eax, 3                       ; low dword: base[15:0] limit[15:0]
	mov ecx, edx
	and ecx, 0FF000000h
	or ecx, 0F200h
	shr edx, 16
	and edx, 0FFh
	or ecx, edx                     ; high dword
	push 0                          ; flags
	push 1                          ; count
	push eax                        ; low dword
	push ecx                        ; high dword
	push ebx                        ; VM
	VMMCall _Allocate_LDT_Selector
	add esp, 20
	and eax, 0FFFFh
	mov [syn_sel], eax
	mov esi, s_synsel
	call puts
	call hex4
	call nl
.havesel:
	mov eax, 10h
	VMMCall Get_PM_Int_Vector       ; CX:EDX
	mov eax, [cb10]
	shr eax, 16
	cmp cx, ax
	jne .hook
	mov eax, [cb10]
	and eax, 0FFFFh
	cmp edx, eax
	je .rearm
.hook:  movzx ecx, cx
	mov [old10s], ecx
	mov [old10o], edx
	mov esi, s_pmhook
	call puts
	mov eax, ecx
	call hex4
	mov al, ':'
	call putc
	mov eax, edx
	call hex8
	mov esi, s_pmnew
	call puts
	mov eax, [cb10]
	call hex8
	call nl
	mov eax, [cb10]
	movzx edx, ax
	shr eax, 16
	mov ecx, eax
	mov eax, 10h
	VMMCall Set_PM_Int_Vector       ; CX:EDX
.rearm: call arm_tick
	popad
	ret

; Build the synthetic code selector: writes "ESC modrm" for FOP at 0040:00FC and sets
; syn_sel's base so that syn_sel:FIP points there. Env image at [ESP+4]. Out: AX, CF.
synth_cs:
	pushad
	lea esi, [esp+32+4]
	mov ecx, [syn_sel]
	test ecx, ecx
	jz .fail
	mov edi, [ebx+4]
	add edi, 4FCh                   ; linear address of 0040:00FC
	mov ax, [esi+ENV_FOP]
	and ax, 7FFh
	xchg al, ah
	or al, 0D8h
	mov [edi], ax                   ; ESC byte, then modrm
	mov edx, edi
	sub edx, [esi+ENV_FIP]          ; base = target - FIP
	mov eax, [esi+ENV_FIP]
	add eax, 3                      ; limit
	push eax
	push edx
	mov ebp, eax                    ; limit (ebp restored by popad)
	mov eax, edx
	shl eax, 16
	mov ax, bp                      ; low dword
	mov edi, edx
	and edi, 0FF000000h
	mov ecx, ebp
	and ecx, 0F0000h
	or edi, ecx
	or edi, 0F200h
	shr edx, 16
	and edx, 0FFh
	or edi, edx                     ; high dword
	add esp, 8
	push 0                          ; flags
	push eax                        ; low dword
	push edi                        ; high dword
	push ebx                        ; VM
	push dword [syn_sel]            ; selector
	VMMCall _SetDescriptor
	add esp, 20
	popad
	mov eax, [syn_sel]
	push esi
	mov esi, s_synuse
	call puts
	pop esi
	clc
	ret
.fail:  popad
	stc
	ret

; CF clear if selector AX contains, at the FPU's FIP, an x87 instruction matching FOP.
; Uses the env image the caller keeps at [ESP+4] (just above our return address).
verify_cs:
	pushad
	lea esi, [esp+32+4]             ; caller's env image
	movzx eax, ax
	test eax, eax
	jz .bad
	verr ax
	jnz .bad
	lsl ecx, eax
	jnz .bad
	sub ecx, 10
	jb .bad
	cmp ecx, [esi+ENV_FIP]
	jb .bad
	mov dx, [ebp+Client_CS]         ; borrow Client_CS for Map_Flat
	push edx
	mov [ebp+Client_CS], ax
	mov ax, (Client_CS << 8) | 0FFh
	VMMCall Map_Flat
	pop edx
	mov [ebp+Client_CS], dx
	cmp eax, -1
	je .bad
	add eax, [esi+ENV_FIP]
	mov ecx, 8
.scan:  mov dl, [eax]
	cmp dl, 0D8h
	jb .nx
	cmp dl, 0DFh
	jbe .esc
.nx:    inc eax
	loop .scan
	jmp .bad
.esc:   mov dh, dl
	and dh, 7
	mov dl, [eax+1]
	mov cx, [esi+ENV_FOP]
	and cx, 7FFh
	cmp dx, cx
	jne .bad
	popad
	clc
	ret
.bad:   popad
	stc
	ret

; Record the repaired pointers in the VM's BIOS inter-application area (0040:00F0).
; ESI -> env image, EBX = VM. Layout: 'W8', FCS, FDS, FIP, FOO, sequence.
ICA_MAGIC equ 3857h
write_ica:
	push eax
	push edi
	mov edi, [ebx+4]                ; CB_High_Linear
	add edi, 4F0h
	mov ax, [esi+ENV_FCS]
	mov [edi+2], ax
	mov ax, [esi+ENV_FOS]
	mov [edi+4], ax
	mov ax, [esi+ENV_FIP]
	mov [edi+6], ax
	mov ax, [esi+ENV_FOO]
	mov [edi+8], ax
	inc word [edi+0Ah]
	mov word [edi], ICA_MAGIC
	pop edi
	pop eax
	ret

; ---- System VM protected-mode INT 10h: software video call or a #MF? ----
; EBX = VM, EBP = client. The interrupt frame (IP, CS, FLAGS) is on the client stack.
PMInt10:
	pushad
	mov ax, (Client_SS << 8) | Client_ESP
	VMMCall Map_Flat
	cmp eax, -1
	je .chain
	movzx ecx, word [eax]           ; return IP
	movzx edx, word [eax+2]         ; return CS
	mov [fr_ip], ecx
	mov [fr_cs], edx
	mov eax, cr0
	test al, 8                      ; FPU not owned -> not an x87 error
	jnz .chain
	fnstsw ax
	test al, 80h                    ; error pending?
	jz .chain
	; a software INT 10h returns just past "CD 10"
	mov [ebp+Client_CS], dx         ; temporary: lets Map_Flat/decode use the frame CS
	mov [ebp+Client_EIP], ecx
	movzx eax, dx
	lsl esi, eax
	jnz .chain
	cmp ecx, 2
	jb .x87
	cmp esi, ecx
	jb .chain
	mov ax, (Client_CS << 8) | 0FFh
	VMMCall Map_Flat
	cmp eax, -1
	je .chain
	add eax, [fr_ip]
	cmp word [eax-2], 10CDh
	je .chain
.x87:   inc dword [npm]
	; IGNNE# emulation: the instruction we just handed to WIN87EM is being retried
	mov eax, [fr_cs]
	cmp eax, [arm_cs]
	jne .fresh
	mov eax, [fr_ip]
	cmp eax, [arm_ip]
	jne .fresh
	mov dword [arm_ip], -1
	mov esi, s_ignne
	call puts
	fnclex                          ; let it proceed, as IGNNE# would
	VMMCall Simulate_Iret           ; resume at the faulting instruction
	popad
	ret
.fresh: mov dword [arm_ip], -1
	sub esp, 32
	fnstenv [esp]
	mov esi, esp
	call log_before
	cmp word [esp+ENV_FCS], 0
	jne .fcs_ok
	; candidate 1: the CS where #MF fired
	mov eax, [fr_cs]
	call verify_cs
	jnc .setcs
	; candidate 2: the CS of the next interrupt frame (e.g. an emulated FWAIT via INT 3Dh)
	mov ax, (Client_SS << 8) | Client_ESP
	VMMCall Map_Flat
	cmp eax, -1
	je .cs1
	movzx eax, word [eax+8]
	call verify_cs
	jnc .setcs
.cs1:   call synth_cs                   ; neither verified: aim our own selector at the opcode
	jnc .setcs
	mov eax, [fr_cs]                ; last resort
.setcs: mov [esp+ENV_FCS], ax
	mov [ebp+Client_CS], ax         ; decode_seg works from this CS
.fcs_ok:
	cmp word [esp+ENV_FOS], 0
	jne .fos_ok
	cmp byte [esp+ENV_FOP], 0C0h
	jae .fos_ok
	mov esi, esp
	call decode_seg
	mov [esp+ENV_FOS], ax
.fos_ok:
	mov esi, esp
	call log_after
	call write_ica                  ; durable copy: VirtualBox will zero the FPU's selectors again
	fnclex
	fldenv [esp]
	add esp, 32
	mov eax, [fr_cs]
	mov [arm_cs], eax
	mov eax, [fr_ip]
	mov [arm_ip], eax
	mov eax, 75h                    ; hand over to the VM's IRQ13 handler (WIN87EM)
	VMMCall Get_PM_Int_Vector       ; CX:EDX
	VMMCall Simulate_Far_Jmp        ; same frame returns to the faulting instruction
	popad
	ret
.chain: mov ecx, [old10s]
	mov edx, [old10o]
	VMMCall Simulate_Far_Jmp
	popad
	ret

; Raw IDT gate 10h: hardware #MF and software INT 10h both arrive here. From V86
; mode the data segment registers are zero, so everything goes through SS.
Raw10:  push eax
	pushfd
	push ecx
	sub esp, 8
	sidt [esp]
	mov eax, [esp+2]
	add esp, 8
	xor ecx, ecx
.find:  cmp [ss:idt_seen+ecx], eax
	je .found
	add ecx, 4
	cmp ecx, 16
	jb .find
	xor ecx, ecx            ; unknown IDT (shouldn't happen): use the first
.found: mov eax, cr0
	test al, 8              ; CR0.TS: FPU not owned -> can't be an x87 error
	jnz .orig
	fnstsw ax
	test al, 80h            ; error summary: an x87 error is pending
	jz .orig
	mov eax, [ss:gate0s+ecx]
	mov [ss:jmptgt], eax
	pop ecx
	popfd
	pop eax
	mov dword [ss:fpu_flag], 1
	jmp dword [ss:jmptgt]   ; masquerade as #DE through VMM's fault path
.orig:  mov eax, [ss:orig10s+ecx]
	mov [ss:jmptgt], eax
	pop ecx
	popfd
	pop eax
	jmp dword [ss:jmptgt]

MF_PM:  push dword [old_pm]
	jmp short MF_common
MF_V86: push dword [old_v86]
MF_common:
	push esi
	mov esi, s_f0
	cmp dword [nf0], 24
	jae .nolog
	inc dword [nf0]
	call puts
.nolog: pop esi
	cmp dword [fpu_flag], 0
	jne .ours
	cmp dword [esp], 0      ; genuine divide error: previous handler
	je .de_default
	ret
.de_default:
	add esp, 4
	push eax
	xor eax, eax
	VMMCall Simulate_Int
	pop eax
	ret
.ours:  mov dword [fpu_flag], 0
	pushad
	sub esp, 32
	fnstenv [esp]
	test byte [esp+ENV_SW], 80h     ; error summary: a real x87 error pending?
	jz .not_fpu
	; loop breaker: same CS:EIP faulting repeatedly -> drop the error
	movzx eax, word [ebp+Client_CS]
	mov edx, [ebp+Client_EIP]
	cmp eax, [last_cs]
	jne .newsite
	cmp edx, [last_eip]
	jne .newsite
	inc dword [repeat]
	cmp dword [repeat], 8
	jb .logit
	mov esi, s_loop
	call puts
	mov dword [repeat], 0
	fnclex
	fldenv [esp]
	fnclex                  ; error dropped
	add esp, 32
	popad
	add esp, 4
	ret
.newsite:
	mov [last_cs], eax
	mov [last_eip], edx
	mov dword [repeat], 0
.logit: mov esi, esp
	call log_before
	cmp word [esp+ENV_FCS], 0
	jne .fcs_ok
	mov ax, [ebp+Client_CS]
	mov [esp+ENV_FCS], ax
.fcs_ok:
	cmp word [esp+ENV_FOS], 0
	jne .fos_ok
	cmp byte [esp+ENV_FOP], 0C0h    ; modrm: register operand -> no data pointer
	jae .fos_ok
	mov esi, esp
	call decode_seg
	mov [esp+ENV_FOS], ax
.fos_ok:
	mov esi, esp
	call log_after
	fnclex                  ; avoid tripping the pending error in ring 0
	fldenv [esp]            ; repaired environment, error still pending
	add esp, 32
	popad
	add esp, 4              ; drop saved old handler
	push eax
	mov eax, 75h            ; deliver as IRQ13
	VMMCall Simulate_Int
	pop eax
	ret
.not_fpu:
	push esi
	mov esi, s_notfpu
	call puts
	pop esi
	fldenv [esp]
	add esp, 32
	popad
	cmp dword [esp], 0
	je .soft
	ret                     ; jump to previous handler (address on stack)
.soft:  add esp, 4
	push eax
	mov eax, 10h
	VMMCall Simulate_Int
	pop eax
	ret

; In: ESI -> env image, EBP -> client regs. Out: AX = selector/segment for the operand.
decode_seg:
	push ebx
	push ecx
	push edx
	push edi
	; default segment from modrm (16-bit addressing): BP-based -> SS, else DS
	movzx ecx, byte [esi+ENV_FOP]
	mov edx, ecx
	and edx, 7              ; rm
	mov bl, cl
	shr bl, 6               ; mod
	mov di, Client_DS
	cmp edx, 2
	je .ss
	cmp edx, 3
	je .ss
	cmp edx, 6
	jne .gotdef
	cmp bl, 0
	je .gotdef
.ss:    mov di, Client_SS
.gotdef:
	mov bx, di              ; remember the modrm default
	; locate the instruction bytes at client CS:FIP
	test dword [ebp+Client_EFlags], 20000h  ; V86 mode?
	jnz .v86
	movzx eax, word [ebp+Client_CS]
	lsl ecx, eax
	jnz .default
	sub ecx, 10
	jb .default
	cmp ecx, [esi+ENV_FIP]
	jb .default
.v86:   mov ax, (Client_CS << 8) | 0FFh
	VMMCall Map_Flat
	cmp eax, -1
	je .default
	movzx ecx, word [esi+ENV_FIP]
	test dword [ebp+Client_EFlags], 20000h
	jnz .add
	mov ecx, [esi+ENV_FIP]
.add:   add eax, ecx
	mov ecx, 8
.scan:  mov dl, [eax]
	cmp dl, 26h
	jne .n1
	mov di, Client_ES
.n1:    cmp dl, 2Eh
	jne .n2
	mov di, Client_CS
.n2:    cmp dl, 36h
	jne .n3
	mov di, Client_SS
.n3:    cmp dl, 3Eh
	jne .n4
	mov di, Client_DS
.n4:    cmp dl, 64h
	jne .n5
	mov di, Client_FS
.n5:    cmp dl, 65h
	jne .n6
	mov di, Client_GS
.n6:    cmp dl, 0D8h
	jb .next
	cmp dl, 0DFh
	jbe .esc
.next:  inc eax
	loop .scan
	jmp .default
.esc:   mov dh, dl              ; verify against the FPU's recorded opcode
	and dh, 7
	mov dl, [eax+1]
	mov cx, [esi+ENV_FOP]
	and cx, 7FFh
	cmp dx, cx
	je .use
.default:
	mov di, bx              ; unverified: fall back to the modrm default
.use:   movzx edi, di
	mov ax, [ebp+edi]
	pop edi
	pop edx
	pop ecx
	pop ebx
	ret

; ---------------- serial logging (COM2, polled) ----------------
putc:   ; AL = char
	cmp dword [logport], 0
	je .r
	push edx
	push eax
	mov edx, [logport]
	add edx, 5
.w:     in al, dx
	test al, 20h
	jz .w
	pop eax
	mov edx, [logport]
	out dx, al
	pop edx
.r:     ret
puts:   ; ESI -> zero-terminated string
	cmp dword [logport], 0
	je .r
	push eax
	push esi
.l:     lodsb
	test al, al
	jz .e
	call putc
	jmp .l
.e:     pop esi
	pop eax
.r:     ret
hex:    ; EAX = value, ECX = number of low hex digits to print
	push eax
	push ecx
	push edx
	mov edx, eax
	push ecx
	mov eax, ecx
	mov ecx, 8
	sub ecx, eax
	shl ecx, 2
	shl edx, cl             ; drop the digits we don't print
	pop ecx
.d:     rol edx, 4
	mov al, dl
	and al, 0Fh
	add al, '0'
	cmp al, '9'
	jbe .p
	add al, 7
.p:     call putc
	loop .d
	pop edx
	pop ecx
	pop eax
	ret
hex4:   push ecx
	mov ecx, 4
	call hex
	pop ecx
	ret
hex8:   push ecx
	mov ecx, 8
	call hex
	pop ecx
	ret
sp_:    push eax
	mov al, ' '
	call putc
	pop eax
	ret
nl:     push eax
	mov al, 13
	call putc
	mov al, 10
	call putc
	pop eax
	ret
log_init:
	pushad
	mov esi, s_init
	call puts
	mov eax, cr0
	call hex8
	call nl
	popad
	ret
log_gates:      ; EBX = IDT base
	pushad
	mov esi, s_g0
	call puts
	lea esi, [ebx+0*8]
	call dump_gate
	mov esi, s_g10
	call puts
	lea esi, [ebx+10h*8]
	call dump_gate
	call nl
	popad
	ret
dump_gate:      ; ESI -> gate: sel:offset attr
	movzx eax, word [esi+2]
	call hex4
	mov al, ':'
	call putc
	movzx eax, word [esi+6]
	shl eax, 16
	mov ax, [esi]
	call hex8
	call sp_
	movzx eax, byte [esi+5]
	push ecx
	mov ecx, 2
	call hex
	pop ecx
	ret
log_vectors:
	pushad
	mov esi, s_pmvec
	call puts
	mov eax, 75h
	VMMCall Get_PM_Int_Vector
	movzx eax, cx
	call hex4
	mov al, ':'
	call putc
	mov eax, edx
	call hex8
	mov esi, s_v86vec
	call puts
	mov eax, 75h
	VMMCall Get_V86_Int_Vector
	movzx eax, cx
	call hex4
	mov al, ':'
	call putc
	mov eax, edx
	call hex4
	call nl
	popad
	ret
log_before:     ; ESI -> env, EBP -> client
	pushad
	inc dword [nlog]
	cmp dword [nlog], 64
	ja .q
	mov esi, s_mf
	call puts
	mov eax, [nlog]
	call hex4
	mov esi, s_at
	call puts
	movzx eax, word [ebp+Client_CS]
	call hex4
	mov al, ':'
	call putc
	mov eax, [ebp+Client_EIP]
	call hex8
	test dword [ebp+Client_EFlags], 20000h
	jz .pm
	mov esi, s_v86
	call puts
.pm:    mov esi, s_cr0
	call puts
	mov eax, cr0
	call hex8
	call nl
	cmp dword [nlog], 4
	ja .nov
	call log_vectors
.nov:   mov esi, s_env
	call puts
	popad
	pushad
	call dump_env
	call nl
.q:     popad
	ret
log_after:
	pushad
	cmp dword [nlog], 64
	ja .q
	push esi
	mov esi, s_fix
	call puts
	pop esi
	call dump_env
	call nl
.q:     popad
	ret
dump_env:       ; ESI -> env: CW SW FCS:FIP FOP FOS:FOO
	movzx eax, word [esi+0]
	call hex4
	call sp_
	movzx eax, word [esi+ENV_SW]
	call hex4
	call sp_
	movzx eax, word [esi+ENV_FCS]
	call hex4
	mov al, ':'
	call putc
	mov eax, [esi+ENV_FIP]
	call hex8
	call sp_
	movzx eax, word [esi+ENV_FOP]
	and eax, 7FFh
	call hex4
	call sp_
	movzx eax, word [esi+ENV_FOS]
	call hex4
	mov al, ':'
	call putc
	mov eax, [esi+ENV_FOO]
	call hex8
	ret

s_logkey: db 'W87FIXLog',0
comports: dw 0, 3F8h, 2F8h, 3E8h, 2E8h
s_f0:     db 'fault0 hook entered',13,10,0
s_g0:     db ' 00=',0
s_g10:    db ' 10=',0
s_init:   db 13,10,'W87FIX 1.0 hooked, CR0=',0
s_ic:     db 'Init_Complete',0
s_sci:    db 13,10,'Sys_Critical_Init',0
s_synsel: db 'synthetic opcode selector allocated: ',0
s_synuse: db '  code segment unrecoverable: synthetic selector used for the opcode',13,10,0
s_ignne:  db '  retry of handled instruction: IGNNE# emulated, flags cleared',13,10,0
s_bpm:    db 'Begin_PM_App (System VM)',13,10,0
s_pmhook: db 'System VM PM INT 10h: old=',0
s_pmnew:  db ' -> W87FIX callback ',0
s_not32:  db '  gate 10h is not a 32-bit gate, left alone',13,10,0
s_diff10: db '  WARNING: this IDT has a different gate 10h target',13,10,0
s_base:   db ' IDT base=',0
s_patched: db '  gate 10h hooked',13,10,0
s_already: db '  gate 10h already ours',13,10,0
s_pmvec:  db 'INT75 PM=',0
s_v86vec: db ' V86=',0
s_mf:     db '#MF ',0
s_at:     db ' at ',0
s_v86:    db ' V86',0
s_cr0:    db ' CR0=',0
s_env:    db '  env CW SW FCS:FIP FOP FOS:FOO = ',0
s_fix:    db '  fix ',0
s_loop:   db '  LOOP: same CS:EIP 8x, error dropped',13,10,0
s_notfpu: db '#MF hook: no x87 error pending, passed on',13,10,0
