/* First 4 KiB of the recovery kernel, entered by loader 1.24 at 0x60408000 with r0=0 r1=2928 r2=tags.
 * Sets clocks and pads, then starts the zImage behind it with the same registers. */
	.syntax unified
	.arch armv7-a
	.arm
	.section .text.start
	.globl _start
_start:
	cpsid	if
	mov	r8, r0
	mov	r9, r1
	mov	r10, r2
	ldr	sp, =0x60300000
	mov	r0, r1
	mov	r1, r2
	bl	prep
	mov	r0, #0
	mcr	p15, 0, r0, c7, c5, 0
	dsb
	isb
	mov	r0, r8
	mov	r1, r9
	mov	r2, r10
	ldr	pc, =0x60409000
	.section .note.GNU-stack, "", %progbits
