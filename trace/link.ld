ENTRY(_start)
SECTIONS {
	. = 0x02f00000;
	.text : { *(.vectors) *(.text*) *(.rodata*) *(.data*) }
	.bss : { *(.bss*) }
	__stack = 0x02f10000;
	/DISCARD/ : { *(.ARM*) *(.comment) *(.note*) }
}
