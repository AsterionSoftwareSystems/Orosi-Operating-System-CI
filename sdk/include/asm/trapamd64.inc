/*
 * PROJECT:     ReactOS SDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ASM macros for x64 trap handling
 * COPYRIGHT:   Copyright 2011-2024 Timo Kreuzer (timo.kreuzer@reactos.org)
 */

/*
 * Speculation control site: a marked 7-byte nop whose address goes into the .spsites table.
 * KiApplySpeculationPolicy rewrites the listed sites at boot when a policy asks for them;
 * the last byte names the kind (see KSPEC_SITE_* in ntoskrnl/ke/specctrl.c).
 */
#ifdef _USE_ML
MACRO(SPEC_SITE, Kind)
    LOCAL SpecSite
SpecSite:
    db 0Fh, 1Fh, 80h, 4Ch, 4Eh, 54h, Kind
SPSITES SEGMENT READONLY ALIGN(4) ALIAS(".spsites") 'CONST'
    DD IMAGEREL SpecSite
SPSITES ENDS
ENDM
#else
MACRO(SPEC_SITE, Kind)
.Lspsite\@:
    .byte 0x0F, 0x1F, 0x80, 0x4C, 0x4E, 0x54, Kind
    .pushsection .spsites, "dr"
    .p2align 2
    .rva .Lspsite\@
    .popsection
ENDM
#endif

#ifdef _USE_ML

MACRO(ASSERT_TRAP_FRAME_INTS_ENABLED, Register)
#if DBG
    LOCAL IntsAreEnabled
    test dword ptr [Register + KTRAP_FRAME_EFlags], HEX(200)
    jnz IntsAreEnabled
    int HEX(2C)
IntsAreEnabled:
#endif
ENDM

MACRO(ASSERT_TRAP_FRAME_IRQL_VALID, Register)
#if DBG
    LOCAL IrqlIsValid
    mov rax, cr8
    cmp byte ptr [Register + KTRAP_FRAME_PreviousIrql], al
    je IrqlIsValid
    int HEX(2C)
IrqlIsValid:
#endif
ENDM

MACRO(ASSERT_IRQL_PASSIVE)
#if DBG
    LOCAL IrqlIsPassive
    mov rax, cr8
    test rax, rax
    jz IrqlIsPassive
    int HEX(2C)
IrqlIsPassive:
#endif
ENDM

// Checks for user APCs and delivers them if necessary.
// Clobbers all volatile registers except rax.
MACRO(HANDLE_USER_APCS, ThreadReg, TrapFrame)
    LOCAL NoUserApcPending
    /* Check for pending user APC */
    cmp byte ptr [ThreadReg + ThApcState + AsUserApcPending], 0
    jz NoUserApcPending
    lea rcx, [TrapFrame]
    call KiInitiateUserApc
NoUserApcPending:
ENDM

// Pico threads keep their user FS base in ETHREAD. Clobbers rax, rcx and rdx.
MACRO(RESTORE_PICO_FS_BASE)
    LOCAL NotPicoThread
    mov rcx, gs:[PcCurrentThread]
    test byte ptr [rcx + ThDebugActive], DEBUG_ACTIVE_MINIMAL_THREAD
    jz NotPicoThread
    mov eax, [rcx + ETHREAD_UserFsBase]
    mov edx, [rcx + ETHREAD_UserFsBase + 4]
    mov ecx, MSR_FS_BASE
    wrmsr
NotPicoThread:
ENDM

#else /* GAS / Clang */

MACRO(ASSERT_TRAP_FRAME_INTS_ENABLED, Register)
#if DBG
    test dword ptr [Register + KTRAP_FRAME_EFlags], HEX(200)
    jnz 1f
    int HEX(2C)
1:
#endif
ENDM

MACRO(ASSERT_TRAP_FRAME_IRQL_VALID, Register)
#if DBG
    mov rax, cr8
    cmp byte ptr [Register + KTRAP_FRAME_PreviousIrql], al
    je 1f
    int HEX(2C)
1:
#endif
ENDM

MACRO(ASSERT_IRQL_PASSIVE)
#if DBG
    mov rax, cr8
    test rax, rax
    jz 1f
    int HEX(2C)
1:
#endif
ENDM

// Checks for user APCs and delivers them if necessary.
// Clobbers all volatile registers except rax.
MACRO(HANDLE_USER_APCS, ThreadReg, TrapFrame)
    /* Check for pending user APC */
    cmp byte ptr [ThreadReg + ThApcState + AsUserApcPending], 0
    jz 1f
    lea rcx, [TrapFrame]
    call KiInitiateUserApc
1:
ENDM

// Pico threads keep their user FS base in ETHREAD. Clobbers rax, rcx and rdx.
MACRO(RESTORE_PICO_FS_BASE)
    mov rcx, gs:[PcCurrentThread]
    test byte ptr [rcx + ThDebugActive], DEBUG_ACTIVE_MINIMAL_THREAD
    jz 1f
    mov eax, [rcx + ETHREAD_UserFsBase]
    mov edx, [rcx + ETHREAD_UserFsBase + 4]
    mov ecx, MSR_FS_BASE
    wrmsr
1:
ENDM

#endif /* _USE_ML */

/* Debug registers belong to the interrupted user thread, not to whichever
 * thread next runs on this processor. Switch to the processor's kernel debug
 * state before interrupts can schedule another thread. The normal (no user
 * debug context) path does not access the hardware debug registers. */
MACRO(SAVE_DEBUG_REGISTERS, Frame, Scratch)
    mov Scratch, dr0
    mov [Frame + KTRAP_FRAME_Dr0], Scratch
    mov Scratch, dr1
    mov [Frame + KTRAP_FRAME_Dr1], Scratch
    mov Scratch, dr2
    mov [Frame + KTRAP_FRAME_Dr2], Scratch
    mov Scratch, dr3
    mov [Frame + KTRAP_FRAME_Dr3], Scratch
    mov Scratch, dr6
    mov [Frame + KTRAP_FRAME_Dr6], Scratch
    mov Scratch, dr7
    mov [Frame + KTRAP_FRAME_Dr7], Scratch
ENDM

MACRO(RESTORE_DEBUG_REGISTERS, Frame, Scratch)
    xor Scratch, Scratch
    mov dr7, Scratch
    mov Scratch, [Frame + KTRAP_FRAME_Dr0]
    mov dr0, Scratch
    mov Scratch, [Frame + KTRAP_FRAME_Dr1]
    mov dr1, Scratch
    mov Scratch, [Frame + KTRAP_FRAME_Dr2]
    mov dr2, Scratch
    mov Scratch, [Frame + KTRAP_FRAME_Dr3]
    mov dr3, Scratch
    mov Scratch, [Frame + KTRAP_FRAME_Dr6]
    mov dr6, Scratch
    mov Scratch, [Frame + KTRAP_FRAME_Dr7]
    mov dr7, Scratch
ENDM

/* Clobbers rax and rcx. Must run with kernel GS and interrupts disabled. */
MACRO(SAVE_USER_DEBUG_REGISTERS, Frame)
#ifdef _USE_ML
    LOCAL SaveUserDebugRegisters, UserDebugRegistersSaved
#endif
    mov rcx, gs:[PcCurrentThread]
    test byte ptr [rcx + ThDebugActive], DEBUG_ACTIVE_DR7
#ifdef _USE_ML
    jnz SaveUserDebugRegisters
#else
    jnz 8f
#endif
    xor eax, eax
    mov [Frame + KTRAP_FRAME_Dr0], rax
    mov [Frame + KTRAP_FRAME_Dr1], rax
    mov [Frame + KTRAP_FRAME_Dr2], rax
    mov [Frame + KTRAP_FRAME_Dr3], rax
    mov [Frame + KTRAP_FRAME_Dr6], rax
    mov [Frame + KTRAP_FRAME_Dr7], rax
#ifdef _USE_ML
    jmp UserDebugRegistersSaved
SaveUserDebugRegisters:
#else
    jmp 9f
8:
#endif
    SAVE_DEBUG_REGISTERS Frame, rax
    and qword ptr [Frame + KTRAP_FRAME_Dr6], HEX(0E00F)
    /* DR7's reserved bit 10 reads as one. Do not expose it in CONTEXT. */
    and dword ptr [Frame + KTRAP_FRAME_Dr7], DR7_LEGAL
    xor eax, eax
    mov dr7, rax
    mov rcx, gs:[PcCurrentPrcb]
    mov rax, [rcx + PbProcessorState + PsKernelDr0]
    mov dr0, rax
    mov rax, [rcx + PbProcessorState + PsKernelDr1]
    mov dr1, rax
    mov rax, [rcx + PbProcessorState + PsKernelDr2]
    mov dr2, rax
    mov rax, [rcx + PbProcessorState + PsKernelDr3]
    mov dr3, rax
    mov rax, [rcx + PbProcessorState + PsKernelDr6]
    mov dr6, rax
    mov rax, [rcx + PbProcessorState + PsKernelDr7]
    mov dr7, rax
#ifdef _USE_ML
UserDebugRegistersSaved:
#else
9:
#endif
ENDM

/* Preserve rax (the system call result); clobber rcx and rdx only. */
MACRO(RESTORE_USER_DEBUG_REGISTERS, Frame)
#ifdef _USE_ML
    LOCAL UserDebugRegistersRestored
#endif
    mov rcx, gs:[PcCurrentThread]
    test byte ptr [rcx + ThDebugActive], DEBUG_ACTIVE_DR7
#ifdef _USE_ML
    jz UserDebugRegistersRestored
#else
    jz 9f
#endif
    RESTORE_DEBUG_REGISTERS Frame, rdx
#ifdef _USE_ML
UserDebugRegistersRestored:
#else
9:
#endif
ENDM

APIC_EOI = HEX(0FFFFFFFFFFFE00B0)
APIC_ESR = HEX(0FFFFFFFFFFFE0280)

TF_SEGMENTS             = HEX(08)
TF_DEBUG                = HEX(10)
TF_IRQL                 = HEX(20)
TF_SAVE_ALL             = (TF_SEGMENTS)
TF_HAS_ERROR_CODE       = HEX(40)
TF_SEND_EOI             = HEX(80)
//TF_SYSTEMSERVICE        = (TRAPFLAG_VOLATILES or TRAPFLAG_DEBUG)
TF_CHECKUSERAPC         = HEX(100)
TF_SPEC_PARANOID        = HEX(200)  /* NMI, #MC, #DF: may interrupt the kernel exit after SPEC_CTRL went back to user */

/*
 * Stack Layout:
 * |-------------------|
 * | KTRAP_FRAME       |
 * |-------------------| <- rbp
 * | EXCEPTION_RECORD  |
 * |-------------------|
 * | KEXCEPTION_FRAME  |
 * |-------------------| <- rsp
 *
 */

/*
 * EnterTrap - Allocate KTRAP_FRAME_LENGTH and save registers to it
 */
MACRO(EnterTrap, Flags)

    /* Save the trap flags for this trap */
    CurrentTrapFlags = VAL(Flags)

    /* Size of hardware trap frame */
    if ((Flags) AND TF_HAS_ERROR_CODE)
        .pushframe code
        SIZE_INITIAL_FRAME = 6 * 8
    else
        .pushframe
        SIZE_INITIAL_FRAME = 5 * 8
    endif

    /* Make room for a KTRAP_FRAME */
    sub rsp, (KTRAP_FRAME_LENGTH - SIZE_INITIAL_FRAME)
    .allocstack (KTRAP_FRAME_LENGTH - SIZE_INITIAL_FRAME)

    /* Save rbp */
    mov [rsp + KTRAP_FRAME_Rbp], rbp
    .savereg rbp, KTRAP_FRAME_Rbp

    /* Point rbp to the KTRAP_FRAME */
    lea rbp, [rsp]
    .setframe rbp, 0

    .endprolog

    /* Save volatile registers */
    mov [rbp + KTRAP_FRAME_Rax], rax
    mov [rbp + KTRAP_FRAME_Rcx], rcx
    mov [rbp + KTRAP_FRAME_Rdx], rdx
    mov [rbp + KTRAP_FRAME_R8], r8
    mov [rbp + KTRAP_FRAME_R9], r9
    mov [rbp + KTRAP_FRAME_R10], r10
    mov [rbp + KTRAP_FRAME_R11], r11

    /* Save volatile xmm registers */
    movaps [rbp + KTRAP_FRAME_Xmm0], xmm0
    movaps [rbp + KTRAP_FRAME_Xmm1], xmm1
    movaps [rbp + KTRAP_FRAME_Xmm2], xmm2
    movaps [rbp + KTRAP_FRAME_Xmm3], xmm3
    movaps [rbp + KTRAP_FRAME_Xmm4], xmm4
    movaps [rbp + KTRAP_FRAME_Xmm5], xmm5

    if ((Flags) AND TF_SEGMENTS)
        /* Save segment selectors */
        mov [rbp + KTRAP_FRAME_SegDs], ds
        mov [rbp + KTRAP_FRAME_SegEs], es
        mov [rbp + KTRAP_FRAME_SegFs], fs
        mov [rbp + KTRAP_FRAME_SegGs], gs
    endif

    /* Save MCXSR */
    stmxcsr [rbp + KTRAP_FRAME_MxCsr]

    mov byte ptr [rbp + KTRAP_FRAME_ExceptionActive], KEXCEPTION_ACTIVE_INTERRUPT_FRAME

#if DBG
    mov ecx, MSR_GS_BASE
    rdmsr
    mov [rbp + KTRAP_FRAME_GsBase], eax
    mov [rbp + KTRAP_FRAME_GsBase + 4], edx
#endif

    /* Save previous mode and check if it was user mode */
    mov ax, [rbp + KTRAP_FRAME_SegCs]
    and al, 1
    mov [rbp + KTRAP_FRAME_PreviousMode], al
#ifdef _USE_ML
    jz kernel_mode_entry
#else
    jz 2f
#endif

    /* Set sane segments */
    mov ax, (KGDT64_R3_DATA OR RPL_MASK)
    mov ds, ax
    mov es, ax
    swapgs
    SPEC_SITE HEX(46) /* fence */
    SPEC_SITE HEX(49) /* kernel entry */

    SAVE_USER_DEBUG_REGISTERS rbp

    /* Load kernel MXCSR */
    ldmxcsr gs:[PcMxCsr]

    ASSERT_IRQL_PASSIVE
#ifdef _USE_ML
    jmp debug_registers_saved
#else
    jmp 3f
#endif

#ifdef _USE_ML
kernel_mode_entry:
#else
2:
#endif
    SPEC_SITE HEX(46) /* fence */
    if ((Flags) AND TF_SPEC_PARANOID)
        /* Saves SPEC_CTRL in the frame and sets IBRS without trusting gs */
        SPEC_SITE HEX(50) /* paranoid entry */
    endif

    if ((Flags) AND TF_DEBUG)
        SAVE_DEBUG_REGISTERS rbp, rax
    else
        /* Not saved on this path: a context must not report stack contents as debug registers */
        xor eax, eax
        mov [rbp + KTRAP_FRAME_Dr0], rax
        mov [rbp + KTRAP_FRAME_Dr1], rax
        mov [rbp + KTRAP_FRAME_Dr2], rax
        mov [rbp + KTRAP_FRAME_Dr3], rax
        mov [rbp + KTRAP_FRAME_Dr6], rax
        mov [rbp + KTRAP_FRAME_Dr7], rax
    endif
#ifdef _USE_ML
debug_registers_saved:
#else
3:
#endif

//    if (Flags AND TF_IRQL)
        /* Save previous irql */
        mov rax, cr8
        mov [rbp + KTRAP_FRAME_PreviousIrql], al
//    endif

    /* Make sure the direction flag is cleared */
    cld
ENDM

/*
 *  ExitTrap - Restore registers and free stack space
 */
MACRO(ExitTrap, Flags)
#ifdef _USE_ML
    LOCAL BuffersCleared
#endif

    ASSERT_TRAP_FRAME_IRQL_VALID rbp

    if ((Flags) AND TF_SEGMENTS)
        /* Restore segment selectors */
        mov ds, [rbp + KTRAP_FRAME_SegDs]
        mov es, [rbp + KTRAP_FRAME_SegEs]
        mov fs, [rbp + KTRAP_FRAME_SegFs]
    endif

    if ((Flags) AND TF_IRQL)
        /* Restore previous irql */
        movzx rax, byte ptr [rbp + KTRAP_FRAME_PreviousIrql]
        mov cr8, rax
    endif

    /* Check if we came from user mode */
    test byte ptr [rbp + KTRAP_FRAME_SegCs], 1
#ifdef _USE_ML
    jz kernel_mode_return
#else
    jz 2f
#endif

    if ((Flags) AND TF_CHECKUSERAPC)
        mov r10, gs:[PcCurrentThread]
        HANDLE_USER_APCS r10, rbp
    endif

    ASSERT_TRAP_FRAME_INTS_ENABLED rbp
    ASSERT_IRQL_PASSIVE

    cli
    RESTORE_PICO_FS_BASE
    RESTORE_USER_DEBUG_REGISTERS rbp

    /* The exit stub finds this processor through gs, so it runs before the swap */
    SPEC_SITE HEX(58) /* kernel exit */

    /* Swap gs to user mode */
    swapgs
#ifdef _USE_ML
    jmp debug_registers_restored
#else
    jmp 3f
#endif

#ifdef _USE_ML
kernel_mode_return:
#else
2:
#endif
    if ((Flags) AND TF_SPEC_PARANOID)
        SPEC_SITE HEX(70) /* paranoid exit */
    endif

    if ((Flags) AND TF_DEBUG)
        RESTORE_DEBUG_REGISTERS rbp, rdx
    endif
#ifdef _USE_ML
debug_registers_restored:
#else
3:
#endif

    /* Restore volatile registers */
    mov rax, [rbp + KTRAP_FRAME_Rax]
    mov rcx, [rbp + KTRAP_FRAME_Rcx]
    mov rdx, [rbp + KTRAP_FRAME_Rdx]
    mov r8, [rbp + KTRAP_FRAME_R8]
    mov r9, [rbp + KTRAP_FRAME_R9]
    mov r10, [rbp + KTRAP_FRAME_R10]
    mov r11, [rbp + KTRAP_FRAME_R11]

    /* Restore xmm registers */
    movaps xmm0, [rbp + KTRAP_FRAME_Xmm0]
    movaps xmm1, [rbp + KTRAP_FRAME_Xmm1]
    movaps xmm2, [rbp + KTRAP_FRAME_Xmm2]
    movaps xmm3, [rbp + KTRAP_FRAME_Xmm3]
    movaps xmm4, [rbp + KTRAP_FRAME_Xmm4]
    movaps xmm5, [rbp + KTRAP_FRAME_Xmm5]

    /* Restore MCXSR */
    ldmxcsr [rbp + KTRAP_FRAME_MxCsr]

    /* Restore rbp */
    mov rbp, [rbp + KTRAP_FRAME_Rbp]

    /* Adjust stack pointer */
    add rsp, KTRAP_FRAME_Rip

    if ((Flags) AND TF_SEND_EOI)
        /* Write 0 to the local APIC EOI register */
        mov dword ptr [APIC_EOI], 0
    endif

    /* Clear CPU buffers as the last step of a return to user mode */
    test byte ptr [rsp + 8], 1
#ifdef _USE_ML
    jz BuffersCleared
#else
    jz 5f
#endif
    SPEC_SITE HEX(4D) /* verw */
#ifdef _USE_ML
BuffersCleared:
#else
5:
#endif

    /* Return from the trap */
    iretq
ENDM


/* rsp = rbp = the trap frame, interrupts disabled: continue on the processor's ISR stack unless
   already on it (nested interrupt) or it does not exist yet. Clobbers rax, rcx, rdx. */
MACRO(SwitchToIsrStack)
    mov rax, gs:[PcIsrStack]
    mov rcx, rax
    sub rcx, rsp
    lea rdx, [rax - 32]
    cmp rcx, ISR_STACK_SIZE
    cmovbe rdx, rsp
    test rax, rax
    cmovz rdx, rsp
    mov rsp, rdx
ENDM

/* Interrupts disabled: back to the trap frame */
MACRO(SwitchFromIsrStack)
    mov rsp, rbp
ENDM

#ifdef _USE_ML
MACRO(TRAP_ENTRY, Trap, Flags)
    EXTERN Trap&Handler :PROC
    PUBLIC &Trap
    FUNC &Trap
        /* Common code to create the trap frame */
        EnterTrap Flags

        /* Call the C handler on the ISR stack */
        SwitchToIsrStack
        mov rcx, rbp
        call Trap&Handler
        SwitchFromIsrStack

        /* Leave */
        ExitTrap Flags
    ENDFUNC
ENDM
#else /* GAS / Clang */
MACRO(TRAP_ENTRY, Trap, Flags)
    EXTERN \Trap\()Handler :PROC
    PUBLIC \Trap
    FUNC \Trap
        /* Common code to create the trap frame */
        EnterTrap Flags

        /* Call the C handler on the ISR stack */
        SwitchToIsrStack
        mov rcx, rbp
        call \Trap\()Handler
        SwitchFromIsrStack

        /* Leave */
        ExitTrap Flags
    ENDFUNC
ENDM
#endif
