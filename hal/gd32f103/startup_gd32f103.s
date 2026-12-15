/*
 * startup_gd32f103.s — vector table + reset handler for GD32F103 (Cortex-M3).
 *
 * The linker places .isr_vector at 0x08006800 (app slot start):
 *   word0 = initial MSP (top of RAM, in SRAM — vendor bootloader check)
 *   word1 = Reset_Handler (the vendor bootloader jumps here)
 * Reset_Handler: set MSP, copy .data, zero .bss, SystemInit (clock/VTOR/
 * SysTick), main, hang. Peripheral IRQ vectors default to Default_Handler
 * (the banner test enables no interrupts).
 *
 * Part of open-genmitsu. GPLv3.
 */
    .syntax unified
    .cpu cortex-m3
    .thumb

/* ---- Vector table (placed at 0x08006800 by the linker) ---- */
    .section .isr_vector, "a", %progbits
    .word _estack                 /* 0x08006800: initial SP */
    .word Reset_Handler           /* 0x08006804: reset vector */
    .word NMI_Handler
    .word HardFault_Handler
    .word MemManage_Handler
    .word BusFault_Handler
    .word UsageFault_Handler
    .word 0                       /* reserved 4-7 */
    .word 0
    .word 0
    .word 0
    .word SVC_Handler
    .word DebugMon_Handler
    .word 0                       /* reserved */
    .word PendSV_Handler
    .word SysTick_Handler
    /* Peripheral IRQs. IRQ28 (TIM2, vector index 44) = stepper step-rate ISR,
       IRQ29 (TIM3, vector index 45) = step-pulse-reset ISR, and IRQ37 (USART1,
       vector index 53) = host-UART RX/TX dispatcher are wired to the native
       engines (stepper_gd32.c / serial_gd32.c) via the weak aliases below; every
       other IRQ defaults (banner/iotest link neither engine and use none). */
    /* IRQ7 (EXTI line 1, vector index 23) = MPG encoder B (PA1). It sits
       inside the leading .rept, so the block is rebuilt AGAIN: IRQ0-6
       default, EXTI1 at IRQ7, EXTI2 at IRQ8, IRQ9-27 default. (MPG
       discovery, 2026-12-12; GD32 UM Table 6-2: EXTI line1 = IRQ7 —
       cross-checked against the stock firmware's IRQ7 handler.) */
    .rept 7                  /* IRQ0-6 = vector index 16-22              */
    .word Default_Handler
    .endr
    .word EXTI1_IRQHandler   /* IRQ7  = vector index 23: MPG encoder B (EXTI line 1) */
    .word EXTI2_IRQHandler   /* IRQ8  = vector index 24: E-stop (EXTI line 2) */
    .rept 19                 /* IRQ9-27 = vector index 25-43             */
    .word Default_Handler
    .endr
    .word TIM2_IRQHandler    /* IRQ28 = vector index 44: step-rate ISR   */
    .word TIM3_IRQHandler    /* IRQ29 = vector index 45: pulse-reset ISR */
    .rept 7                  /* IRQ30-36 = vector index 46-52            */
    .word Default_Handler
    .endr
    .word USART1_IRQHandler  /* IRQ37 = vector index 53: host UART RX/TX */
    .rept 4                  /* IRQ38-41 = vector index 54-57            */
    .word Default_Handler
    .endr

/* ---- Exception aliases -> Default_Handler ---- */
    .section .text
    .thumb_func
    .weak NMI_Handler
    .thumb_set NMI_Handler, Default_Handler
    .weak HardFault_Handler
    .thumb_set HardFault_Handler, Default_Handler
    .weak MemManage_Handler
    .thumb_set MemManage_Handler, Default_Handler
    .weak BusFault_Handler
    .thumb_set BusFault_Handler, Default_Handler
    .weak UsageFault_Handler
    .thumb_set UsageFault_Handler, Default_Handler
    .weak SVC_Handler
    .thumb_set SVC_Handler, Default_Handler
    .weak DebugMon_Handler
    .thumb_set DebugMon_Handler, Default_Handler
    .weak PendSV_Handler
    .thumb_set PendSV_Handler, Default_Handler
    .weak SysTick_Handler
    .thumb_set SysTick_Handler, Default_Handler
    /* Stepper engine ISRs (M2(b)). Weak so banner/iotest (which do not link
       stepper_gd32.c) still resolve to Default_Handler; the firmware build's
       strong TIM2_IRQHandler/TIM3_IRQHandler in stepper_gd32.c override these. */
    .weak TIM2_IRQHandler
    .thumb_set TIM2_IRQHandler, Default_Handler
    .weak TIM3_IRQHandler
    .thumb_set TIM3_IRQHandler, Default_Handler
    /* Host-UART dispatcher (M2(c)). Weak so banner/iotest (which do not link
       serial_gd32.c) still resolve to Default_Handler; the firmware build's
       strong USART1_IRQHandler in serial_gd32.c overrides this. */
    .weak USART1_IRQHandler
    .thumb_set USART1_IRQHandler, Default_Handler
    /* E-stop (EXTI line 2, IRQ8). Weak so banner/iotest (which do not link
       estop_gd32.c) still resolve to Default_Handler; the firmware build's
       strong EXTI2_IRQHandler in estop_gd32.c overrides this. */
    .weak EXTI2_IRQHandler
    .thumb_set EXTI2_IRQHandler, Default_Handler
    /* MPG encoder B (EXTI line 1, IRQ7). Weak so banner/iotest/mpgtest
       (which do not link mpg_gd32.c) still resolve to Default_Handler; the
       firmware build's strong EXTI1_IRQHandler in mpg_gd32.c overrides this. */
    .weak EXTI1_IRQHandler
    .thumb_set EXTI1_IRQHandler, Default_Handler

/* ---- Reset handler ---- */
    .thumb_func
    .global Reset_Handler
Reset_Handler:
    /* Bootloader sets MSP before jumping; set it explicitly for standalone safety. */
    LDR   SP, =_estack

    /* Copy .data from flash (LMA = _sidata) to RAM (VMA = _sdata .. _edata). */
    LDR   r0, =_sidata
    LDR   r1, =_sdata
    LDR   r2, =_edata
    B     .Ldata_check
.Ldata_copy:
    LDR   r3, [r0], #4
    STR   r3, [r1], #4
.Ldata_check:
    CMP   r1, r2
    BCC   .Ldata_copy

    /* Zero .bss (_sbss .. _ebss). */
    LDR   r1, =_sbss
    LDR   r2, =_ebss
    MOVS  r3, #0
    B     .Lbss_check
.Lbss_zero:
    STR   r3, [r1], #4
.Lbss_check:
    CMP   r1, r2
    BCC   .Lbss_zero

    /* Clock + system init (sets VTOR, PLL, SysTick). */
    BL    SystemInit
    /* Enter main. */
    BL    main
    /* main returned — hang. */
.Lhang:
    B     .Lhang

/* ---- Default handler (infinite loop; safe fallback) ---- */
    .thumb_func
    .global Default_Handler
Default_Handler:
    B     Default_Handler

    .end
