	.syntax unified
	.arch armv7-a
	.arm
	.section .start, "ax"
	.globl _start
_start:	cpsid	if		@ no interrupts: the loader's NAND code polls
	b	main
/* guards in front of the only three places of loader 1.24 that send the erase and program commands */
	.macro guard name, id, back, second:vararg
	.globl \name
\name:	push	{r0-r3, r12, lr}
	mov	r1, #\id
	bl	guard
	pop	{r0-r3, r12, lr}
	push	{r0, r1, r2, r3, r4, r5, r6, r7, r8, lr}
	\second
	ldr	pc, =\back
	.endm
	guard	g_prog, 0, 0x600880e4, mov r7, r0
	guard	g_prog2, 1, 0x6008b74c, mov r7, r1
	guard	g_erase, 2, 0x6008823c, mov r6, r0
	.ltorg
	.section .note.GNU-stack, "", %progbits
