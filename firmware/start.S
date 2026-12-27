# Reset and trap entry. Hand-written, so the shadow-register pass does not touch
# it; when SHADOW is set it saves both register banks and re-seeds the shadows
# on every entry to C.
#include "asm.inc"

.section .text.start, "ax"
.globl _start
_start:
    la   x5, __ram_start
    la   x6, __ram_end
1:  sw   x0, 0(x5)              # whole-word writes also initialise the ECC bits
    sw   x0, 4(x5)
    sw   x0, 8(x5)
    sw   x0, 12(x5)
    addi x5, x5, 16
    bne  x5, x6, 1b
    la   sp, __kstack_top
    li   x1, 0
    li   x3, 0
    li   x4, 0
    csrw mscratch, x0
    la   x5, trap_entry
    csrw mtvec, x5
    SYNC_SHADOWS
    call kmain
    j    resume                 # a0 = context to start

.balign 4
.globl trap_entry
trap_entry:
    csrrw x5, mscratch, x5      # x5 = context of the interrupted task, 0 in the kernel
    beqz x5, kernel_fault
    sw   x1, 4(x5)
    sw   x2, 8(x5)
    sw   x3, 12(x5)
    sw   x4, 16(x5)
    sw   x6, 24(x5)
    sw   x7, 28(x5)
    sw   x8, 32(x5)
    sw   x9, 36(x5)
    sw   x10, 40(x5)
    sw   x11, 44(x5)
    sw   x12, 48(x5)
    sw   x13, 52(x5)
    sw   x14, 56(x5)
    sw   x15, 60(x5)
    csrr x6, mscratch
    sw   x6, 20(x5)
    csrr x6, mepc
    sw   x6, 0(x5)
    SAVE_SHADOWS x5
    csrw mscratch, x0
    la   sp, __kstack_top
    csrr a0, mcause
    csrr a1, mtval
    SYNC_SHADOWS
    call ktrap                  # returns the context to resume in a0

resume:
    CHECK_A0
    mv   x5, a0
    csrw mscratch, x5
    lw   x6, 0(x5)
    csrw mepc, x6
    LOAD_SHADOWS x5
    lw   x1, 4(x5)
    lw   x2, 8(x5)
    lw   x3, 12(x5)
    lw   x4, 16(x5)
    lw   x6, 24(x5)
    lw   x7, 28(x5)
    lw   x8, 32(x5)
    lw   x9, 36(x5)
    lw   x10, 40(x5)
    lw   x11, 44(x5)
    lw   x12, 48(x5)
    lw   x13, 52(x5)
    lw   x14, 56(x5)
    lw   x15, 60(x5)
    lw   x5, 20(x5)
    mret

# A trap taken while the kernel itself was running: its state cannot be trusted.
kernel_fault:
    csrr a0, mcause
.globl panic
panic:                          # a0 = reason
    andi a0, a0, 0xff
    lui  x5, 0x02000
    or   a0, a0, x5
    li   x5, 0x40000508         # SYS_NOTE
    sw   a0, 0(x5)
    csrw mie, x0
1:  wfi                         # only the watchdog can get us out
    j    1b

.globl idle_main
idle_main:
    wfi
    j    idle_main
