// x20 points to the register bank, x21 to this bridge, x22 to the bus.
// x23 is reserved for the fragment's return address. Never use platform x18.
.text
.p2align 2
.macro save_regs
    stp w0,w1,[x20]
    stp w2,w3,[x20,#8]
    stp w4,w5,[x20,#16]
    stp w6,w7,[x20,#24]
    stp w8,w9,[x20,#32]
    stp w10,w11,[x20,#40]
    stp w12,w13,[x20,#48]
    stp w14,w15,[x20,#56]
    mrs x0,nzcv
    str w0,[x20,#64]
.endm
.macro load_regs
    ldr w0,[x20,#64]
    msr nzcv,x0
    ldp w0,w1,[x20]
    ldp w2,w3,[x20,#8]
    ldp w4,w5,[x20,#16]
    ldp w6,w7,[x20,#24]
    ldp w8,w9,[x20,#32]
    ldp w10,w11,[x20,#40]
    ldp w12,w13,[x20,#48]
    ldp w14,w15,[x20,#56]
.endm
bridge:
    stp x29,x30,[sp,#-16]!
    save_regs
    mov x0,x22
    mov x1,x20
    mov w2,w16
    mov w3,w17
#ifdef LAB_EMULATE
    bl host_call
#else
    bl optionb_access
#endif
    mov w16,w0
    load_regs
    ldp x29,x30,[sp],#16
    ret
#ifdef LAB_EMULATE
host_call:
    ret
#else
.global invoke_memory
.hidden invoke_memory
.type invoke_memory,%function
invoke_memory:
    stp x29,x30,[sp,#-64]!
    stp x19,x20,[sp,#16]
    stp x21,x22,[sp,#32]
    stp x23,x24,[sp,#48]
    mov x19,x0
    mov x20,x1
    adr x21,bridge
    mov x22,x2
    load_regs
    blr x19
    save_regs
    ldp x23,x24,[sp,#48]
    ldp x21,x22,[sp,#32]
    ldp x19,x20,[sp,#16]
    ldp x29,x30,[sp],#64
    ret
.size invoke_memory, .-invoke_memory
#endif
.section .note.GNU-stack,"",%progbits
