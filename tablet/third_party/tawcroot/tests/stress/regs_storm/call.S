/* struct regs: x[31] at 0, nzcv at 248, sp at 256, pad, q[32] at 272 */
.macro SITE name, nr
.global \name
.type \name,%function
\name:
	stp x29, x30, [sp,#-176]!
	stp x19, x20, [sp,#16]
	stp x21, x22, [sp,#32]
	stp x23, x24, [sp,#48]
	stp x25, x26, [sp,#64]
	stp x27, x28, [sp,#80]
	stp d8, d9, [sp,#96]
	stp d10, d11, [sp,#112]
	stp d12, d13, [sp,#128]
	stp d14, d15, [sp,#144]
	str x1, [sp,#160]		/* out */
	mov x9, sp
	str x9, [x1,#256]
	add x9, x0, #272
	ldp q0,q1,[x9,#0];    ldp q2,q3,[x9,#32];   ldp q4,q5,[x9,#64];   ldp q6,q7,[x9,#96]
	ldp q8,q9,[x9,#128];  ldp q10,q11,[x9,#160];ldp q12,q13,[x9,#192];ldp q14,q15,[x9,#224]
	ldp q16,q17,[x9,#256];ldp q18,q19,[x9,#288];ldp q20,q21,[x9,#320];ldp q22,q23,[x9,#352]
	ldp q24,q25,[x9,#384];ldp q26,q27,[x9,#416];ldp q28,q29,[x9,#448];ldp q30,q31,[x9,#480]
	ldr x9, [x0,#248]; msr nzcv, x9
	ldp x2,x3,[x0,#16];  ldp x4,x5,[x0,#32];  ldp x6,x7,[x0,#48];  ldp x8,x9,[x0,#64]
	ldp x10,x11,[x0,#80];ldp x12,x13,[x0,#96];ldp x14,x15,[x0,#112];ldp x16,x17,[x0,#128]
	ldp x18,x19,[x0,#144];ldp x20,x21,[x0,#160];ldp x22,x23,[x0,#176];ldp x24,x25,[x0,#192]
	ldp x26,x27,[x0,#208];ldp x28,x29,[x0,#224];ldr x30,[x0,#240]
	ldp x0,x1,[x0,#0]
.global \name\()_svc
\name\()_svc_pre:
	mov x8, #\nr
.global \name\()_svc
\name\()_svc:
	svc #0
	stp x0, x1, [sp,#-16]!
	ldr x0, [sp,#176]		/* out */
	stp x2,x3,[x0,#16];  stp x4,x5,[x0,#32];  stp x6,x7,[x0,#48];  stp x8,x9,[x0,#64]
	stp x10,x11,[x0,#80];stp x12,x13,[x0,#96];stp x14,x15,[x0,#112];stp x16,x17,[x0,#128]
	stp x18,x19,[x0,#144];stp x20,x21,[x0,#160];stp x22,x23,[x0,#176];stp x24,x25,[x0,#192]
	stp x26,x27,[x0,#208];stp x28,x29,[x0,#224];str x30,[x0,#240]
	ldp x2, x3, [sp], #16
	stp x2, x3, [x0,#0]
	mrs x9, nzcv; str x9, [x0,#248]
	mov x9, sp; str x9, [x0,#264]
	add x9, x0, #272
	stp q0,q1,[x9,#0];    stp q2,q3,[x9,#32];   stp q4,q5,[x9,#64];   stp q6,q7,[x9,#96]
	stp q8,q9,[x9,#128];  stp q10,q11,[x9,#160];stp q12,q13,[x9,#192];stp q14,q15,[x9,#224]
	stp q16,q17,[x9,#256];stp q18,q19,[x9,#288];stp q20,q21,[x9,#320];stp q22,q23,[x9,#352]
	stp q24,q25,[x9,#384];stp q26,q27,[x9,#416];stp q28,q29,[x9,#448];stp q30,q31,[x9,#480]
	ldp x19, x20, [sp,#16]
	ldp x21, x22, [sp,#32]
	ldp x23, x24, [sp,#48]
	ldp x25, x26, [sp,#64]
	ldp x27, x28, [sp,#80]
	ldp d8, d9, [sp,#96]
	ldp d10, d11, [sp,#112]
	ldp d12, d13, [sp,#128]
	ldp d14, d15, [sp,#144]
	ldp x29, x30, [sp], #176
	ret
.endm
.text
SITE s_faccessat, 48
SITE s_fstatat, 79
SITE s_openat, 56
SITE s_getuid, 174
SITE s_chdir, 49
SITE s_mkdirat, 34
SITE s_ctl, 131

/* wipes every register a C handler may wipe */
.global clobber
clobber:
.irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
.if \n < 8
	movi v\n\().16b, #0xa5
.elseif \n > 15
	movi v\n\().16b, #0xa5
.else
	ins v\n\().d[1], xzr
.endif
.endr
.irp n,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17
	mov x\n, #-1
.endr
	cmp xzr, xzr
	ret
.section .note.GNU-stack,"",%progbits
