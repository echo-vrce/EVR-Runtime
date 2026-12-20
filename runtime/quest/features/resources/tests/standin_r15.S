// A stand-in for the two pieces of libr15 the resources feature touches, laid out as FOUND-F2 sec. 1 documents:
//   standin_callback: first word `b standin_stub` (Ducky's jump); +4 onward the "stock body" (entered with sp already
//     lowered by 0x70, as the real stub's displaced `sub sp,sp,#0x70` leaves it).
//   standin_stub: the same first four instructions as Ducky's stub (stp x0,x30; adrp x9; add x9; ldr x10,[x9]), the
//     same 0 / 1 / pointer protocol: 0 -> resolve (standin_resolve, C, stores the slot), 1 -> skip, else blr with
//     x0 = the request reloaded from the stack; then restore, `sub sp,sp,#0x70`, jump back to callback+4.
// Written for this test from F2's description; no code from the game or from Ducky's patch.
    .text
// Hidden: a branch to a preemptible global would go through a PLT stub and change the first word's target.

    .globl standin_callback
    .hidden standin_callback
    .hidden standin_stub
    .type standin_callback, %function
    .p2align 3
standin_callback:
    b standin_stub
standin_callback_body:
    str x30, [sp, #0x60]
    bl standin_stock
    ldr x30, [sp, #0x60]
    add sp, sp, #0x70
    ret
    .size standin_callback, . - standin_callback

    .globl standin_stub
    .type standin_stub, %function
    .p2align 3
standin_stub:
    stp x0, x30, [sp, #-16]!
    adrp x9, standin_slot
    add x9, x9, :lo12:standin_slot
    ldr x10, [x9]
    cbnz x10, 1f
    bl standin_resolve
    mov x10, x0
1:  cmp x10, #1
    b.eq 2f
    ldr x0, [sp]
    blr x10
2:  ldp x0, x30, [sp], #16
    sub sp, sp, #0x70
    b standin_callback_body
    .size standin_stub, . - standin_stub

    .section .note.GNU-stack, "", %progbits
