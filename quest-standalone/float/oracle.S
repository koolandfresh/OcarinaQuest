// A64 reference assembled independently from the five fixed examples.
// The callee preserves guest NZCV and the return address through x23.
.text
.p2align 2
.macro fp_call op, dest, left, at
    movz w16,#((\op << 10) | (\dest << 5) | \left)
    movk w16,#1,lsl #16
    mov x23,x30
    blr x21
    mov x30,x23
    cbz w16,1f
    movz w15,#\at
    ret
1:
.endm
.global ref_a,ref_b,ref_c,ref_d,ref_e,ref_end
.hidden ref_a,ref_b,ref_c,ref_d,ref_e,ref_end
ref_a:
    movz w15,#0x1024
    str w0,[x20,#72]
    str w1,[x20,#76]
    movz w17,#1
    fp_call 7,2,0,0x1008
    movz w17,#0
    fp_call 5,3,2,0x100c
    ldr w3,[x20,#84]
    movz w17,#1
    fp_call 17,2,8,0x1014
    ldr w16,[x20,#68]
    msr nzcv,x16
    b.le 2f
    movz w16,#77
    orr w4,wzr,w16
2:  ldr w5,[x20,#68]
    ret
ref_b:
    movz w15,#0x2014
    add w17,w1,#4
    fp_call 25,0,0,0x2000
    add w17,w1,#4
    fp_call 24,30,0,0x2004
    movz w17,#770
    fp_call 28,30,13,0x2008
    movz w17,#514
    fp_call 29,2,13,0x200c
    ldr w2,[x20,#80]
    ldr w3,[x20,#84]
    ret
ref_c:
    movz w15,#0x300c
    movz w17,#0x2b01
    movk w17,#0xee30,lsl #16
    fp_call 21,0,0,0x3000
    movz w17,#0x3bc2
    movk w17,#0xeef7,lsl #16
    fp_call 21,0,0,0x3004
    ldr w4,[x20,#100]
    ret
ref_d:
    movz w15,#0x4014
    str w2,[x20,#68]
    movz w17,#1
    fp_call 9,2,0,0x4004
    movz w17,#2
    fp_call 12,3,3,0x4008
    movz w17,#3
    fp_call 15,4,27,0x400c
    ldr w3,[x20,#68]
    ret
ref_e:
    movz w15,#0x5008
    add w17,w1,#0
    fp_call 22,0,0,0x5000
    movz w16,#1
    add w2,w2,w16
    ret
ref_end:
.section .note.GNU-stack,"",%progbits
