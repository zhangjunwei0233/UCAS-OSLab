#include <asm.h>
#include <csr.h>

ENTRY(setup_exception)

  /* [p2-task3] save exception_handler_entry into STVEC */
  la t0, exception_handler_entry
  csrw CSR_STVEC, t0

  /* [p2-task4] enable interrupts globally (timer, software, external) */
  li t0, SIE_STIE | SIE_SSIE | SIE_SEIE
  csrs CSR_SIE, t0

  jr ra

ENDPROC(setup_exception)
