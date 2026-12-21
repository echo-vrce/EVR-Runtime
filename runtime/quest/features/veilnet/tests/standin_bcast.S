// Stand-ins for the two hooked libr15 functions, beginning with THE SAME first 16 bytes as the game's (VN1-pins.tsv),
// so the real hook engine relocates the game's own prologue words and the pin check passes on them. After the
// prologue each saves its frame and calls a C++ body (test_veilnet_standin.cpp) with the arguments untouched.
    .text
    .p2align 4
    .globl vs_standin_deliver
    .type vs_standin_deliver, %function
// SBroadcasterData::InvokeListeners(x0 imp, x1 type, x2 user, x3 sender, x4 data, x5 size)
vs_standin_deliver:
    .inst 0xa9ba6ffc            // stp x28, x27, [sp, #-96]!
    .inst 0xa90167fa            // stp x26, x25, [sp, #16]
    .inst 0xa9025ff8            // stp x24, x23, [sp, #32]
    .inst 0xa90357f6            // stp x22, x21, [sp, #48]
    stp x20, x19, [sp, #64]
    stp x29, x30, [sp, #80]
    add x29, sp, #80
    bl vs_deliver_body
    ldp x29, x30, [sp, #80]
    ldp x20, x19, [sp, #64]
    add sp, sp, #96
    ret
    .size vs_standin_deliver, .-vs_standin_deliver

    .p2align 4
    .globl vs_standin_send
    .type vs_standin_send, %function
// CBroadcaster::Send(x0 handle, x1 type, w2 mode, x3 data, x4 size, x5 extra, x6 extra_len, x7 dest,
//                    [sp] channel, [sp+8] key, s0 weight)
vs_standin_send:
    .inst 0xfc190fe8            // str d8, [sp, #-112]!
    .inst 0xa9016ffc            // stp x28, x27, [sp, #16]
    .inst 0xa90267fa            // stp x26, x25, [sp, #32]
    .inst 0xa9035ff8            // stp x24, x23, [sp, #48]
    stp x22, x21, [sp, #64]
    stp x29, x30, [sp, #80]
    add x29, sp, #80
    sub sp, sp, #16
    ldr x9, [sp, #128]          // the caller's [sp+0] (16 + 112)
    str x9, [sp]
    ldr x9, [sp, #136]          // the caller's [sp+8]
    str x9, [sp, #8]
    bl vs_send_body
    add sp, sp, #16
    ldp x29, x30, [sp, #80]
    ldp x22, x21, [sp, #64]
    ldr d8, [sp]
    add sp, sp, #112
    ret
    .size vs_standin_send, .-vs_standin_send

    .section .note.GNU-stack,"",%progbits
