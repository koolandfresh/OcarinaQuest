// Independent AArch64 spelling of the expected output. Only these two
// exact fragments can be exercised. The test supplies its own return.
.text
.p2align 2
.global reference_a, reference_b, reference_end, invoke
.hidden reference_a, reference_b, reference_end, invoke
reference_a:
    movz w15,#0x101c
    adds w0,w0,w1
    orr w16,wzr,w0,ror #5
    eor w2,w2,w16
    b.cc 1f
    movz w16,#7
    add w3,w3,w16
1:  b.cs 2f
    movz w16,#9
    sub w3,w3,w16
2:  madd w4,w0,w1,w2
    adc w5,w4,w3
    b.vc 3f
    movz w15,#0x1030
3:  ret
reference_b:
    movz w15,#0x2024
    b.ne 1f
    movz w16,#77
    orr w6,wzr,w16
1:  b.eq 2f
    movz w16,#88
    orr w6,wzr,w16
2:  b.pl 3f
    sub w7,w7,w6
3:  b.mi 4f
    add w7,w7,w6
4:  b.vc 5f
    eor w8,w8,w7
5:  b.ls 6f
    add w9,w9,w8
6:  movz w10,#0x1234
    movk w10,#0xabcd,lsl #16
    b.lt 7f
    movz w14,#0x2024
    movz w15,#0x2010
7:  ret
reference_end:

// AAPCS64 wrapper for 16 guest registers and NZCV. x18 is reserved.
.type invoke,%function
invoke:
    stp x19,x20,[sp,#-32]!
    stp x29,x30,[sp,#16]
    mov x19,x0
    mov x20,x1
    ldr w16,[x20,#64]
    msr nzcv,x16
    ldp w0,w1,[x20]
    ldp w2,w3,[x20,#8]
    ldp w4,w5,[x20,#16]
    ldp w6,w7,[x20,#24]
    ldp w8,w9,[x20,#32]
    ldp w10,w11,[x20,#40]
    ldp w12,w13,[x20,#48]
    ldp w14,w15,[x20,#56]
    blr x19
    stp w0,w1,[x20]
    stp w2,w3,[x20,#8]
    stp w4,w5,[x20,#16]
    stp w6,w7,[x20,#24]
    stp w8,w9,[x20,#32]
    stp w10,w11,[x20,#40]
    stp w12,w13,[x20,#48]
    stp w14,w15,[x20,#56]
    mrs x16,nzcv
    str w16,[x20,#64]
    ldp x29,x30,[sp,#16]
    ldp x19,x20,[sp],#32
    ret
.size invoke, .-invoke
.section .note.GNU-stack,"",%progbits
