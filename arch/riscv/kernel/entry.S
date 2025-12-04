#include <asm.h>
#include <csr.h>
#include <asm/regs.h>

.macro SAVE_CONTEXT
  /* TODO: [p2-task3] save all general purpose registers here! */
  /* HINT: Pay attention to the function of tp and sp, and save them carefully! */

  /* Kernel stack pointer lives in sscratch when coming from user mode */
  csrrw sp, CSR_SSCRATCH, sp

  /* Spill general-purpose registers to the trap frame */
  sd zero, OFFSET_REG_ZERO(sp)
  sd ra, OFFSET_REG_RA(sp)
  sd gp, OFFSET_REG_GP(sp)
  sd tp, OFFSET_REG_TP(sp)
  sd t0, OFFSET_REG_T0(sp)
  sd t1, OFFSET_REG_T1(sp)
  sd t2, OFFSET_REG_T2(sp)
  sd s0, OFFSET_REG_S0(sp)
  sd s1, OFFSET_REG_S1(sp)
  sd a0, OFFSET_REG_A0(sp)
  sd a1, OFFSET_REG_A1(sp)
  sd a2, OFFSET_REG_A2(sp)
  sd a3, OFFSET_REG_A3(sp)
  sd a4, OFFSET_REG_A4(sp)
  sd a5, OFFSET_REG_A5(sp)
  sd a6, OFFSET_REG_A6(sp)
  sd a7, OFFSET_REG_A7(sp)
  sd s2, OFFSET_REG_S2(sp)
  sd s3, OFFSET_REG_S3(sp)
  sd s4, OFFSET_REG_S4(sp)
  sd s5, OFFSET_REG_S5(sp)
  sd s6, OFFSET_REG_S6(sp)
  sd s7, OFFSET_REG_S7(sp)
  sd s8, OFFSET_REG_S8(sp)
  sd s9, OFFSET_REG_S9(sp)
  sd s10, OFFSET_REG_S10(sp)
  sd s11, OFFSET_REG_S11(sp)
  sd t3, OFFSET_REG_T3(sp)
  sd t4, OFFSET_REG_T4(sp)
  sd t5, OFFSET_REG_T5(sp)
  sd t6, OFFSET_REG_T6(sp)

  /* Save privileged CSRs */
  csrr t0, CSR_SSTATUS
  sd t0, OFFSET_REG_SSTATUS(sp)
  csrr t0, CSR_SEPC
  sd t0, OFFSET_REG_SEPC(sp)
  csrr t0, CSR_STVAL
  sd t0, OFFSET_REG_SBADADDR(sp)
  csrr t0, CSR_SCAUSE
  sd t0, OFFSET_REG_SCAUSE(sp)

  /* Persist user stack pointer and PCB metadata */
  csrr t0, CSR_SSCRATCH
  sd t0, OFFSET_REG_SP(sp)
  sd sp, PCB_KERNEL_SP(tp)
  sd t0, PCB_USER_SP(tp)
  csrw CSR_SSCRATCH, sp

  /*
   * Disable user-mode memory access as it should only be set in the
   * actual user copy routines.
   *
   * Disable the FPU to detect illegal usage of floating point in kernel
   * space.
   */
  li t0, SR_SUM | SR_FS
  csrc CSR_SSTATUS, t0

.endm

.macro RESTORE_CONTEXT
  /* TODO: Restore all general purpose registers and sepc, sstatus */
  /* HINT: Pay attention to sp again! */
  mv t6, sp

  /* Pull saved user stack pointer first */
  ld t0, OFFSET_REG_SP(t6)

  /* Restore supervisor CSRs */
  ld t1, OFFSET_REG_SSTATUS(t6)
  csrw CSR_SSTATUS, t1
  ld t1, OFFSET_REG_SEPC(t6)
  csrw CSR_SEPC, t1

  /* Restore general-purpose registers except sp/t0/t6 */
  ld ra, OFFSET_REG_RA(t6)
  ld gp, OFFSET_REG_GP(t6)
  ld tp, OFFSET_REG_TP(t6)
  ld t1, OFFSET_REG_T1(t6)
  ld t2, OFFSET_REG_T2(t6)
  ld s0, OFFSET_REG_S0(t6)
  ld s1, OFFSET_REG_S1(t6)
  ld a0, OFFSET_REG_A0(t6)
  ld a1, OFFSET_REG_A1(t6)
  ld a2, OFFSET_REG_A2(t6)
  ld a3, OFFSET_REG_A3(t6)
  ld a4, OFFSET_REG_A4(t6)
  ld a5, OFFSET_REG_A5(t6)
  ld a6, OFFSET_REG_A6(t6)
  ld a7, OFFSET_REG_A7(t6)
  ld s2, OFFSET_REG_S2(t6)
  ld s3, OFFSET_REG_S3(t6)
  ld s4, OFFSET_REG_S4(t6)
  ld s5, OFFSET_REG_S5(t6)
  ld s6, OFFSET_REG_S6(t6)
  ld s7, OFFSET_REG_S7(t6)
  ld s8, OFFSET_REG_S8(t6)
  ld s9, OFFSET_REG_S9(t6)
  ld s10, OFFSET_REG_S10(t6)
  ld s11, OFFSET_REG_S11(t6)
  ld t3, OFFSET_REG_T3(t6)
  ld t4, OFFSET_REG_T4(t6)
  ld t5, OFFSET_REG_T5(t6)

  /* Prepare sscratch for the next trap and swap back to user stack */
  csrw CSR_SSCRATCH, t6
  mv sp, t0

  /* Finally restore temporaries used as scratch */
  ld t0, OFFSET_REG_T0(t6)
  ld t6, OFFSET_REG_T6(t6)
.endm

.macro SAVE_CONTEXT_NESTED
  /*
   * Nested traps run while we are already executing inside the kernel.
   * Stay on the existing kernel stack and carve out a fresh trap frame
   * so we can unwind back to the interrupted kernel context safely.
   */
  addi sp, sp, -(OFFSET_SIZE)

  /* Spill general-purpose registers to the new trap frame */
  sd zero, OFFSET_REG_ZERO(sp)
  sd ra, OFFSET_REG_RA(sp)
  sd gp, OFFSET_REG_GP(sp)
  sd tp, OFFSET_REG_TP(sp)
  sd t0, OFFSET_REG_T0(sp)
  sd t1, OFFSET_REG_T1(sp)
  sd t2, OFFSET_REG_T2(sp)
  sd s0, OFFSET_REG_S0(sp)
  sd s1, OFFSET_REG_S1(sp)
  sd a0, OFFSET_REG_A0(sp)
  sd a1, OFFSET_REG_A1(sp)
  sd a2, OFFSET_REG_A2(sp)
  sd a3, OFFSET_REG_A3(sp)
  sd a4, OFFSET_REG_A4(sp)
  sd a5, OFFSET_REG_A5(sp)
  sd a6, OFFSET_REG_A6(sp)
  sd a7, OFFSET_REG_A7(sp)
  sd s2, OFFSET_REG_S2(sp)
  sd s3, OFFSET_REG_S3(sp)
  sd s4, OFFSET_REG_S4(sp)
  sd s5, OFFSET_REG_S5(sp)
  sd s6, OFFSET_REG_S6(sp)
  sd s7, OFFSET_REG_S7(sp)
  sd s8, OFFSET_REG_S8(sp)
  sd s9, OFFSET_REG_S9(sp)
  sd s10, OFFSET_REG_S10(sp)
  sd s11, OFFSET_REG_S11(sp)
  sd t3, OFFSET_REG_T3(sp)
  sd t4, OFFSET_REG_T4(sp)
  sd t5, OFFSET_REG_T5(sp)
  sd t6, OFFSET_REG_T6(sp)

  /* Save privileged CSRs for the interrupted kernel context */
  csrr t0, CSR_SSTATUS
  sd t0, OFFSET_REG_SSTATUS(sp)
  csrr t0, CSR_SEPC
  sd t0, OFFSET_REG_SEPC(sp)
  csrr t0, CSR_STVAL
  sd t0, OFFSET_REG_SBADADDR(sp)
  csrr t0, CSR_SCAUSE
  sd t0, OFFSET_REG_SCAUSE(sp)

  /* Remember the interrupted kernel stack pointer for RESTORE */
  addi t0, sp, OFFSET_SIZE
  sd t0, OFFSET_REG_SP(sp)

  /*
   * Harden nested handlers the same way as user traps: drop SUM/FS so the
   * kernel must explicitly opt-in before touching user memory or FP state.
   */
  li t0, SR_SUM | SR_FS
  csrc CSR_SSTATUS, t0
.endm

.macro RESTORE_CONTEXT_NESTED
  mv t6, sp

  /* Recreate the interrupted kernel sp */
  ld t0, OFFSET_REG_SP(t6)

  /* Restore supervisor CSRs */
  ld t1, OFFSET_REG_SSTATUS(t6)
  csrw CSR_SSTATUS, t1
  ld t1, OFFSET_REG_SEPC(t6)
  csrw CSR_SEPC, t1

  /* Restore general-purpose registers except sp/t0/t6 */
  ld ra, OFFSET_REG_RA(t6)
  ld gp, OFFSET_REG_GP(t6)
  ld tp, OFFSET_REG_TP(t6)
  ld t1, OFFSET_REG_T1(t6)
  ld t2, OFFSET_REG_T2(t6)
  ld s0, OFFSET_REG_S0(t6)
  ld s1, OFFSET_REG_S1(t6)
  ld a0, OFFSET_REG_A0(t6)
  ld a1, OFFSET_REG_A1(t6)
  ld a2, OFFSET_REG_A2(t6)
  ld a3, OFFSET_REG_A3(t6)
  ld a4, OFFSET_REG_A4(t6)
  ld a5, OFFSET_REG_A5(t6)
  ld a6, OFFSET_REG_A6(t6)
  ld a7, OFFSET_REG_A7(t6)
  ld s2, OFFSET_REG_S2(t6)
  ld s3, OFFSET_REG_S3(t6)
  ld s4, OFFSET_REG_S4(t6)
  ld s5, OFFSET_REG_S5(t6)
  ld s6, OFFSET_REG_S6(t6)
  ld s7, OFFSET_REG_S7(t6)
  ld s8, OFFSET_REG_S8(t6)
  ld s9, OFFSET_REG_S9(t6)
  ld s10, OFFSET_REG_S10(t6)
  ld s11, OFFSET_REG_S11(t6)
  ld t3, OFFSET_REG_T3(t6)
  ld t4, OFFSET_REG_T4(t6)
  ld t5, OFFSET_REG_T5(t6)

  /* Restore the kernel stack pointer for the interrupted context */
  mv sp, t0

  /* Finally restore temporaries used as scratch */
  ld t0, OFFSET_REG_T0(t6)
  ld t6, OFFSET_REG_T6(t6)
.endm

ENTRY(enable_preempt)
  li t0, SIE_STIE
  csrs CSR_SIE, t0
  jr ra
ENDPROC(enable_preempt)

ENTRY(disable_preempt)
  li t0, SIE_STIE
  csrc CSR_SIE, t0
  jr ra
ENDPROC(disable_preempt)

ENTRY(enable_interrupt)
  li t0, SR_SIE
  csrs CSR_SSTATUS, t0
  jr ra
ENDPROC(enable_interrupt)

ENTRY(disable_interrupt)
  li t0, SR_SIE
  csrc CSR_SSTATUS, t0
  jr ra
ENDPROC(disable_interrupt)

// NOTE: the address of previous pcb in a0
// NOTE: the address of next pcb in a1
ENTRY(switch_to)
  addi sp, sp, -(SWITCH_TO_SIZE)

  /* TODO: [p2-task1] save all callee save registers on kernel stack,
   * see the definition of `struct switchto_context` in sched.h*/

  // Save callee-saved registers into previous PCB's context frame
  sd ra, SWITCH_TO_RA(sp)
  addi t0, sp, SWITCH_TO_SIZE
  sd t0, SWITCH_TO_SP(sp)
  sd s0, SWITCH_TO_S0(sp)
  sd s1, SWITCH_TO_S1(sp)
  sd s2, SWITCH_TO_S2(sp)
  sd s3, SWITCH_TO_S3(sp)
  sd s4, SWITCH_TO_S4(sp)
  sd s5, SWITCH_TO_S5(sp)
  sd s6, SWITCH_TO_S6(sp)
  sd s7, SWITCH_TO_S7(sp)
  sd s8, SWITCH_TO_S8(sp)
  sd s9, SWITCH_TO_S9(sp)
  sd s10, SWITCH_TO_S10(sp)
  sd s11, SWITCH_TO_S11(sp)

  // Remember the frame base in previous PCB
  sd sp, PCB_KERNEL_SP(a0)

  /* TODO: [p2-task1] restore all callee save registers from kernel stack,
   * see the definition of `struct switchto_context` in sched.h*/

  // Load next PCB's saved context frame
  ld t1, PCB_KERNEL_SP(a1)
  ld ra, SWITCH_TO_RA(t1)
  ld t0, SWITCH_TO_SP(t1)
  ld s0, SWITCH_TO_S0(t1)
  ld s1, SWITCH_TO_S1(t1)
  ld s2, SWITCH_TO_S2(t1)
  ld s3, SWITCH_TO_S3(t1)
  ld s4, SWITCH_TO_S4(t1)
  ld s5, SWITCH_TO_S5(t1)
  ld s6, SWITCH_TO_S6(t1)
  ld s7, SWITCH_TO_S7(t1)
  ld s8, SWITCH_TO_S8(t1)
  ld s9, SWITCH_TO_S9(t1)
  ld s10, SWITCH_TO_S10(t1)
  ld s11, SWITCH_TO_S11(t1)
  mv sp, t0

  // Move tp to point to current thread
  mv tp, a1

  // Jump to ra
  jr ra
ENDPROC(switch_to)

ENTRY(ret_from_exception)

  /* Restore the normal user-mode trap vector before returning to user. */
  la t0, exception_handler_entry
  csrw CSR_STVEC, t0

  /* [p3-task3] */
  call unlock_kernel

  /* [p2-task3] restore context via provided macro and return to sepc */
  /* remember to check your sp, does it point to the right address? */
  RESTORE_CONTEXT
  sret
ENDPROC(ret_from_exception)

ENTRY(ret_from_kernel_exception)
  /*
   * Nested traps never took the big-kernel lock again, so just unwind the
   * kernel context and resume the interrupted handler.
   */
  RESTORE_CONTEXT_NESTED
  sret
ENDPROC(ret_from_kernel_exception)

ENTRY(exception_handler_entry)

  /* [p2-task3] save context via the provided macro */
  SAVE_CONTEXT

  /*
   * Nested traps that occur while we are still in the kernel must avoid
   * clobbering the user trap frame. Point stvec at the dedicated kernel
   * handler until we finish servicing this trap and prepare to return.
   */
  la t0, kernel_exception_handler_entry
  csrw CSR_STVEC, t0

  /* [p3-task3] try to acquire kernel lock */
  call lock_kernel

  /* [p2-task3] load ret_from_exception into $ra so that we can return to
   * ret_from_exception when interrupt_help complete.
   */
  la t0, ret_from_exception
  mv ra, t0


  /* [p2-task3] call interrupt_helper
   * NOTE: don't forget to pass parameters for it.
   */
  mv a0, sp
  csrr a1, CSR_STVAL
  csrr a2, CSR_SCAUSE
  la t0, interrupt_helper
  jr t0


ENDPROC(exception_handler_entry)

ENTRY(kernel_exception_handler_entry)
  /*
   * This entry point handles traps that fire while already inside the kernel:
   * take a fresh trap frame on the current stack and chain directly back to
   * the top-level handler without touching sscratch or the BKL.
   */
  SAVE_CONTEXT_NESTED

  la t0, ret_from_kernel_exception
  mv ra, t0

  mv a0, sp
  csrr a1, CSR_STVAL
  csrr a2, CSR_SCAUSE
  la t0, interrupt_helper
  jr t0
ENDPROC(kernel_exception_handler_entry)
