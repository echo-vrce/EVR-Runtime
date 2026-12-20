// The function EvrRuntimeStart hooks on itself: written in assembly so its prologue (and so what the engine
// relocates) is fixed whatever the compiler does. int64_t evr_quest_selfcheck_target(int64_t x) = 3 * x + 1.
    .text
    .p2align 4
    .global evr_quest_selfcheck_target
    .hidden evr_quest_selfcheck_target
    .type evr_quest_selfcheck_target, %function
evr_quest_selfcheck_target:
    hint #34                    // BTI c: reached by an indirect call
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    add x1, x0, x0, lsl #1
    add x0, x1, #1
    ldp x29, x30, [sp], #16
    ret
    .size evr_quest_selfcheck_target, . - evr_quest_selfcheck_target
    .section .note.GNU-stack, "", %progbits
