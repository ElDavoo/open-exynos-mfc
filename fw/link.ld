ENTRY(_start)
SECTIONS {
	. = 0;
	.text : { *(.vectors) *(.text*) *(.rodata*) }
	.data : { *(.data*) }
	. = ALIGN(4); __bss_start = .;
	/* the state of each decoder, swapped when another instance has its turn */
	.bss (NOLOAD) : {
		__enc_start = .; *enc*.o(.bss* COMMON) . = ALIGN(4); __enc_end = .;	/* first: enc_h264 is not h264 */
		__h264_start = .; *h264*.o(.bss* COMMON) . = ALIGN(4); __h264_end = .;
		__hevc_start = .; *hevc*.o(.bss* COMMON) . = ALIGN(4); __hevc_end = .;
		__vp8_start = .; *vp8*.o(.bss* COMMON) . = ALIGN(4); __vp8_end = .;
		__mpeg4_start = .; *mpeg4*.o(.bss* COMMON) . = ALIGN(4); __mpeg4_end = .;
		__mpeg2_start = .; *mpeg2*.o(.bss* COMMON) . = ALIGN(4); __mpeg2_end = .;
		*(.bss*) *(COMMON) *(.work)
	}
	. = ALIGN(4); __bss_end = .;
	.keep (NOLOAD) : { *(.keep) }	/* not cleared: survives sleep */
	__stack = 0x000ff000;
	/DISCARD/ : { *(.ARM*) *(.comment) *(.note*) }
}
