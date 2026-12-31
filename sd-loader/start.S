/* Entered by the RK2928 BootROM at 0x60000000, SVC mode, MMU and caches off, DDR ready.
 * Returning to the ROM makes it try the next boot place (in the end USB download). */
	.syntax unified
	.arch armv7-a
	.arm
	.section .text.start
	.globl _start
_start:
	push	{r0-r12, lr}
	mov	r4, sp
	ldr	sp, =0x60300000
	mov	r0, #0
	mcr	p15, 0, r0, c7, c5, 0	@ I-cache
	mcr	p15, 0, r0, c7, c5, 6
	dsb
	isb
	mrc	p15, 0, r0, c1, c0, 0
	orr	r0, r0, #0x1000		@ I-cache on, the rest as the ROM left it
	mcr	p15, 0, r0, c1, c0, 0
	isb
	ldr	r0, =__bss
	ldr	r1, =__end
	mov	r2, #0
1:	cmp	r0, r1
	strlo	r2, [r0], #4
	blo	1b
	bl	loader			@ entry address, or 0
	mov	r5, r0
	mrc	p15, 0, r0, c1, c0, 0
	bic	r0, r0, #0x1000		@ I-cache off again
	mcr	p15, 0, r0, c1, c0, 0
	mov	r0, #0
	mcr	p15, 0, r0, c7, c5, 0
	mcr	p15, 0, r0, c7, c5, 6
	dsb
	isb
	cmp	r5, #0
	beq	2f
	mov	r0, #0
	ldr	r1, =2928
	ldr	r2, =0x60000800
	bx	r5
2:	mov	sp, r4
	pop	{r0-r12, pc}
	.section .note.GNU-stack, "", %progbits
