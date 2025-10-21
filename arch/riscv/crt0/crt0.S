#include <asm.h>

.section ".entry_function","ax"
ENTRY(_start)

    /* TODO: [p1-task3] setup C runtime environment for the user program */

    // Clear .bss
    la t0, __bss_start
    la t1, __BSS_END__

    li a0, 0
    bss_loop:
        sd a0, (t0)
        addi t0, t0, 8
        blt t0, t1, bss_loop

    // Push return addr into stack
    addi sp, sp, -4
    sw ra, 0(sp)


    /* TODO: [p1-task3] enter main function */
    call main


    /* TODO: [p1-task3] finish task and return to the kernel, replace this in p3-task2! */

    // Pop return addr and return
    lw ra, 0(sp)
    addi sp, sp, 4
    ret

    /************************************************************/
    /* Do not touch this comment. Reserved for future projects. */
    /************************************************************/
// while(1) loop, unreachable here
loop:
    wfi
    j loop

END(_start)
