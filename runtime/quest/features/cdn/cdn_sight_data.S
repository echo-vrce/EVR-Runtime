// The tables of cdn_sight.h, as sight/make.py packs them.
    .section .rodata
    .macro table name
    .p2align 4
    .global evr_sight_\name
    .hidden evr_sight_\name
    .global evr_sight_\name\()_end
    .hidden evr_sight_\name\()_end
evr_sight_\name:
    .incbin "sight/\name\().zst"
evr_sight_\name\()_end:
    .byte 0
    .endm
    table wall
    table pieces
    table movers
    table blocks
    .section .note.GNU-stack, "", %progbits
