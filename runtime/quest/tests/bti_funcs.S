// Functions for bti_test: this object is marked BTI+PAC (GNU property note), so when every object of the program is
// marked, the kernel maps the executable's text BTI-guarded and an indirect call that does not land on a landing pad
// raises SIGILL. Hints spelled as HINT: #34 = BTI c, #25 = PACIASP, #29 = AUTIASP.

// The functions sit alone in a 64 KiB-aligned, 64 KiB-padded section, so bti_test can mprotect exactly their
// page(s) with PROT_BTI even when the rest of the program is not BTI-marked.
#define FUNC(name) .section .text.evrbti, "ax"; .p2align 4; .global name; .type name, %function; name:

    .section .text.evrbti, "ax"
    .p2align 16
    .global evr_bti_page
evr_bti_page:

// int64_t evr_bti_call(void* fn, int64_t x): calls fn(x) through BLR X9 (BTYPE 10: needs BTI c / PACIxSP / BTI jc).
FUNC(evr_bti_call)
    hint #34
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    mov x9, x0
    mov x0, x1
    blr x9
    ldp x29, x30, [sp], #16
    ret

FUNC(g_bti)
    hint #34
    add x0, x0, #5
    nop
    nop
    nop
    ret

FUNC(g_pac)
    hint #25
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    add x0, x0, #7
    ldp x29, x30, [sp], #16
    hint #29
    ret

// No landing pad: an indirect call to it must fault on a guarded page (the positive control).
FUNC(g_nopad)
    add x0, x0, #1
    ret
    .p2align 16

    .section .note.GNU-stack, "", %progbits
    .pushsection .note.gnu.property, "a"
    .balign 8
    .long 4
    .long 16
    .long 5
    .asciz "GNU"
    .long 0xc0000000
    .long 4
    .long 3
    .long 0
    .popsection
