.syntax unified
.arm
.text
str r2,[r1],#4
ldrsb r3,[r1,#-4]
ldrsh r4,[r1,#-3]
ldrb r5,[r1,#-1]
strh r2,[r1,#2]!
ldrh r6,[r1]
ldr r7,[r1,-r8,lsl #1]
adc r9,r6,r5
strne r2,[r1,#4]

stmdb sp!,{r2,r3,r4,lr}
ldmia sp!,{r5,r6,r7,r8}
strd r2,r3,[r1]
ldrd r10,r11,[r1]

str r2,[r1],#4
str r3,[r1],#4
add r4,r4,#1

ldr r2,[r1,#4]!
adc r3,r2,r2

strb r2,[r1]
ldrb r3,[r1]

ldrex r2,[r1]
strex r4,r3,[r1]
strex r5,r3,[r1]

ldrex r2,[r1]
str r3,[r1,#4]
strex r4,r3,[r1]

ldrex r2,[r1]
clrex
strex r4,r3,[r1]
