.syntax unified
.arm
.fpu vfpv2
.text
vmov s0,r0
vmov s1,r1
vadd.f32 s2,s0,s1
vmul.f32 s3,s2,s0
vmov r3,s3
vcmp.f32 s2,s1
vmrs apsr_nzcv,fpscr
movgt r4,#77
vmrs r5,fpscr

vstr d0,[r1,#4]
vldr d15,[r1,#4]
vpush {d15}
vpop {d1}
vmov r2,r3,d1

vadd.f64 d2,d0,d1
vcvt.f32.f64 s7,d2
vmov r4,s7

vmsr fpscr,r2
vdiv.f32 s2,s0,s1
vsqrt.f32 s3,s2
vcvt.s32.f32 s4,s3
vmrs r3,fpscr

vldr s0,[r1]
add r2,r2,#1
