// Two fixed A32 test blocks. No memory or external calls.
.syntax unified
.arm
.text
adds r0, r0, r1
eor r2, r2, r0, ror #5
addcs r3, r3, #7
subcc r3, r3, #9
mla r4, r0, r1, r2
adc r5, r4, r3
bvs .+24

// Second block uses the initial flag state and tests negative branch offsets.
moveq r6, #77
movne r6, #88
submi r7, r7, r6
addpl r7, r7, r6
eorvs r8, r8, r7
addhi r9, r9, r8
movw r10, #0x1234
movt r10, #0xabcd
blge .-16
