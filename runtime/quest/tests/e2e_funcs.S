// Functions for the end-to-end hook test. Each one begins with the instruction kind under test, so the near patch
// (one word) relocates exactly that instruction and the far patch (four words) relocates it plus three more.
// Hint encodings are spelled as HINT so no -march flag is needed: #34 = BTI c, #25 = PACIASP, #29 = AUTIASP.

#define FUNC(name) .text; .p2align 4; .global name; .type name, %function; name:

// int64_t evr_call(void* fn, int64_t x, uint64_t nzcv): sets NZCV, then calls fn(x) indirectly (BLR). It also keeps
// a chain of return addresses in evr_saved_lr so f_bl, whose first instruction destroys LR, can still return.
FUNC(evr_call)
    stp x29, x30, [sp, #-32]!
    mov x29, sp
    adrp x16, evr_saved_lr
    add x16, x16, :lo12:evr_saved_lr
    ldr x17, [x16]
    str x17, [sp, #16]
    adr x17, 1f
    str x17, [x16]
    mov x9, x0
    mov x0, x1
    msr nzcv, x2
    blr x9
1:  adrp x16, evr_saved_lr
    add x16, x16, :lo12:evr_saved_lr
    ldr x17, [sp, #16]
    str x17, [x16]
    ldp x29, x30, [sp], #32
    ret

FUNC(evr_h10)
    add x0, x0, #10
    ret

FUNC(f_plain)
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    add x0, x0, #1
    ldp x29, x30, [sp], #16
    ret

FUNC(f_b)
    b 1f
    brk #1
    brk #1
    brk #1
1:  add x0, x0, #2
    ret

FUNC(f_bl)
    bl evr_h10
    add x0, x0, #3
    nop
    nop
    adrp x16, evr_saved_lr
    ldr x30, [x16, :lo12:evr_saved_lr]
    ret

FUNC(f_bcond)
    b.eq 1f
    add x0, x0, #20
    nop
    nop
    ret
1:  add x0, x0, #21
    ret

FUNC(f_cbz)
    cbz x0, 1f
    add x0, x0, #30
    nop
    nop
    ret
1:  mov x0, #77
    ret

FUNC(f_tbnz)
    tbnz x0, #63, 1f
    add x0, x0, #40
    nop
    nop
    ret
1:  neg x0, x0
    ret

FUNC(f_adr)
    adr x1, 1f
    ldr w1, [x1]
    add x0, x0, x1
    nop
    ret
    .p2align 2
1:  .word 50

FUNC(f_adrp)
    adrp x1, evr_g_data
    add x1, x1, :lo12:evr_g_data
    ldr x1, [x1]
    add x0, x0, x1
    ret

FUNC(f_ldr_w)
    ldr w1, 1f
    add x0, x0, x1
    nop
    nop
    ret
1:  .word 70

FUNC(f_ldr_x)
    ldr x1, 1f
    add x0, x0, x1
    nop
    nop
    ret
    .p2align 3
1:  .quad 80

FUNC(f_ldrsw)
    ldrsw x1, 1f
    add x0, x0, x1
    nop
    nop
    ret
1:  .word -5

FUNC(f_ldr_d)
    ldr d0, 1f
    fmov x1, d0
    add x0, x0, x1
    nop
    ret
    .p2align 3
1:  .quad 85

FUNC(f_ldr_q)
    ldr q0, 1f
    fmov x1, d0
    mov x2, v0.d[1]
    add x0, x0, x1
    add x0, x0, x2
    ret
    .p2align 4
1:  .quad 90
    .quad 9

FUNC(f_prfm)
    prfm pldl1keep, 1f
    add x0, x0, #88
    nop
    nop
    ret
1:  .word 0

FUNC(f_bti)
    hint #34
    add x0, x0, #5
    nop
    nop
    nop
    ret

FUNC(f_pac)
    hint #25
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    add x0, x0, #7
    ldp x29, x30, [sp], #16
    hint #29
    ret

FUNC(f_x17)
    mov x17, x0
    add x0, x17, #3
    nop
    nop
    ret

// Must be refused by the far patch: it is only two instructions long.
FUNC(f_short)
    add x0, x0, #9
    ret
FUNC(f_after_short)
    add x0, x0, #11
    ret

// Must be refused by the far patch: its first instruction branches into the overwritten range.
FUNC(f_internal)
    cbz x0, 2f
    nop
2:  add x0, x0, #1
    nop
    ret

// Must be refused always: BC.EQ (FEAT_HBC) is PC-relative and not handled. Never called.
FUNC(f_bc)
    .inst 0x54000050
    nop
    nop
    nop
    ret

    .data
    .p2align 3
    .global evr_saved_lr
evr_saved_lr: .quad 0
evr_g_data: .quad 60
    .section .note.GNU-stack, "", %progbits
