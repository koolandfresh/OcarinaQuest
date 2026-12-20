.text
.p2align 2
.global ref_begin,ref_end
.hidden ref_begin,ref_end
.macro access desc, at
    movz w16,#\desc
    mov x23,x30
    blr x21
    mov x30,x23
    cbz w16,1f
    movz w15,#\at
    ret
1:
.endm
ref_begin:
    movz w15,#0x1004
    mov w15,w3
    movz w14,#0x1004
    ret

    movz w15,#0x1008
    mov w15,w5
    ret

    movz w15,#0x200c
    movz w17,#0x4010
    access 0xc8d0,0x2000
    mov w4,w0
    mov w15,w6
    movz w14,#0x200c
    ret

    movz w15,#0x2010
    movz w17,#0x8010
    access 0x4dd0,0x200c
    ret

    movz w15,#0x3004
    mov w15,w14
    ret

    movz w15,#0x4004
    b.hs 2f
    movz w17,#0x4008
    add w17,w17,w0,lsl #2
    access 0x21ff,0x4000
2:  ret

    movz w15,#0x4008
    mov w15,w5
    ret

    movz w15,#0x5004
    add w17,w13,#4
    access 0x2ddf,0x5000
    ret

    movz w15,#0x6004
    movz w16,#0x123
    str w16,[x20,#212]
    movz w16,#3
    str w16,[x20,#200]
    ret

    movz w15,#0x6008
    mov w15,w14
    ret

    movz w15,#0x7004
    mov w15,w14
    movz w14,#0x7004
    ret

    movz w15,#0x7008
    mov w15,w5
    ret

    movz w15,#0x8020
    ldr w2,[x20,#208]
    dsb sy
    dmb sy
    mrs x7,nzcv
    ldr w16,[x20,#204]
    orr w7,w7,w16
    ldr w16,[x20,#216]
    orr w7,w7,w16
    msr nzcv,x8
    movz w16,#0
    movk w16,#0x800,lsl #16
    and w16,w8,w16
    str w16,[x20,#204]
    ldr w16,[x20,#216]
    ubfx w17,w8,#24,#3
    bfi w16,w17,#24,#3
    str w16,[x20,#216]
    mrs x9,nzcv
    ldr w16,[x20,#204]
    orr w9,w9,w16
    ldr w16,[x20,#216]
    orr w9,w9,w16
    mov w15,w14
    ret
ref_end:
.section .note.GNU-stack,"",%progbits
