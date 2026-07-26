#ifndef TRAP_H
#define TRAP_H

#include <stdint.h>

// Mirrors the field layout trap_arm.S builds on the stack before calling
// m_trap(). Field order and size (all uint32_t) must match the str offsets
// in asm_trap_vector exactly: epc=0, tval=4, cause=8, hart=12, status=16,
// frame=20.
struct trap_frame {
    uint32_t epc;     // faulting/return PC. Write a new value here before
                       // returning from m_trap() to redirect execution,
                       // exactly as the old RISC-V code did via its return
                       // value written to mepc.
    uint32_t tval;     // SCB->CFSR value (closest ARM analogue to RISC-V's mtval)
    uint32_t cause;    // cause tag set by the vector stub (hardfault=3, mm=4, bus=5, usage=6, ...)
    uint32_t hart;     // IPSR exception number (closest analogue to RISC-V's mhartid;
                        // NOT a real hart id, Cortex-M33 doesn't have one -- this
                        // is repurposed to identify which exception vector fired)
    uint32_t status;   // stacked xPSR at time of exception
    uint32_t *frame;   // pointer to the raw hardware-stacked exception frame:
                        // [r0,r1,r2,r3,r12,lr,pc,xpsr] -- use this if you need
                        // to inspect/modify other stacked registers directly
};

// New unified ARM entry point. Note the signature changed from RISC-V's
// 6 scalar arguments to a single struct pointer -- see trap_arm.S for why.
// To set a new return PC, write it into tf->epc before returning.
void m_trap(struct trap_frame *tf);

#endif // TRAP_ARM_H