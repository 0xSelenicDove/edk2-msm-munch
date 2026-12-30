; SPDX-License-Identifier: BSD-2-Clause-Patent
; void SmcCall(UINT64 Registers[8]);   x0-x7 in and out
    AREA    |.text|, CODE, READONLY
    EXPORT  SmcCall

SmcCall PROC
    stp     x19, x30, [sp, #-16]!
    mov     x19, x0
    ldp     x0, x1, [x19]
    ldp     x2, x3, [x19, #16]
    ldp     x4, x5, [x19, #32]
    ldp     x6, x7, [x19, #48]
    smc     #0
    stp     x0, x1, [x19]
    stp     x2, x3, [x19, #16]
    stp     x4, x5, [x19, #32]
    stp     x6, x7, [x19, #48]
    ldp     x19, x30, [sp], #16
    ret
    ENDP

    END
