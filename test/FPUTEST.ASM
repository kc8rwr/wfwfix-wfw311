; FPUTEST.COM - test for the WFWFIX FPU error fix: cause an unmasked x87
; divide-by-zero and report whether the IRQ13 (INT 75h) handler is called,
; as DOS programs expect. Run it in a DOS box under Windows with W87FIX.386
; loaded: it should report the handler WAS called and a status word with
; bits 2 (zero divide) and 7 (error summary) set, e.g. B084.
;
; Copyright (C) 2026 Leif Burrow
; GPL-3.0-or-later; see LICENSE.
;
; Build:  nasm -f bin -o FPUTEST.COM FPUTEST.ASM
	org 100h
	mov dx, m_start
	call print
	; hook INT 75h
	mov ax, 3575h
	int 21h
	mov [old75], bx
	mov [old75+2], es
	mov dx, int75
	mov ax, 2575h
	int 21h
	; unmasked divide by zero
	fninit
	fstcw [cw]
	and word [cw], 0FFFBh   ; clear ZM
	fldcw [cw]
	fld1
	fldz
	fdivp st1, st0          ; 1/0 -> ZE pending
	mov cx, 0FFFFh
.spin:  loop .spin              ; give a late IRQ13 time to arrive (legacy path)
	fwait                   ; NE=1: #MF here
	mov cx, 0FFFFh
.spin2: loop .spin2
	fninit
	; restore INT 75h
	push ds
	lds dx, [old75]
	mov ax, 2575h
	int 21h
	pop ds
	mov dx, m_no
	cmp byte [hit], 0
	je .r
	mov dx, m_yes
.r:     call print
	mov dx, m_sw
	call print
	mov ax, [sw]
	call phex
	mov dx, m_crlf
	call print
	mov ax, 4C00h
	int 21h

int75:  push ax
	push ds
	push cs
	pop ds
	fnstsw [sw]
	fnclex
	mov byte [hit], 1
	mov al, 20h
	out 0A0h, al
	out 20h, al
	pop ds
	pop ax
	iret

print:  mov ah, 9
	int 21h
	ret
phex:   mov cx, 4
.l:     rol ax, 4
	push ax
	and al, 0Fh
	add al, '0'
	cmp al, '9'
	jbe .p
	add al, 7
.p:     mov dl, al
	mov ah, 2
	int 21h
	pop ax
	loop .l
	ret

m_start: db 'FPUTEST: 1/0 with divide-by-zero unmasked...',13,10,'$'
m_yes:   db 'IRQ13 (INT 75h) handler WAS called.',13,10,'$'
m_no:    db 'IRQ13 (INT 75h) handler was NOT called.',13,10,'$'
m_sw:    db 'FPU status word in handler: $'
m_crlf:  db 13,10,'$'
cw:      dw 0
sw:      dw 0
hit:     db 0
old75:   dd 0
