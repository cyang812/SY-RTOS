        MODULE  os_port

#include "os_config.h"

#if OS_ENABLE_FPU
#ifndef __ARMVFP__
#error "OS_ENABLE_FPU=1 requires enabling FPU code generation in IAR (VFPv5 single precision)."
#endif
#else
#ifdef __ARMVFP__
#error "FPU code generation is enabled in IAR, but OS_ENABLE_FPU is 0 in assembly. Define OS_ENABLE_FPU=1 for both C and assembly."
#endif
#endif

        EXTERN  __vector_table
        EXTERN  os_current_task
        EXTERN  os_select_next

        PUBLIC  SVC_Handler
        PUBLIC  PendSV_Handler

        SECTION .text:CODE:NOROOT(2)
        THUMB

SVC_Handler
        ; os_start has selected the highest-priority ready task.
        LDR     R0, =os_current_task
        LDR     R0, [R0]
        LDR     R0, [R0]
#if OS_ENABLE_FPU
        ; Pop initial R4-R11 and EXC_RETURN (0xFFFFFFFD: basic frame, PSP, Thread).
        LDMIA   R0!, {R4-R11, LR}
#else
        LDMIA   R0!, {R4-R11}
#endif
        MSR     PSP, R0
        MOVS    R0, #2
        MSR     CONTROL, R0
        ISB
        ; Boot never resumes; reclaim its abandoned MSP call/exception frames.
        LDR     R0, =__vector_table
        LDR     R0, [R0]
        MSR     MSP, R0
#if !OS_ENABLE_FPU
        LDR     LR, =0xFFFFFFFD
#endif
        ; The first context is complete; lower-priority scheduling may now run.
        MOVS    R0, #0
        MSR     BASEPRI, R0
        ISB
        BX      LR

PendSV_Handler
        /*
        Step 0. [Hardware] Before this handler runs, the CPU core automatically saves
        outgoing R0-R3, R12, task LR, PC and xPSR on the task's PSP stack.
        */
        ; The NVIC determines exception priority; the core performs stacking.
        ; P is PSP before exception entry; this diagram assumes 8-byte alignment.
        ; Address   +------------------+
        ; P         | previous stack   | <- PSP before exception entry
        ;           +------------------+
        ; P -  4    | xPSR             | hardware frame
        ; P -  8    | PC (resume point)|
        ; P - 12    | LR (task's LR)   |
        ; P - 16    | R12              |
        ; P - 20    | R3               |
        ; P - 24    | R2               |
        ; P - 28    | R1               |
        ; P - 32    | R0               | <- PSP on PendSV entry
        ;           +------------------+

        /*
        Step 0.1. [Hardware] The CPU sets LR to EXC_RETURN(0xFFFFFFFD) automatically when it enters PendSV
        before the first handler instruction runs.
        Return to Thread mode.
        Restore from PSP.
        Use the basic integer exception frame
        */

        ; Registers saved by the software (PendSV_Handler):
        ;           +------------------+
        ; P - 36    | R11              | software frame, added by STMDB below
        ; P - 40    | R10              |
        ; P - 44    | R9               |
        ; P - 48    | R8               |
        ; P - 52    | R7               |
        ; P - 56    | R6               |
        ; P - 60    | R5               |
        ; P - 64    | R4               | <- outgoing TCB.saved_sp
        ;           +------------------+
        ; With alignment padding, stacked xPSR[9] is set and saved_sp = P - 68.

        /*
        Step 1. [Software] Software saves outgoing R4-R11 and records the resulting
        stack pointer in the outgoing TCB.

        Memory after the final STR below:

        Memory address A             Memory address B             Memory address C
        +----------------------+     +-----------------------+    +------------------+
        | os_current_task      |     | Current task's TCB    |    | Saved task frame |
        | value = B -----------+---->| saved_sp = C ---------+--->| R4               |
        +----------------------+     | other fields...       |    | R5 ... R11       |
                                     +-----------------------+    | Hardware frame   |
                                                                  +------------------+

        MRS R0, PSP                  R0 = PSP     Read the live stack pointer
        STMDB R0!, {R4-R11}          R0 = C       Save registers; subtract 32 bytes
        LDR R1, =os_current_task     R1 = A       Address of pointer variable
        LDR R1, [R1]                 R1 = B       Read the current TCB address
        STR R0, [R1]                 memory[B]=C  Replace the old TCB.saved_sp

        R1 stays B. The last STR writes pointer C into the field at B,
        not into the stack at C. The old saved_sp is not loaded here.
        */
        MRS     R0, PSP              ; save current PSP value into R0
#if OS_ENABLE_FPU
        ; Bit 4 of EXC_RETURN is 0 when hardware reserved an extended FP frame.
        ; VSTMDBEQ triggers lazy save of S0-S15/FPSCR, then saves S16-S31.
        TST     LR, #0x10
        IT      EQ
        VSTMDBEQ R0!, {S16-S31}
        STMDB   R0!, {R4-R11, LR}    ; save R4-R11 and outgoing EXC_RETURN
#else
        STMDB   R0!, {R4-R11}        ; save R4-R11 on the current task's stack
#endif
        LDR     R1, =os_current_task ; R1 = address of the global pointer variable
        LDR     R1, [R1]             ; R1 = current task's TCB address
        STR     R0, [R1]             ; update the current task's saved stack pointer in its TCB

        /*
        Step 2. [Software] Select the highest-priority ready task.
        os_select_next rotates the selected task behind its peers, updates os_current_task,
        and returns the incoming saved_sp in R0 with the return value of the os_select_next function.
        */
#if OS_ENABLE_FPU
        ; Outgoing EXC_RETURN is already saved on the outgoing task stack, and
        ; incoming EXC_RETURN will be loaded from the incoming task stack below.
        ; MSP is already 8-byte aligned on exception entry (SCB->CCR.STKALIGN).
        BL      os_select_next
#else
        ; These PUSH/POP use MSP, not the task stack. Preserve EXC_RETURN
        ; across BL; the extra R3 word keeps the C call's MSP 8-byte aligned.
        PUSH    {R3, LR}          ; Preserve that value on MSP, LR is 0xFFFFFFFD
        BL      os_select_next    ; LR becomes an ordinary function-return address
        POP     {R3, LR}          ; Restore LR = 0xFFFFFFFD
#endif

        /*
        Step 3. [Software] Software restores incoming R4-R11, then sets PSP to the
        incoming hardware frame. Other registers have not been restored yet.
        */
        ; R0 is the incoming saved_sp. Restore its software frame first.
#if OS_ENABLE_FPU
        LDMIA   R0!, {R4-R11, LR}    ; restore R4-R11 and incoming EXC_RETURN
        TST     LR, #0x10            ; bit 4 == 0 means incoming task saved S16-S31
        IT      EQ
        VLDMIAEQ R0!, {S16-S31}
#else
        LDMIA   R0!, {R4-R11}
#endif
        MSR     PSP, R0

        /*
        Step 4. [Hardware] BX LR with EXC_RETURN (0xFFFFFFFD) tells the core to restore
        R0-R3, R12, task LR, PC and xPSR from PSP, remove any alignment padding,
        and resume the incoming task in Thread mode. It is not a normal return
        to the instruction after the BL above.
        */
        BX      LR

        LTORG
        END
