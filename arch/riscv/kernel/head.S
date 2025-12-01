/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2012 Regents of the University of California
 */

#include <asm.h>
#include <csr.h>

#define KERNEL_STACK		0xffffffc050500000

.section ".entry_function","ax"
ENTRY(_start)
  /* Mask all interrupts */
  csrw CSR_SIE, zero
  csrw CSR_SIP, zero

  // [p3-task3] only main core clears BSS section
  csrr t0, CSR_MHARTID
  bnez t0, clear_bss_done

  /* [p1-task2] clear BSS for flat non-ELF images */
  la t0, __bss_start
  la t1, __BSS_END__

  li a0, 0
  bss_loop:
    sd a0, (t0)
    addi t0, t0, 8
    blt t0, t1, bss_loop

  clear_bss_done:

  /* [p1-task2] setup C environment */
  /* allocate a dedicated bootstrap stack per hart */
  csrr t1, CSR_MHARTID
  slli t1, t1, 13         /* 2 * PAGE_SIZE offset per hart, page size 4096 */
  li sp, KERNEL_STACK
  add sp, sp, t1


  call main


loop:
  wfi
  j loop

END(_start)
