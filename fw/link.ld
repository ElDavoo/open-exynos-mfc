ENTRY(_start)
SECTIONS {
	. = 0;
	.text : { *(.vectors) *(.text*) *(.rodata*) }
	.data : { *(.data*) }
	. = ALIGN(4); __bss_start = .;
	.bss (NOLOAD) : { *(.bss*) *(COMMON) }
	. = ALIGN(4); __bss_end = .;
	__stack = 0x000ff000;
	/DISCARD/ : { *(.ARM*) *(.comment) *(.note*) }
}
