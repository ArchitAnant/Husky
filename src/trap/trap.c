#include "trap.h"
#include <uart/uart.h>
#include "hardware/irq.h"

// ----------------------------------------------------------------------------
// ARM Cortex-M33 port of the RISC-V trap.c dispatcher.
//
// Key structural differences from the RISC-V version, explained inline
// where they matter:
//
// - RISC-V packed "is this an interrupt" into mcause bit 31. ARM has no
//   such bit -- instead, exception/IRQ numbers already live in one flat
//   space (IPSR / tf->hart here): 0-15 are core exceptions, 16+ are
//   external (peripheral) IRQs. So the old `is_async` split becomes a
//   simple `>= 16` check on tf->hart, no bit-masking needed.
//
// - RISC-V's per-cause-code sync trap switch (illegal instr, ecall,
//   page faults) doesn't map code-for-code onto ARM. ARM faults are
//   identified via specific core exception numbers (HardFault=3,
//   MemManage=4, BusFault=5, UsageFault=6 in IPSR numbering) combined
//   with detail bits in SCB->CFSR (tf->tval here) to know *why*.
//
// - RISC-V ecall handling incremented PC by a fixed 4 bytes to skip the
//   ecall instruction (safe since RISC-V instructions here are a fixed
//   4 bytes). Thumb-2 on Cortex-M33 is variable-length (2 or 4 bytes) --
//   manually adding a fixed offset to skip an instruction is unsafe.
//   SVCall on ARM doesn't need this at all: exception return naturally
//   resumes at the instruction *after* the `svc`, no PC adjustment
//   required. So there is no return_epc += N pattern here for SVCall.
// ----------------------------------------------------------------------------

// IPSR exception numbers we care about (core exceptions, not IRQs).
// Must match the cause tags set in trap_arm.S's vector stubs.
#define EXC_HARDFAULT   3
#define EXC_MEMFAULT    4
#define EXC_BUSFAULT    5
#define EXC_USAGEFAULT  6
#define EXC_SVCALL      11   // standard Cortex-M33 IPSR number for SVCall
#define EXC_EXTERNAL_IRQ_BASE 16

// SCB->CFSR bit layout (relevant subset). Full register is 32 bits:
// byte0 = MMFSR (MemManage), byte1 = BFSR (BusFault), byte2/3 = UFSR (UsageFault)
#define CFSR_UNDEFINSTR   (1u << 16)   // UsageFault: undefined instruction
#define CFSR_INVSTATE     (1u << 17)   // UsageFault: invalid state (e.g. bad EXC_RETURN)
#define CFSR_UNALIGNED    (1u << 24)   // UsageFault: unaligned access
#define CFSR_MMARVALID    (1u << 7)    // MemManage: MMFAR holds a valid fault address
#define CFSR_BFARVALID    (1u << 15)   // BusFault: BFAR holds a valid fault address

static inline uint32_t read_mmfar(void) {
    return *(volatile uint32_t *)0xE000ED34; // SCB->MMFAR
}

static inline uint32_t read_bfar(void) {
    return *(volatile uint32_t *)0xE000ED38; // SCB->BFAR
}

void m_trap(struct trap_frame *tf) {
    uint32_t epc      = tf->epc;
    uint32_t cfsr      = tf->tval;   // SCB->CFSR, set by trap_arm.S
    uint32_t exc_num   = tf->hart;   // IPSR exception number, set by trap_arm.S
    (void) tf->status;
    (void) tf->frame;

    if (exc_num >= EXC_EXTERNAL_IRQ_BASE) {
        // Peripheral IRQ path -- this part ports over cleanly since
        // irq_get_vtable_handler/irq_handler_t are Pico SDK abstractions,
        // already architecture-portable.
        uint irq_num = exc_num - EXC_EXTERNAL_IRQ_BASE;
        irq_handler_t sdk_handler = irq_get_vtable_handler(irq_num);

        if (sdk_handler) {
            sdk_handler(); // Let the SDK clear the hardware flag and queue data
        } else {
            os_uart_printf("[!] Unhandled Hardware IRQ: %d\r\n", irq_num);
        }
        // No PC adjustment needed: IRQ return naturally resumes the
        // interrupted code via hardware unstacking.
        return;
    }

    switch (exc_num) {
        case EXC_SVCALL:
            // Equivalent role to RISC-V's ecall cases. No manual PC
            // increment needed -- exception return already resumes at
            // the instruction after `svc`.
            os_uart_printf("SVCall @ 0x%x\r\n", epc);
            break;

        case EXC_USAGEFAULT:
            if (cfsr & CFSR_UNDEFINSTR) {
                os_uart_printf("Undefined instruction @ 0x%x: CFSR=0x%x\r\n", epc, cfsr);
                os_panic("Undefined Instruction Trap", __FILE__, __LINE__);
            } else if (cfsr & CFSR_INVSTATE) {
                os_uart_printf("Invalid exception state @ 0x%x: CFSR=0x%x\r\n", epc, cfsr);
                os_panic("Invalid State Trap", __FILE__, __LINE__);
            } else if (cfsr & CFSR_UNALIGNED) {
                os_uart_printf("Unaligned access @ 0x%x: CFSR=0x%x\r\n", epc, cfsr);
                os_panic("Unaligned Access Trap", __FILE__, __LINE__);
            } else {
                os_uart_printf("UsageFault @ 0x%x: CFSR=0x%x\r\n", epc, cfsr);
                os_panic("Usage Fault", __FILE__, __LINE__);
            }
            break;

        case EXC_MEMFAULT: {
            // Closest analogue to RISC-V's page faults (12/13/15) --
            // an MPU region violation rather than a paged-MMU fault,
            // since this target has no MMU.
            uint32_t addr = (cfsr & CFSR_MMARVALID) ? read_mmfar() : 0;
            os_uart_printf("MemManage fault @ 0x%x, addr=0x%x, CFSR=0x%x\r\n", epc, addr, cfsr);
            os_panic("MemManage Fault (MPU violation)", __FILE__, __LINE__);
            break;
        }

        case EXC_BUSFAULT: {
            uint32_t addr = (cfsr & CFSR_BFARVALID) ? read_bfar() : 0;
            os_uart_printf("BusFault @ 0x%x, addr=0x%x, CFSR=0x%x\r\n", epc, addr, cfsr);
            os_panic("Bus Fault", __FILE__, __LINE__);
            break;
        }

        case EXC_HARDFAULT:
            // Reached when a fault is escalated (e.g. a fault handler
            // itself faults, or fault handling is disabled for that
            // fault class). No specific recovery -- treat as fatal.
            os_uart_printf("HardFault @ 0x%x, CFSR=0x%x\r\n", epc, cfsr);
            os_panic("Hard Fault", __FILE__, __LINE__);
            break;

        default:
            os_uart_printf("Unhandled exception #%d @ 0x%x, CFSR=0x%x\r\n", exc_num, epc, cfsr);
            os_panic("Unhandled exception", __FILE__, __LINE__);
            break;
    }

    // For non-fatal cases (currently just SVCall), leave tf->epc unchanged --
    // no PC rewrite needed. If you later want m_trap to redirect execution,
    // write the new address into tf->epc here; trap_arm.S reads it back and
    // writes it into the hardware frame's PC slot before returning.
}