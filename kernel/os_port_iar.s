        MODULE  os_port

        EXTERN  __vector_table
        EXTERN  os_current_task
        EXTERN  os_start_first
        EXTERN  os_select_next
        EXTERN  os_bad_context

        PUBLIC  os_port_start
        PUBLIC  os_yield
        PUBLIC  SVC_Handler
        PUBLIC  PendSV_Handler
        PUBLIC  os_svc_restore
        PUBLIC  os_svc_exception_return
        PUBLIC  os_pendsv_saved
        PUBLIC  os_pendsv_restore
        PUBLIC  os_pendsv_exception_return

        SECTION .text:CODE:NOROOT(2)
        THUMB

os_port_start
        SVC     0
        B       os_bad_context

os_yield
        LDR     R0, =0xE000ED04
        LDR     R1, =0x10000000
        STR     R1, [R0]
        DSB
        ISB
        BX      LR

SVC_Handler
        MOV     R0, LR
        MRS     R1, MSP
        PUSH    {R3, LR}
        BL      os_start_first
        POP     {R3, LR}
os_svc_restore
        LDMIA   R0!, {R4-R11}
        MSR     PSP, R0
        MOVS    R0, #2
        MSR     CONTROL, R0
        ISB
        ; Boot never resumes; reclaim its abandoned MSP call/exception frames.
        LDR     R0, =__vector_table
        LDR     R0, [R0]
        MSR     MSP, R0
        LDR     LR, =0xFFFFFFFD
os_svc_exception_return
        BX      LR

PendSV_Handler
        LDR     R2, =0xFFFFFFFD
        CMP     LR, R2
        BNE     os_bad_context
        LDR     R1, =os_current_task
        LDR     R1, [R1]
        CMP     R1, #0
        BEQ     os_bad_context
        MRS     R0, PSP
        STMDB   R0!, {R4-R11}
        STR     R0, [R1]
os_pendsv_saved
        MOV     R0, LR
        MRS     R1, MSP
        ; Keep EXC_RETURN and 8-byte MSP alignment across the C call.
        PUSH    {R3, LR}
        BL      os_select_next
        POP     {R3, LR}
os_pendsv_restore
        LDMIA   R0!, {R4-R11}
        MSR     PSP, R0
os_pendsv_exception_return
        BX      LR

        LTORG
        END
