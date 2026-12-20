.syntax unified
.arm
.text
tst r0,#0x80000000
adcmi r2,r2,r3
movs r4,r1,rrx
sbcs r5,r5,r6

lsls r2,r1,r0
adc r3,r3,r4
rors r6,r5,r0
adcs r7,r7,r8

smull r2,r3,r0,r1
umlals r2,r3,r4,r5
smulbb r6,r2,r3
smlabb r7,r8,r9,r10

sxth r2,r1
sxtah r3,r2,r0
usat r4,#8,r3
clz r5,r4
rev16 r6,r4
pkhbt r7,r5,r6,lsl #16
uqsub8 r8,r0,r1

nop
mov lr,pc
movne pc,r6
