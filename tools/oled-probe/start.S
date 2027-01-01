/* STM32F407, Thumb only. The vector table is also the ROM GO target. */
.syntax unified
.cpu cortex-m4
.thumb
.section .vectors,"a",%progbits
.balign 512
.global vectors
vectors:
    .word __stack_top, Reset_Handler
    .rept 5                 /* NMI through UsageFault */
    .word Stop_Handler
    .endr
    .space 16, 0            /* reserved 7..10 */
    .word Stop_Handler, Stop_Handler, 0, Stop_Handler, Stop_Handler
    .rept 82                /* WWDG to FPU */
    .word Stop_Handler
    .endr
    .space 120, 0           /* pad to 128 words */

.section .boot,"ax",%progbits
.thumb_func
.global Reset_Handler
Reset_Handler:
    cpsid i
    movs r0, #0
    msr control, r0
    isb
    ldr r1, =__stack_top
    msr msp, r1
    ldr r1, =0xe000e010      /* disable any inherited SysTick */
    str r0, [r1]
    ldr r1, =0xe000ed08
    ldr r2, =vectors
    str r2, [r1]
    dsb
    isb
    bl probe
.global Idle
Idle:
    wfi
    b Idle

.thumb_func
.global Stop_Handler
Stop_Handler:
    cpsid i
    bl emergency_off
    ldr r1, =__status
    ldr r0, =0xdead0000
    mrs r2, ipsr
    orrs r0, r2
    str r0, [r1]
    b Idle
.ltorg
