/* Each task's writable data sits in its own naturally aligned block so that one
   PMP entry covers it. There is no .data: everything mutable starts at zero,
   so a warm reset needs no flash-to-RAM copy. */
OUTPUT_ARCH(riscv)
ENTRY(_start)
MEMORY {
  ROM (rx)  : ORIGIN = 0x00010000, LENGTH = 32K
  RAM (rw)  : ORIGIN = 0x00020000, LENGTH = 16K
}
SECTIONS {
  .text : { *(.text.start) *(.text .text.*) } > ROM
  .rodata : { *(.rodata .rodata.* .srodata .srodata.*) } > ROM
  __ram_start = ORIGIN(RAM);
  __ram_end = ORIGIN(RAM) + LENGTH(RAM);
  .kernel 0x20000 (NOLOAD) : { *kernel*.o(.bss .bss.* .sbss .sbss.* COMMON) }
  __kstack_top = 0x20c00;
  .mailbox 0x20c00 (NOLOAD) : { *(.mailbox) }
  .nav 0x21000 (NOLOAD) : { *nav*.o(.bss .bss.* .sbss .sbss.*) }
  .gnc 0x21800 (NOLOAD) : { *gnc*.o(.bss .bss.* .sbss .sbss.*) }
  .tlm 0x22000 (NOLOAD) : { *tlm*.o(.bss .bss.* .sbss .sbss.*) }
  .stray : { *(.data .data.* .sdata .sdata.* .bss .bss.* .sbss .sbss.*) }
  ASSERT(SIZEOF(.stray) == 0, "initialised or unassigned data is not supported")
  ASSERT(SIZEOF(.kernel) <= 0x800, "kernel data overlaps its stack")
  ASSERT(SIZEOF(.mailbox) <= 0x400, "mailbox page overflow")
  ASSERT(SIZEOF(.nav) <= 0x600 && SIZEOF(.gnc) <= 0x600 && SIZEOF(.tlm) <= 0x1c00, "task data overlaps its stack")
  /DISCARD/ : { *(.comment) *(.note*) *(.riscv.attributes) *(.eh_frame*) }
}
