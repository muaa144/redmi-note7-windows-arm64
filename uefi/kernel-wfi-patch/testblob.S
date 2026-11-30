    .text
    .global test_blob
test_blob:                      // same code + ret, for the emulator test
    .include "wfi_blob.inc"
    ret
    // call_blob(loader, sentinel, out[2]): runs the blob and stores x0/x1 as seen afterwards
    .global call_blob
call_blob:
    stp   x29, x30, [sp, #-32]!
    str   x2, [sp, #16]
    bl    test_blob
    ldr   x2, [sp, #16]
    str   x0, [x2]
    str   x1, [x2, #8]
    ldp   x29, x30, [sp], #32
    ret
