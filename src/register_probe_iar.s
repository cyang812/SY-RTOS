        MODULE  register_probe

        EXTERN  os_yield
        PUBLIC  os_register_probe
        PUBLIC  os_probe_before_yield
        PUBLIC  os_probe_after_yield

        SECTION .text:CODE:NOROOT(2)
        THUMB

os_register_probe
        ; Ten words preserve the caller's registers/tag and call-site alignment.
        PUSH    {R0, R4-R11, LR}
        ADD     R4, R0, #4
        ADD     R5, R0, #5
        ADD     R6, R0, #6
        ADD     R7, R0, #7
        ADD     R8, R0, #8
        ADD     R9, R0, #9
        ADD     R10, R0, #10
        ADD     R11, R0, #11
os_probe_before_yield
        BL      os_yield
os_probe_after_yield
        LDR     R1, [SP]
        ADD     R2, R1, #4
        CMP     R4, R2
        BNE     probe_failed_r4
        ADD     R2, R1, #5
        CMP     R5, R2
        BNE     probe_failed_r5
        ADD     R2, R1, #6
        CMP     R6, R2
        BNE     probe_failed_r6
        ADD     R2, R1, #7
        CMP     R7, R2
        BNE     probe_failed_r7
        ADD     R2, R1, #8
        CMP     R8, R2
        BNE     probe_failed_r8
        ADD     R2, R1, #9
        CMP     R9, R2
        BNE     probe_failed_r9
        ADD     R2, R1, #10
        CMP     R10, R2
        BNE     probe_failed_r10
        ADD     R2, R1, #11
        CMP     R11, R2
        BNE     probe_failed_r11
        MOVS    R0, #0
        B       probe_return

probe_failed_r4
        MOVS    R0, #4
        B       probe_return
probe_failed_r5
        MOVS    R0, #5
        B       probe_return
probe_failed_r6
        MOVS    R0, #6
        B       probe_return
probe_failed_r7
        MOVS    R0, #7
        B       probe_return
probe_failed_r8
        MOVS    R0, #8
        B       probe_return
probe_failed_r9
        MOVS    R0, #9
        B       probe_return
probe_failed_r10
        MOVS    R0, #10
        B       probe_return
probe_failed_r11
        MOVS    R0, #11
probe_return
        POP     {R1, R4-R11, PC}
        END
