// Independently assembled allowlist for the fixed synthetic sequences.
.text
.p2align 2
.global ref_a,ref_b,ref_c,ref_d,ref_e,ref_end
.hidden ref_a,ref_b,ref_c,ref_d,ref_e,ref_end
.macro nz reg
    tst \reg,\reg
    mrs x24,nzcv
    bfi w24,w19,#0,#30
    msr nzcv,x24
.endm
.macro carry src,bit
    ubfx w24,\src,#\bit,#1
    bfi w19,w24,#29,#1
.endm
.macro sticky condition
    cset w24,\condition
    ldr w23,[x20,#204]
    orr w23,w23,w24,lsl #27
    str w23,[x20,#204]
    msr nzcv,x19
.endm
ref_a:
    movz w15,#0x1010
    mrs x19,nzcv
    movz w16,#0
    movk w16,#0x8000,lsl #16
    carry w16,31
    and w23,w0,w16
    nz w23
    b.pl 1f
    adc w2,w2,w3
1:  mrs x19,nzcv
    cset w16,cs
    extr w16,w16,w1,#1
    carry w1,0
    orr w4,wzr,w16
    nz w4
    sbcs w5,w5,w6
    ret
ref_b:
    movz w15,#0x2010
    mrs x19,nzcv
    uxtb w17,w0
    cbz w17,1f
    sub w24,w17,#1
    cmp w24,#32
    lslv w16,w1,w24
    csel w16,w16,wzr,lo
    carry w16,31
    orr w16,wzr,w16,lsl #1
    b 2f
1:  mov w16,w1
2:  msr nzcv,x19
    mov w2,w16
    nz w2
    adc w3,w3,w4
    mrs x19,nzcv
    uxtb w17,w0
    cbz w17,3f
    rorv w16,w5,w17
    carry w16,31
    b 4f
3:  mov w16,w5
4:  msr nzcv,x19
    mov w6,w16
    nz w6
    adcs w7,w7,w8
    ret
ref_c:
    movz w15,#0x3010
    smull x16,w0,w1
    mov w2,w16
    lsr x3,x16,#32
    orr x17,x2,x3,lsl #32
    umaddl x16,w4,w5,x17
    mov w2,w16
    lsr x3,x16,#32
    mrs x19,nzcv
    nz x16
    sxth w16,w2
    sxth w17,w3
    mul w6,w16,w17
    sxth w16,w8
    sxth w17,w9
    mul w16,w16,w17
    mrs x19,nzcv
    adds w7,w16,w10
    sticky vs
    ret
ref_d:
    movz w15,#0x401c
    sxth w2,w1
    sxth w16,w0
    add w3,w2,w16
    mrs x19,nzcv
    mov w16,w3
    movz w17,#255
    cmp w16,#0
    csel w24,w16,wzr,pl
    cmp w24,w17
    csel w4,w24,w17,ls
    cmp w16,w4
    sticky ne
    clz w5,w4
    rev16 w6,w4
    orr w16,wzr,w6,lsl #16
    bfi w16,w5,#0,#16
    mov w7,w16
    mrs x19,nzcv
    uxtb w16,w0
    uxtb w24,w1
    subs w16,w16,w24
    csel w17,w16,wzr,hs
    .irp pos,8,16,24
        ubfx w16,w0,#\pos,#8
        ubfx w24,w1,#\pos,#8
        subs w16,w16,w24
        csel w16,w16,wzr,hs
        bfi w17,w16,#\pos,#8
    .endr
    mov w8,w17
    msr nzcv,x19
    ret
ref_e:
    movz w15,#0x500c
    movz w17,#0x500c
    mov w16,w17
    mov w14,w16
    b.eq 1f
    mov w16,w6
    mov w15,w16
1:  ret
ref_end:
.section .note.GNU-stack,"",%progbits
