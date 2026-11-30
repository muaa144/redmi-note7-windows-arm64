// LavIPI: HalpGic3RequestInterrupt sends "all processors but self" IPIs as ONE broadcast SGI
// (ICC_SGI1R_EL1.IRM = 1, bit 40). Under the Qualcomm hypervisor on this SoC such a broadcast
// apparently never arrives, so the first broadcast IPI after a second CPU comes up waits forever.
// Replace it with targeted SGIs to the processors Windows has actually started: with the LavWFI
// MADT variants the enabled CPUs are, in order, MPIDR 0x000..0x003 then 0x100..0x103, so
// processor n < 4 is cluster 0 / core n and n >= 4 is cluster 1 / core n - 4.
// "bl t_sgi" replaces "msr ICC_SGI1R_EL1, x8" in the broadcast branch; on entry
// x8 = INTID << 24 | 1 << 40. The caller only does dsb / mov w0,#0 / epilogue afterwards.
// Linked into the zero slack of the non-paged POOLCODE section. Also paints band 5 magenta.
        .text
        .equ  MAGENTA, 0xFFFF00FF
        .global t_sgi
t_sgi:
        stp   x29, x30, [sp, #-0x20]!
        mov   x29, sp
        stp   x1, x2, [sp, #0x10]
        and   x9, x8, #0x0F000000       // INTID field
        mrs   x10, MPIDR_EL1
        and   x11, x10, #0xff           // self Aff0
        ubfx  x12, x10, #8, #8          // self Aff1
        adrp  x13, KeNumberProcessors
        ldrb  w13, [x13, :lo12:KeNumberProcessors]
        mov   x14, #4
        cmp   x13, x14
        csel  x15, x13, x14, lo         // started CPUs in cluster 0 = min(n, 4)
        sub   x16, x13, x15             // started CPUs in cluster 1 = n - that
        mov   x14, #1                   // cluster 0 target list
        lsl   x14, x14, x15
        sub   x14, x14, #1
        cbnz  x12, 1f
        mov   x17, #1
        lsl   x17, x17, x11
        bic   x14, x14, x17             // not to self
1:      cbz   x14, 2f
        orr   x17, x9, x14
        msr   ICC_SGI1R_EL1, x17        // Aff1 = 0
2:      mov   x14, #1                   // cluster 1 target list
        lsl   x14, x14, x16
        sub   x14, x14, #1
        cmp   x12, #1
        b.ne  3f
        mov   x17, #1
        lsl   x17, x17, x11
        bic   x14, x14, x17
3:      cbz   x14, 4f
        orr   x17, x9, x14
        orr   x17, x17, #0x10000        // Aff1 = 1
        msr   ICC_SGI1R_EL1, x17
4:      // (no painting here any more: it ran with interrupts masked on every broadcast IPI)
        ldp   x1, x2, [sp, #0x10]
        ldp   x29, x30, [sp], #0x20
        ret
        .ltorg


// LavRec ("flight recorder"): "bl t_log" replaces "mrs x8, ICC_IAR1_EL1" in KiInterruptException.
// Every interrupt on every CPU appends {ELR_EL1 = interrupted PC, IAR, CNTVCT low 32} to a per-CPU
// 256-entry ring in the UNUSED TAIL of the "Display Reserved" region (phys 0x9F700000, mapped by
// t_hsnp, VA at G+8). Nobody else writes there, so it can be read after a forced reset at the next
// boot's initial KD break:   !dd [uc] 0x9f700000 L8 ; !dq [uc] 0x9f700100 L200 ; !dq [uc] 0x9f701100 L200
// Layout: +0 'LAVL', +4 boot count, +0x10 CPU0 index, +0x14 CPU1 index, +0x100 CPU0 ring, +0x1100 CPU1 ring.
// The boot CPU also runs a watchdog: if CPU1 logs nothing for 300 boot-CPU interrupts, brk into KD once.
        .global t_log
t_log:
        mrs   x8, ICC_IAR1_EL1
        stp   x9, x10, [sp, #-0x20]!
        stp   x11, x12, [sp, #0x10]
        adrp  x10, G
        add   x10, x10, :lo12:G
        ldr   x10, [x10, #8]
        cbz   x10, 9f
        mrs   x9, MPIDR_EL1
        ands  x9, x9, #0xffff
        cset  x9, ne                    // slot 0 = boot CPU, 1 = secondary
        add   x11, x10, #0x10
        ldr   w12, [x11, x9, lsl #2]
        add   w12, w12, #1
        str   w12, [x11, x9, lsl #2]
        sub   w12, w12, #1
        and   x12, x12, #255
        add   x11, x10, #0x100
        add   x11, x11, x9, lsl #12
        add   x11, x11, x12, lsl #4
        mrs   x12, ELR_EL1
        str   x12, [x11]
        str   w8, [x11, #8]
        mrs   x12, CNTVCT_EL0
        str   w12, [x11, #12]
        cbnz  x9, 9f
        ldr   w11, [x10, #0x14]         // CPU1 index
        cbz   w11, 9f
        adrp  x9, LOG
        add   x9, x9, :lo12:LOG
        ldr   w12, [x9, #4]
        cmp   w11, w12
        b.eq  3f
        str   w11, [x9, #4]
        str   wzr, [x9, #8]
        b     9f
3:      ldr   w12, [x9, #8]
        add   w12, w12, #1
        str   w12, [x9, #8]
        cmp   w12, #300
        b.ne  9f
        brk   #0xF000                   // KD: "CPU1 silent"
9:      ldp   x11, x12, [sp, #0x10]
        ldp   x9, x10, [sp], #0x20
        ret
