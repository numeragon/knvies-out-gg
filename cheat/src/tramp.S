/* tramp.S - frame hook trampoline for _PyEval_EvalFrameDefault */
    .text
    .p2align 2
    .globl _ko_hook_entry
_ko_hook_entry:
    stp x0, x1, [sp, #-96]!
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    str x8, [sp, #64]
    stp x29, x30, [sp, #80]
    bl _ko_py_on_frame
    ldp x29, x30, [sp, #80]
    ldr x8, [sp, #64]
    ldp x6, x7, [sp, #48]
    ldp x4, x5, [sp, #32]
    ldp x2, x3, [sp, #16]
    ldp x0, x1, [sp], #96
    adrp x16, _ko_patch_block@PAGE
    add x16, x16, _ko_patch_block@PAGEOFF
    br x16


