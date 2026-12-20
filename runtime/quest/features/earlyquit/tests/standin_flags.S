// Stand-in for CR15NetGame::EarlyQuitFeatureFlagsCB (libr15 0x126ac24): the same loads, the same mask instruction
// at +0x18 and the same store; the stock tail call to the event dispatcher is a plain ret here. Words in the game
// (MEASURED, objdump): f9400428 528908e9 b000c9ea 72a000c9 39400108 9114b54a 1202e908 38296808.
    .text
    .globl eq_standin_flags_cb
    .type eq_standin_flags_cb, %function
    .p2align 4
eq_standin_flags_cb:
    ldr  x8, [x1, #8]
    mov  w9, #0x4847
    nop
    movk w9, #0x6, lsl #16
    ldrb w8, [x8]
    nop
    and  w8, w8, #0xdddddddd
    strb w8, [x0, x9]
    ret
    .size eq_standin_flags_cb, .-eq_standin_flags_cb
    .section .note.GNU-stack,"",%progbits
