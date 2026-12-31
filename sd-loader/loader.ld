SECTIONS {
	. = 0x60000000;
	.text : { *(.text.start) *(.text*) *(.rodata*) *(.data*) }
	. = ALIGN(8);
	__bss = .;
	.bss : { *(.bss*) *(COMMON) }
	. = ALIGN(8);
	__end = .;
	/DISCARD/ : { *(.ARM.*) *(.note*) *(.comment) }
}
