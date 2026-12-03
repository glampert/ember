/*
 * ================================================================================================
 * File: engine/ps2/linkfile.ld
 * Brief: EE linker script: ps2sdk's ee/startup/linkfile with the boot data section added.
 * License: AFL-2.0, the license of the ps2sdk linkfile it is derived from (notice below)
 *
 * .bootdata holds the IOP modules embedded by ember_embed_irx() (cmake/EmberIrx.cmake) in its own
 * segment at the first page past _end (D-35). crt0 clears .bss only up to _end, so the loader's
 * copy survives; the heap's arena starts on it and holds it as its first block until the IOP boot
 * calls mem::release_boot_data() (engine/ps2/mem/heap.cpp). Its first 64 bytes (.bootdata.header)
 * are spare: the held block's header takes them. An executable without modules has none.
 *
 * Every section the script does not place must stay below _end, or it lands in the arena:
 * .rel.dyn and .MIPS.abiflags are placed explicitly, and .spad is put back in :text after the
 * :bootdata assignment.
 *
 * _stack_size is set per executable with -Wl,--defsym (EMBER_MAIN_STACK_SIZE); the PROVIDE below
 * is only the fallback. Keep the rest in step with the SDK's linkfile when the SDK moves.
 * ================================================================================================
 */

ENTRY(__start);

PHDRS {
  text PT_LOAD;
  bootdata PT_LOAD;
}

SECTIONS {
	.text 0x00100000: {
		_ftext = . ;
		*(.text)
		*(.text.*)
		*(.gnu.linkonce.t*)
		KEEP(*(.init))
		KEEP(*(.fini))
		QUAD(0)
	} :text

	PROVIDE(_etext = .);
	PROVIDE(etext = .);

	/* Global/static constructors and deconstructors. */
	.ctors ALIGN(16): {
		KEEP(*crtbegin*.o(.ctors))
		KEEP(*(EXCLUDE_FILE(*crtend*.o) .ctors))
		KEEP(*(SORT(.ctors.*)))
		KEEP(*(.ctors))
	}
	.dtors ALIGN(16): {
		KEEP(*crtbegin*.o(.dtors))
		KEEP(*(EXCLUDE_FILE(*crtend*.o) .dtors))
		KEEP(*(SORT(.dtors.*)))
		KEEP(*(.dtors))
	}

	.reginfo : { *(.reginfo) }

	.data ALIGN(128): {
		_fdata = . ;
		*(.data)
		*(.data.*)
		*(.gnu.linkonce.d*)
		SORT(CONSTRUCTORS)
	}

	/* Static data.  */
	.rodata ALIGN(128): {
		*(.rodata)
		*(.rodata.*)
		*(.gnu.linkonce.r*)
	}

	.rdata ALIGN(128): { *(.rdata) }
	.gcc_except_table ALIGN(128): { *(.gcc_except_table) }
	.rel.dyn : { *(.rel.dyn) }
	.MIPS.abiflags : { *(.MIPS.abiflags) }

	_gp = ALIGN(128) + 0x7ff0;
	.lit4 ALIGN(128): { *(.lit4) }
	.lit8 ALIGN(128): { *(.lit8) }

	.sdata ALIGN(128): {
		*(.sdata)
		*(.sdata.*)
		*(.gnu.linkonce.s*)
	}

	_edata = .;
	PROVIDE(edata = .);

	/* Uninitialized data.  */
	.sbss ALIGN(128) : {
		_fbss = . ;
		*(.sbss)
		*(.sbss.*)
		*(.gnu.linkonce.sb*)
		*(.scommon)
	}

	.bss ALIGN(128) : {
		*(.bss)
		*(.bss.*)
		*(.gnu.linkonce.b*)
		*(COMMON)
	}
	_end_bss = .;

	_end = . ;
	PROVIDE(end = .);

	/* Embedded IOP modules (see the note at the top). */
	.bootdata ALIGN(4096): {
		_boot_data_start = .;
		KEEP(*(.bootdata.header))
		KEEP(*(.bootdata))
		_boot_data_end = .;
	} :bootdata

	.spad 0x70000000: {
		*(.spad)
	} :text

	/* Symbols needed by crt0.s.  */
	PROVIDE(_heap_size = -1);
	PROVIDE(_stack = -1);
	PROVIDE(_stack_size = 128 * 1024);
}
