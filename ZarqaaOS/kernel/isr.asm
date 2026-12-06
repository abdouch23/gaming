; Zarqaa OS 0.1 - Interrupt Service Routine Stubs
; Creator: Abdelhak Chabbi

[BITS 64]

extern isr_handler
extern sched_post_switch

%macro ISR_NOERRCODE 1
global isr_stub_%1
isr_stub_%1:
    push 0
    push %1
    jmp isr_common_stub
%endmacro

%macro ISR_ERRCODE 1
global isr_stub_%1
isr_stub_%1:
    push %1
    jmp isr_common_stub
%endmacro

isr_common_stub:
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    ; Save the interrupted context's SSE/x87 state below the register frame.
    ; Layout: base = (frame - 544) & -16; [base] = magic, [base+16] = FXSAVE
    ; image. The same address is recomputed from whichever frame the handler
    ; returns, so a task switch also switches XMM state. A frame without the
    ; magic (a brand-new task's hand-built frame) keeps the current XMM state.
    mov rax, rsp
    sub rsp, 544
    and rsp, -16
    mov rcx, 0x5A58534156454421
    mov [rsp], rcx
    fxsave [rsp + 16]

    mov rdi, rax
    cld ; Clear direction flag as per AMD64 ABI
    call isr_handler

    lea rdx, [rax - 544]
    and rdx, -16
    mov rcx, 0x5A58534156454421
    cmp [rdx], rcx
    jne .no_fx_restore
    fxrstor [rdx + 16]
.no_fx_restore:
    mov rsp, rax
    ; now off the old stack: let the scheduler release the task we left
    call sched_post_switch

    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax

    add rsp, 16
    iretq

ISR_NOERRCODE 0
ISR_NOERRCODE 1
ISR_NOERRCODE 2
ISR_NOERRCODE 3
ISR_NOERRCODE 4
ISR_NOERRCODE 5
ISR_NOERRCODE 6
ISR_NOERRCODE 7
ISR_ERRCODE 8
ISR_NOERRCODE 9
ISR_ERRCODE 10
ISR_ERRCODE 11
ISR_ERRCODE 12
ISR_ERRCODE 13
ISR_ERRCODE 14
ISR_NOERRCODE 15
ISR_NOERRCODE 16
ISR_ERRCODE 17
ISR_NOERRCODE 18
ISR_NOERRCODE 19
ISR_NOERRCODE 20
ISR_ERRCODE 21
ISR_NOERRCODE 22
ISR_NOERRCODE 23
ISR_NOERRCODE 24
ISR_NOERRCODE 25
ISR_NOERRCODE 26
ISR_NOERRCODE 27
ISR_NOERRCODE 28
ISR_ERRCODE 29
ISR_ERRCODE 30
ISR_NOERRCODE 31

ISR_NOERRCODE 32
ISR_NOERRCODE 33
ISR_NOERRCODE 34
ISR_NOERRCODE 35
ISR_NOERRCODE 36
ISR_NOERRCODE 37
ISR_NOERRCODE 38
ISR_NOERRCODE 39
ISR_NOERRCODE 40
ISR_NOERRCODE 41
ISR_NOERRCODE 42
ISR_NOERRCODE 43
ISR_NOERRCODE 44
ISR_NOERRCODE 45
ISR_NOERRCODE 46
ISR_NOERRCODE 47

; Per-CPU scheduler tick (LAPIC timer)
ISR_NOERRCODE 48

; Syscall Interrupt
ISR_NOERRCODE 128

; TLB Shootdown Interrupt
ISR_NOERRCODE 253

; PCI MSI / MSI-X vectors (MSI_VECTOR_BASE..+31, see kernel/msi.c)
ISR_NOERRCODE 64
ISR_NOERRCODE 65
ISR_NOERRCODE 66
ISR_NOERRCODE 67
ISR_NOERRCODE 68
ISR_NOERRCODE 69
ISR_NOERRCODE 70
ISR_NOERRCODE 71
ISR_NOERRCODE 72
ISR_NOERRCODE 73
ISR_NOERRCODE 74
ISR_NOERRCODE 75
ISR_NOERRCODE 76
ISR_NOERRCODE 77
ISR_NOERRCODE 78
ISR_NOERRCODE 79
ISR_NOERRCODE 80
ISR_NOERRCODE 81
ISR_NOERRCODE 82
ISR_NOERRCODE 83
ISR_NOERRCODE 84
ISR_NOERRCODE 85
ISR_NOERRCODE 86
ISR_NOERRCODE 87
ISR_NOERRCODE 88
ISR_NOERRCODE 89
ISR_NOERRCODE 90
ISR_NOERRCODE 91
ISR_NOERRCODE 92
ISR_NOERRCODE 93
ISR_NOERRCODE 94
ISR_NOERRCODE 95

global isr_msi_stub_table
isr_msi_stub_table:
    dq isr_stub_64, isr_stub_65, isr_stub_66, isr_stub_67
    dq isr_stub_68, isr_stub_69, isr_stub_70, isr_stub_71
    dq isr_stub_72, isr_stub_73, isr_stub_74, isr_stub_75
    dq isr_stub_76, isr_stub_77, isr_stub_78, isr_stub_79
    dq isr_stub_80, isr_stub_81, isr_stub_82, isr_stub_83
    dq isr_stub_84, isr_stub_85, isr_stub_86, isr_stub_87
    dq isr_stub_88, isr_stub_89, isr_stub_90, isr_stub_91
    dq isr_stub_92, isr_stub_93, isr_stub_94, isr_stub_95

; Spurious Interrupt (LAPIC SVR vector - must exist to prevent crash)
ISR_NOERRCODE 255
