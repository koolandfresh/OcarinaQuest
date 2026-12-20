// Independent A64 encodings of the fixed synthetic fragments.
.text
.p2align 2
.macro callbus desc, at
    movz w16,#\desc
    mov x23,x30
    blr x21
    mov x30,x23
    cbz w16,1f
    movz w15,#\at
    ret
1:
.endm
.global a,b,c,d,e,f,g,h,finish_blocks
.hidden a,b,c,d,e,f,g,h,finish_blocks
a:
    movz w15,#0x1024
    add w17,w1,#4
    callbus 0x2c12,0x1000
    sub w17,w1,#4
    callbus 0x313,0x1004
    sub w17,w1,#3
    callbus 0x1314,0x1008
    sub w17,w1,#1
    callbus 0x115,0x100c
    add w17,w1,#2
    callbus 0x1812,0x1010
    add w17,w1,#0
    callbus 0x1116,0x1014
    sub w17,w1,w8,lsl #1
    callbus 0x2117,0x1018
    adc w9,w6,w5
    b.eq 2f
    add w17,w1,#4
    callbus 0x2012,0x1020
2:  ret
b:
    movz w15,#0x2010
    movz w17,#0x401c
    callbus 0xc8d0,0x2000
    movz w17,#0x1e0
    callbus 0x4dd0,0x2004
    add w17,w1,#0
    callbus 0x3012,0x2008
    add w17,w1,#0
    callbus 0x311a,0x200c
    ret
c:
    movz w15,#0x300c
    add w17,w1,#4
    callbus 0x2c12,0x3000
    add w17,w1,#4
    callbus 0x2c13,0x3004
    movz w16,#1
    add w4,w4,w16
    ret
d:
    movz w15,#0x4008
    add w17,w1,#4
    callbus 0x2912,0x4000
    adc w3,w2,w2
    ret
e:
    movz w15,#0x5008
    add w17,w1,#0
    callbus 0x12,0x5000
    add w17,w1,#0
    callbus 0x113,0x5004
    ret
f:
    movz w15,#0x600c
    movz w17,#2
    callbus 0xa112,0x6000
    movz w17,#3
    callbus 0xa014,0x6004
    movz w17,#3
    callbus 0xa015,0x6008
    ret
g:
    movz w15,#0x700c
    movz w17,#2
    callbus 0xa112,0x7000
    add w17,w1,#4
    callbus 0x2013,0x7004
    movz w17,#3
    callbus 0xa014,0x7008
    ret
h:
    movz w15,#0x800c
    movz w17,#2
    callbus 0xa112,0x8000
    movz w17,#0
    callbus 0x80f0,0x8004
    movz w17,#3
    callbus 0xa014,0x8008
    ret
finish_blocks:
.section .note.GNU-stack,"",%progbits
