// LavTrace: on-screen colour bands painted by NTOSKRNL itself while it starts a secondary CPU
// (no drivers needed). Linked into the zero slack after .text; G = 8 bytes in the zero .data slack
// holding the framebuffer VA (mapped once by t_hsnp, uncached).
//   band 0  HalStartNextProcessor          red = entered, green = returned 4 (started), blue = other
//   band 1  PSCI CPU_ON firmware call       red = in the firmware, green = the firmware returned
//   band 2  CPU_ON result                   green = PSCI_SUCCESS, red = error
//   band 3  BSP wait for the AP start flag  green = flag cleared (AP checked in), red = 3 s timeout
//                                           (then KeBugCheckEx 0x4C415641 with the AP entry log)
//   band 4  the AP itself reached KiSystemStartup (painted by the second CPU): yellow
// Bands: 40 rows high, every 60 rows, from screen row 1900 (1080x2340, 32 bpp).
        .text
        .equ  FBPHYS, 0x9D400000 + 1880 * 4320
        .equ  FBSIZE, 440 * 4320
        .equ  LOGPHYS, 0x9F700000       // "Display Reserved" 0x9D400000+0x2400000, FB uses 10 MB
        .equ  RED,    0xFFFF0000
        .equ  GREEN,  0xFF00FF00
        .equ  BLUE,   0xFF0000FF
        .equ  YELLOW, 0xFFFFFF00

        .global t_hsnp
t_hsnp:                                 // replaces "bl HalStartNextProcessor" in KeStartAllProcessors
        stp   x29, x30, [sp, #-0x40]!
        mov   x29, sp
        stp   x0, x1, [sp, #0x10]
        stp   x2, x3, [sp, #0x20]
        stp   x19, x20, [sp, #0x30]
        adrp  x9, G
        ldr   x9, [x9, :lo12:G]
        cbnz  x9, 1f
        ldr   x0, =FBPHYS
        ldr   x1, =FBSIZE
        mov   w2, #0x204                // PAGE_READWRITE | PAGE_NOCACHE
        bl    MmMapIoSpaceEx
        adrp  x9, G
        str   x0, [x9, :lo12:G]
        // LavRec flight recorder: unused tail of the display-reserved region, survives a warm reset
        ldr   x0, =LOGPHYS
        mov   x1, #0x3000
        mov   w2, #0x204
        bl    MmMapIoSpaceEx
        cbz   x0, 1f
        ldr   w10, =0x4C41564C          // 'LAVL'
        str   w10, [x0]
        ldr   w10, [x0, #4]
        add   w10, w10, #1              // boot count (tells whether the memory survived)
        str   w10, [x0, #4]
        str   xzr, [x0, #0x10]          // both ring indexes
        adrp  x9, G
        add   x9, x9, :lo12:G
        str   x0, [x9, #8]              // the IRQ hook starts logging only now
1:      mov   x1, #0
        ldr   w2, =RED
        bl    paint
        ldp   x0, x1, [sp, #0x10]
        ldp   x2, x3, [sp, #0x20]
        bl    HalStartNextProcessor
        mov   w19, w0
        ldr   w2, =BLUE
        cmp   w19, #4
        b.ne  2f
        ldr   w2, =GREEN
2:      mov   x1, #0
        bl    paint
        mov   w0, w19
        ldp   x19, x20, [sp, #0x30]
        ldp   x29, x30, [sp], #0x40
        ret

        .global paint
paint:                                  // x1 = band, w2 = colour; clobbers x9-x11 only
        adrp  x9, G
        ldr   x9, [x9, :lo12:G]
        cbz   x9, 5f
        ldr   x10, =50 * 4320
        madd  x9, x1, x10, x9
        ldr   x11, =35 * 1080
4:      str   w2, [x9], #4
        subs  x11, x11, #1
        b.ne  4b
5:      ret
        .ltorg
