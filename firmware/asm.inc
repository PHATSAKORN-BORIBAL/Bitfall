// Shadow-bank helpers: x17..x31 mirror x1..x15 in the hardened build.
#ifdef SHADOW
.macro SYNC_SHADOWS
    mv   x17, x1
    mv   x18, x2
    mv   x19, x3
    mv   x20, x4
    mv   x21, x5
    mv   x22, x6
    mv   x23, x7
    mv   x24, x8
    mv   x25, x9
    mv   x26, x10
    mv   x27, x11
    mv   x28, x12
    mv   x29, x13
    mv   x30, x14
    mv   x31, x15
.endm
.macro SAVE_SHADOWS base
    sw   x17, 68(\base)
    sw   x18, 72(\base)
    sw   x19, 76(\base)
    sw   x20, 80(\base)
    sw   x21, 84(\base)
    sw   x22, 88(\base)
    sw   x23, 92(\base)
    sw   x24, 96(\base)
    sw   x25, 100(\base)
    sw   x26, 104(\base)
    sw   x27, 108(\base)
    sw   x28, 112(\base)
    sw   x29, 116(\base)
    sw   x30, 120(\base)
    sw   x31, 124(\base)
.endm
.macro LOAD_SHADOWS base
    lw   x17, 68(\base)
    lw   x18, 72(\base)
    lw   x19, 76(\base)
    lw   x20, 80(\base)
    lw   x21, 84(\base)
    lw   x22, 88(\base)
    lw   x23, 92(\base)
    lw   x24, 96(\base)
    lw   x25, 100(\base)
    lw   x26, 104(\base)
    lw   x27, 108(\base)
    lw   x28, 112(\base)
    lw   x29, 116(\base)
    lw   x30, 120(\base)
    lw   x31, 124(\base)
.endm
.macro CHECK_A0
    beq  a0, x26, 9f
    ebreak
9:
.endm
#else
.macro SYNC_SHADOWS
.endm
.macro SAVE_SHADOWS base
.endm
.macro LOAD_SHADOWS base
.endm
.macro CHECK_A0
.endm
#endif
