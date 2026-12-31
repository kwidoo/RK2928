/* Runs at its physical address. r0 = second piece, r1 = first piece (4 MiB), r2 = bytes, r3 = checksum. */
	.syntax unified
	.arch armv7-a
	.arm
	.section .rodata
	.align 5
	.globl tramp, tramp_end, image, image_end
tramp:
	ldr	r4, =0x60408000
	mov	r10, r0			@ second piece, after 4 MiB
	mov	r5, r1
	mov	r6, r2
	mov	r7, r3
	ldr	r0, =0x00c50078		@ Cortex-A9 reset value: MMU, caches, high vectors off
	mcr	p15, 0, r0, c1, c0, 0
	isb
	mov	r0, #0
	mcr	p15, 0, r0, c8, c7, 0	@ TLB
	mcr	p15, 0, r0, c7, c5, 0	@ I-cache
	mcr	p15, 0, r0, c7, c5, 6	@ branch predictor
	dsb
	isb

	/* old dirty L1 lines out to RAM (L2 is already off), without using a stack */
	mcr	p15, 2, r0, c0, c0, 0	@ CSSELR: L1 data
	isb
	mrc	p15, 1, r0, c0, c0, 0	@ CCSIDR
	ubfx	r1, r0, #13, #15	@ sets - 1
1:	mov	r2, #3			@ Cortex-A9: 4 ways, 32-byte lines
2:	lsl	r3, r2, #30
	orr	r3, r3, r1, lsl #5
	mcr	p15, 0, r3, c7, c14, 2	@ clean and invalidate by set/way
	subs	r2, r2, #1
	bpl	2b
	subs	r1, r1, #1
	bpl	1b
	dsb
	isb

	mrc	p15, 0, r0, c1, c0, 1
	bic	r0, r0, #0x0a		@ ACTLR: no full line of zeros, no L2 hint (L2 is off)
	mcr	p15, 0, r0, c1, c0, 1
	isb
	adrl	r0, m_start
	bl	puts
	bl	drain

	/* reset DMA masters: DMAC2, both USB OTG cores, SDMMC0. NANDC (bit 4) is not touched */
	ldr	r8, =0x20000000
	ldr	r0, =0x05a105a1
	str	r0, [r8, #0x120]
	ldr	r0, =0x00020002
	str	r0, [r8, #0x124]
	dsb
	mov	r0, #0x10000
1:	subs	r0, r0, #1
	bne	1b
	ldr	r0, =0x05a10000
	str	r0, [r8, #0x120]
	ldr	r0, =0x00020000
	str	r0, [r8, #0x124]
	dsb

	/* timers and UART interrupts off */
	ldr	r8, =0x20044000
	mov	r0, #0
	str	r0, [r8, #0x08]
	ldr	r1, [r8, #0x0c]
	add	r8, r8, #0x2000
	str	r0, [r8, #0x08]
	ldr	r1, [r8, #0x0c]
	ldr	r8, =0x20068000
	str	r0, [r8, #0x04]

	/* 3.0 feeds both timers from peri_pclk (148 MHz); the new kernel expects the
	 * 24 MHz crystal, as the loader leaves it. Same for UART2 (no change if already so). */
	ldr	r8, =0x20000000
	ldr	r1, =0x00300000		@ CLKSEL2 bits 4, 5 = 0: xin24m
	str	r1, [r8, #0x4c]
	ldr	r1, =0x03000200		@ CLKSEL15 bits 9:8 = 2: xin24m
	str	r1, [r8, #0x80]
	ldr	r1, =0x00030000		@ CLKGATE1 bits 0, 1 = 0: timer clocks on
	str	r1, [r8, #0xd4]
	dsb

	/* GIC back to the state after reset: 3.0 uses FIQ and marks interrupts non-secure */
	ldr	r8, =0x1013c100
	str	r0, [r8]
	ldr	r8, =0x1013d000
	str	r0, [r8]
	mvn	r1, #0
	mov	r2, #0
2:	add	r3, r8, r2, lsl #2
	str	r0, [r3, #0x080]	@ group 0
	str	r1, [r3, #0x180]	@ disable
	str	r1, [r3, #0x280]	@ clear pending
	str	r1, [r3, #0x380]	@ clear active
	add	r2, r2, #1
	cmp	r2, #4
	blo	2b
	dsb

	mov	r0, r4
	mov	r1, r5
	add	r2, r5, #0x400000
3:	ldr	r3, [r1], #4
	str	r3, [r0], #4
	cmp	r1, r2
	blo	3b
	mov	r1, r10
	sub	r2, r6, #0x400000
	add	r2, r2, r10
31:	ldr	r3, [r1], #4
	str	r3, [r0], #4
	cmp	r1, r2
	blo	31b
	dsb
	mov	r0, #0
	mov	r1, r4
	add	r2, r4, r6
4:	ldr	r3, [r1], #4
	add	r0, r3, r0, ror #31
	cmp	r1, r2
	blo	4b
	cmp	r0, r7
	adrlne	r0, m_bad
	bne	5f
	adrl	r0, m_jump
	bl	puts
	bl	drain
	mov	r0, #0
	mcr	p15, 0, r0, c7, c5, 0
	dsb
	isb
	ldr	r1, =2928
	ldr	r2, =0x60000800
	bx	r4
5:	bl	puts
6:	wfi
	b	6b

puts:	ldr	r2, =0x20068000
7:	ldrb	r1, [r0], #1
	cmp	r1, #0
	bxeq	lr
	mov	r9, #0x100000
8:	ldr	r3, [r2, #0x14]
	tst	r3, #0x20
	bne	9f
	subs	r9, r9, #1
	bne	8b
9:	str	r1, [r2]
	b	7b
drain:	ldr	r2, =0x20068000
	mov	r9, #0x100000
10:	ldr	r3, [r2, #0x14]
	tst	r3, #0x40
	bxne	lr
	subs	r9, r9, #1
	bne	10b
	bx	lr
	.ltorg
m_start: .asciz "\r\nR104-RAMBOOT: old kernel stopped, copying\r\n"
m_jump:	.asciz "R104-RAMBOOT: image verified, jump\r\n"
m_bad:	.asciz "R104-RAMBOOT: BAD COPY, stopped. Power off.\r\n"
	.align 2
tramp_end:
	.align 5
image:	.incbin "zImage-dtb.pad"
image_end:

	.section .modinfo, "a", %progbits
	.asciz "license=GPL"
	.asciz "depends="
	.asciz "vermagic=3.0.36+ preempt mod_unload ARMv7 "
	.section .gnu.linkonce.this_module, "aw", %progbits
	.align 2
	.globl __this_module
__this_module:
	.zero	0x0c
	.asciz	"r104_write"
	.org	0xbc
	.word	init_module
	.org	0x148
	.word	cleanup_module
	.org	0x150
	.section .note.GNU-stack, "", %progbits
