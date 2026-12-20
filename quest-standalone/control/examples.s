.syntax unified
.arm
.text
    blx r3
    bx r5
    push {r4,lr}
    mov r4,r0
    blx r6
    pop {r4,pc}
    bx lr
    ldrlo pc,[pc,r0,lsl #2]
    bx r5
    ldr pc,[sp],#4
    svc #0x123
    bx lr
    blx lr
    bx r5
    mrc p15,0,r2,c13,c0,3
    mcr p15,0,r0,c7,c10,4
    mcr p15,0,r0,c7,c10,5
    pld [r1,#64]
    mrs r7,cpsr
    msr cpsr_f,r8
    mrs r9,cpsr
    bx lr
