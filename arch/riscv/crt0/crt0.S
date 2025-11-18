#include <asm.h>

.section ".entry_function","ax"
ENTRY(_start)

    /* TODO: [p1-task3] setup C runtime environment for the user program */

    // Clear .bss
    la t0, __bss_start
    la t1, __BSS_END__

    li t2, 0
    bss_loop:
        sd t2, (t0)
        addi t0, t0, 8
        blt t0, t1, bss_loop


    /* TODO: [p1-task3] enter main function */
    call main


    /************************************************************/
    /* TODO: [P3] call sys_exit */
    /************************************************************/
    call sys_exit

// while(1) loop, unreachable here
loop:
    wfi
    j loop

END(_start)
