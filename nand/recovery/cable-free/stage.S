/* Payload at 0x60408000, started by r104_boot (caches, MMU, L2 and interrupts off).
 * Puts the pieces in place and starts the code of loader 1.24 in its USB mode, whose command loop is replaced by main(). */
	.syntax unified
	.arch armv7-a
	.arm
	.section .start, "ax"
	.globl _start
_start:
	cpsid	if, #0x13
	ldr	r0, =0x20000000
	ldr	r1, =0x03000200		@ hclk_peri = aclk_peri / 4: 74 MHz, slower than the loader's own 132
	str	r1, [r0, #0x6c]
	mov	r2, #0xd0		@ all clock gates open, as after a reset
	ldr	r1, =0xffff0000
1:	str	r1, [r0, r2]
	add	r2, r2, #4
	cmp	r2, #0xf8
	blo	1b
	ldr	r0, =0x1013d000		@ interrupt controller: off, nothing enabled or pending is left from 3.0
	mov	r1, #0
	str	r1, [r0]
	mvn	r1, #0
	mov	r2, #0x180
5:	str	r1, [r0, r2]
	add	r3, r2, #0x100
	str	r1, [r0, r3]
	add	r2, r2, #4
	cmp	r2, #0x190
	blo	5b
	ldr	r0, =0x200081d8		@ boot flag 1: the loader goes to its USB mode and loads no kernel
	ldr	r1, =0xffffc301
	str	r1, [r0]
	ldr	r1, =0xffff5242
	str	r1, [r0, #4]
	adr	r4, table
2:	ldmia	r4!, {r0, r1, r2}	@ to, from, bytes
	cmp	r2, #0
	beq	4f
3:	ldr	r3, [r1], #4
	str	r3, [r0], #4
	subs	r2, r2, #4
	bhi	3b
	b	2b
4:	dsb
	mov	r0, #0
	mcr	p15, 0, r0, c7, c5, 0
	dsb
	isb
	ldr	sp, =0x10081ff0
	ldr	pc, =0x60000000
	.ltorg
	.align 2
table:	.word 0x71000000, image, image_end - image
	.word 0x70000000, writer, writer_end - writer
	.word 0x60000000, loader, loader_end - loader
	.word 0, 0, 0
	.align 2
writer:	.incbin "writer.bin"
	.align 2
writer_end:
loader:	.incbin "loader.bin"
	.align 2
loader_end:
image:	.incbin "rec61.img"
image_end:
	.section .note.GNU-stack, "", %progbits
