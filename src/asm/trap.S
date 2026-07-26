.syntax unified
.cpu cortex-m33
.thumb

.section .text
.align 2

// ----------------------------------------------------------------------------
// Shared ARM exception entry point.
//
// RISC-V (old) called: m_trap(epc, tval, cause, hart, status, frame)
//   -- 6 scalar args fit fine in RISC-V's a0-a7 argument registers.
//
// ARM AAPCS only has 4 argument registers (r0-r3); passing 6 scalars means
// hand-rolling stack-argument passing in assembly, which is fragile and easy
// to get subtly wrong (alignment, arg order). Instead, we build a small
// on-stack struct holding the same 6 fields and pass ONE pointer to it in
// r0. This is both simpler asm and a cleaner C signature:
//
//   void m_trap(struct trap_frame *tf);
//
// where struct trap_frame is (see trap_arm.h):
//   struct trap_frame {
//       uint32_t epc;
//       uint32_t tval;
//       uint32_t cause;
//       uint32_t hart;
//       uint32_t status;
//       uint32_t *frame;   // pointer to the raw hardware-stacked frame
//   };
//
// m_trap may still write a new PC by storing into tf->epc; we read it back
// out after the call and write it into the hardware frame's PC slot before
// returning, exactly mirroring the old `csrw mepc, a0` behavior.
// ----------------------------------------------------------------------------
.global asm_trap_vector
.thumb_func
asm_trap_vector:
    mov r7, r0                  // stash incoming cause tag from the stub

    // Find the auto-stacked hardware exception frame via EXC_RETURN (lr):
    // bit 2 clear -> MSP was in use, set -> PSP was in use.
    tst lr, #4
    ite eq
    mrseq r1, msp
    mrsne r1, psp
    // r1 -> hardware frame: [r0,r1,r2,r3,r12,lr,pc,xpsr]

    ldr r4, [r1, #24]           // r4 = stacked PC   (-> epc)
    ldr r2, =0xE000ED28         // SCB->CFSR address
    ldr r5, [r2]                // r5 = CFSR         (-> tval-equivalent)
    mrs r6, ipsr                // r6 = IPSR excpt#  (-> hart-equivalent)
    ldr r2, [r1, #28]           // r2 = stacked xPSR (-> status)

    // Build struct trap_frame on our own stack:
    //   [sp+0]=epc [sp+4]=tval [sp+8]=cause [sp+12]=hart [sp+16]=status [sp+20]=frame_ptr
    // 6 words = 24 bytes, already 8-byte aligned.
    sub sp, sp, #24
    str r4, [sp, #0]            // epc
    str r5, [sp, #4]            // tval
    str r7, [sp, #8]            // cause
    str r6, [sp, #12]           // hart
    str r2, [sp, #16]           // status
    str r1, [sp, #20]           // frame (pointer to raw hw frame)

    mov r0, sp                  // a0 = &trap_frame

    push {r8, lr}                // push 2 words (8 bytes) to preserve 8-byte
                                  // alignment across the call -- 24 (struct)
                                  // + 8 (this push) = 32, still 8-aligned
    bl m_trap
    pop {r8, lr}

    // m_trap may have written a new PC into tf->epc (sp+0); read it back
    // and write it into the hardware frame's PC slot (frame is still at
    // sp+20, but frame itself, i.e. r1's old value, is what we need).
    ldr r0, [sp, #0]            // new epc
    ldr r1, [sp, #20]           // original hw frame pointer
    str r0, [r1, #24]           // write back into frame's PC slot

    add sp, sp, #24             // tear down our trap_frame

    // Return from exception: branching to EXC_RETURN in lr triggers
    // hardware unstacking (the mret-equivalent).
    bx lr

// ----------------------------------------------------------------------------
// Individual NVIC vector stubs. Each tags a cause number in r0 and falls
// into the shared handler above. Extend/renumber to match trap.c's dispatch
// table (add SVCall, PendSV, SysTick, or specific IRQn entries as needed).
// ----------------------------------------------------------------------------
.global hardfault_entry
.thumb_func
hardfault_entry:
    movs r0, #3          // cause tag - keep numbering in sync with trap.c
    b asm_trap_vector

.global mm_fault_entry
.thumb_func
mm_fault_entry:
    movs r0, #4
    b asm_trap_vector

.global bus_fault_entry
.thumb_func
bus_fault_entry:
    movs r0, #5
    b asm_trap_vector

.global usage_fault_entry
.thumb_func
usage_fault_entry:
    movs r0, #6
    b asm_trap_vector

.global svcall_entry
.thumb_func
svcall_entry:
    movs r0, #11         // must match EXC_SVCALL in trap.c
    b asm_trap_vector