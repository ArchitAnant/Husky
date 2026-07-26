#include <stdint.h>
#include <string.h>
#include <uart/uart.h>
#include <init/shell/shell.h>
#include <mm/pages/page.h>
#include <mm/kmalloc/kmalloc.h>
#include <trap/trap.h>
#include "pico/stdlib.h"
#include "tusb.h"

#include "hardware/timer.h"
#include "device/usbd.h"
#include "hardware/regs/addressmap.h"
#include "hardware/regs/otp.h"
#include "hardware/regs/psm.h"
#include "hardware/structs/sio.h"

#define TIMEOUT_RELOAD 100000000u

// Helper to flash default hardware LED once
void blink_test(void) {
    const uint LED_PIN = PICO_DEFAULT_LED_PIN;
    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);
    
    gpio_put(LED_PIN, 1);
    sleep_ms(500);
    gpio_put(LED_PIN, 0);
    sleep_ms(500);
}

bool boot_core1_as_riscv(void* payload_address, uint32_t stack_pointer) {
    #define ADDR_PSM_BASE             0x40020000u
    #define OFF_PSM_FRCE_OFF          0x00000008u
    #define PROC1_BIT                 (1u << 16)

    #define ADDR_OTP_BASE             0x40120000u
    #define OFF_OTP_ARCHSEL           0x00000158u
    #define OFF_OTP_ARCHSEL_STATUS    0x0000015cu

    #define ADDR_SIO_BASE             0xd0000000u
    #define SIO_FIFO_ST               ((volatile uint32_t *)(ADDR_SIO_BASE + 0x050u))
    #define SIO_FIFO_WR               ((volatile uint32_t *)(ADDR_SIO_BASE + 0x054u))
    #define SIO_FIFO_RD               ((volatile uint32_t *)(ADDR_SIO_BASE + 0x058u))

    #define SIO_FIFO_ST_VLD_BIT       (1u << 0)   // RX valid
    #define SIO_FIFO_ST_RDY_BIT       (1u << 1)   // TX ready
    #define CORE1_ARCHSEL_BIT         (1u << 1)   // per your mapping
    #define LOCAL_TIMEOUT_RELOAD      TIMEOUT_RELOAD

    volatile uint32_t *psm_frce_off     = (volatile uint32_t *)(ADDR_PSM_BASE + OFF_PSM_FRCE_OFF);
    volatile uint32_t *psm_frce_off_set = (volatile uint32_t *)(ADDR_PSM_BASE + OFF_PSM_FRCE_OFF + 0x2000u);
    volatile uint32_t *psm_frce_off_clr = (volatile uint32_t *)(ADDR_PSM_BASE + OFF_PSM_FRCE_OFF + 0x3000u);
    volatile uint32_t *archsel          = (volatile uint32_t *)(ADDR_OTP_BASE + OFF_OTP_ARCHSEL);
    volatile uint32_t *archsel_status   = (volatile uint32_t *)(ADDR_OTP_BASE + OFF_OTP_ARCHSEL_STATUS);

    if (!payload_address) {
        os_uart_puts("  -> [!] ERROR: payload_address is NULL\r\n");
        return false;
    }

    // Optional ABI hygiene warning
    if ((stack_pointer & 0xFu) != 0u) {
        os_uart_puts("  -> [!] WARNING: stack_pointer not 16-byte aligned\r\n");
    }

    // 1) Force core1 off
    os_uart_puts("  -> [1] Forcing Core 1 Off...\r\n");
    *psm_frce_off_set = PROC1_BIT;
    __asm volatile("dsb sy" ::: "memory");

    uint32_t timeout = LOCAL_TIMEOUT_RELOAD;
    while (((*psm_frce_off) & PROC1_BIT) == 0u) {
        if (--timeout == 0u) {
            os_uart_puts("  -> [!] ERROR: timeout waiting for core1 force-off ack\r\n");
            return false;
        }
        __asm volatile("nop");
    }

    // 2) Select RISC-V for core1 while held off
    os_uart_puts("  -> [2] Selecting RISC-V Architecture...\r\n");
    uint32_t arch_before = *archsel;
    *archsel = arch_before | CORE1_ARCHSEL_BIT;
    __asm volatile("dsb sy" ::: "memory");
    __asm volatile("isb" ::: "memory");

    // 3) Release core1
    os_uart_puts("  -> [3] Releasing Core 1...\r\n");
    *psm_frce_off_clr = PROC1_BIT;
    __asm volatile("dsb sy" ::: "memory");

    // Optional sanity: wait until OFF bit clears (if hardware reflects it)
    timeout = LOCAL_TIMEOUT_RELOAD;
    while (((*psm_frce_off) & PROC1_BIT) != 0u) {
        if (--timeout == 0u) {
            os_uart_puts("  -> [!] WARNING: core1 OFF bit did not clear in time\r\n");
            break; // non-fatal; continue to ROM wake check
        }
        __asm volatile("nop");
    }

    // 4) Wait for BootROM initial 0 token
    os_uart_puts("  -> [4] Waiting for BootROM wake token...\r\n");
    timeout = LOCAL_TIMEOUT_RELOAD;
    while (((*SIO_FIFO_ST) & SIO_FIFO_ST_VLD_BIT) == 0u) {
        if (--timeout == 0u) {
            os_uart_puts("  -> [!] ERROR: timeout waiting for BootROM wake token\r\n");
            return false;
        }
        __asm volatile("nop");
    }

    uint32_t wakeup_val = *SIO_FIFO_RD;
    if (wakeup_val != 0u) {
        os_uart_puts("  -> [!] WARNING: BootROM wake token != 0\r\n");
    }

    // Optional arch status check (polarity can vary by interpretation/docs)
    uint32_t st = *archsel_status;
    os_uart_printf("  -> ARCHSEL=0x%08lx ARCHSEL_STATUS=0x%08lx\r\n",
                   (unsigned long)*archsel, (unsigned long)st);

    // 5) SDK-style 6-word handshake
    os_uart_puts("  -> [5] Executing 6-word handshake...\r\n");
    const uint32_t cmd_sequence[6] = {
        0u,
        0u,
        1u,
        (uint32_t)(uintptr_t)payload_address, // slot per ROM protocol
        stack_pointer,                         // initial SP for RV core
        (uint32_t)(uintptr_t)payload_address  // PC/entry for RV core
    };

    uint8_t seq = 0;
    while (seq < 6u) {
        uint32_t cmd = cmd_sequence[seq];

        // Match pico-sdk behavior: on 0 command, drain RX first and signal event
        if (cmd == 0u) {
            while (((*SIO_FIFO_ST) & SIO_FIFO_ST_VLD_BIT) != 0u) {
                (void)*SIO_FIFO_RD;
            }
            __asm volatile("sev");
        }

        // Wait TX ready
        timeout = LOCAL_TIMEOUT_RELOAD;
        while (((*SIO_FIFO_ST) & SIO_FIFO_ST_RDY_BIT) == 0u) {
            if (--timeout == 0u) {
                os_uart_puts("  -> [!] ERROR: timeout waiting FIFO TX ready\r\n");
                return false;
            }
            __asm volatile("nop");
        }

        // Push command
        *SIO_FIFO_WR = cmd;
        __asm volatile("dsb sy" ::: "memory");
        __asm volatile("sev");

        // Wait echo
        timeout = LOCAL_TIMEOUT_RELOAD;
        while (((*SIO_FIFO_ST) & SIO_FIFO_ST_VLD_BIT) == 0u) {
            if (--timeout == 0u) {
                os_uart_puts("  -> [!] ERROR: timeout waiting FIFO echo\r\n");
                return false;
            }
            __asm volatile("nop");
        }

        uint32_t response = *SIO_FIFO_RD;
        if (response == cmd) {
            seq++;
        } else {
            seq = 0; // restart sequence on mismatch (SDK behavior)
        }
    }

    os_uart_puts("  -> [6] Handshake complete. Core 1 launched as RISC-V.\r\n");
    return true;
}

#include "riscv_worker/riscv_payload.h"

#define RISCV_PAYLOAD_ADDR ((void*)0x2007C000)
#define RISCV_STACK_TOP    0x20080000

// Define shared memory addresses (placed safely below our RISC-V payload)
#define MAGIC_REGISTER     ((volatile uint32_t*)0x2007BFF8)
#define HEARTBEAT_REGISTER ((volatile uint32_t*)0x2007BFFC)

int main(void) {
    // 1. Initial Hardware Setup
    blink_test();
    os_uart_init();
    sleep_ms(1500);

    // 2. Wait for USB Terminal Connection
    while (os_uart_getc() == -1) {
        tud_task();
    }

    // 3. Enable ARM Global Interrupts (CPSR 'I' bit) before launching heavy OS tasks
    __asm volatile("cpsie i" : : : "memory");

    // Give the terminal a moment to stabilize
    tud_task();
    sleep_ms(200);

    // 4. OS Initialization
    os_uart_puts("\r\n========================================\r\n");
    os_uart_puts("[+] Starting Husky OS (Host: ARM Cortex-M33)\r\n");
    tud_task(); 

    page_init();
    os_uart_puts("[+] Page Allocator Initialized\r\n");
    tud_task();

    os_uart_puts("[+] Initializing UART Shell\r\n");
    // shell_init(); // Uncomment when ready

    // 5. Coprocessor Preparation
    os_uart_puts("\r\n[+] Preparing RISC-V Hazard3 Coprocessor...\r\n");
    blink_test();
    
    // Clear out shared memory zones to prevent reading old data
    *MAGIC_REGISTER = 0x00000000;
    *HEARTBEAT_REGISTER = 0x00000000;

    os_uart_puts("[+] Copying RISC-V Payload to SRAM (0x2007C000)... Length: ");
    os_uart_printf("%d bytes\r\n", worker_bin_len);
    
    // Copy payload to the static SRAM boundary
    memcpy(RISCV_PAYLOAD_ADDR, worker_bin, worker_bin_len);

    // Dump the first 8 words to verify Linker placement
    uint32_t *vt = (uint32_t *)RISCV_PAYLOAD_ADDR;
    for (int i = 0; i < 8; i++) {
        os_uart_puts("  Word ");
        os_uart_printf("%d", i);
        os_uart_puts(" @ ");
        os_uart_printf("%p", (uint32_t)&vt[i]);
        os_uart_puts(" = 0x");
        os_uart_printf("%x\r\n", vt[i]);
    }
    
    // Full system Data Synchronization Barrier to ensure the payload is flushed to physical SRAM
    __asm volatile ("dsb sy" ::: "memory");
    __asm volatile ("isb" ::: "memory"); // Flush ARM instruction pipeline

    const uint LED_PIN = PICO_DEFAULT_LED_PIN;
    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);

    // 6. Launch the Coprocessor
    os_uart_puts("\r\n[+] Booting Core 1 as RISC-V...\r\n");
    boot_core1_as_riscv(RISCV_PAYLOAD_ADDR, RISCV_STACK_TOP);
    tud_task();
    
    // Allow the BootROM and bus transactions to stabilize
    for(volatile int delay = 0; delay < 100000; delay++) {
        __asm volatile("nop");
    }

    // Force ARM CPU to invalidate local read caches before checking shared memory
    __asm volatile ("dsb sy" ::: "memory"); 
    
    // 7. Verify Coprocessor Execution via Shared Memory
    os_uart_puts("\r\n[+] Verifying RISC-V Execution State...\r\n");
    uint32_t magic_check = *MAGIC_REGISTER;
    os_uart_puts("  -> MAGIC = 0x");
    os_uart_printf("%x\r\n", magic_check);

    // Sample the heartbeat twice to verify continuous execution
    uint32_t hb1 = *HEARTBEAT_REGISTER;
    for (volatile int d = 0; d < 500000; d++) { __asm volatile("nop"); }
    uint32_t hb2 = *HEARTBEAT_REGISTER;

    os_uart_puts("  -> HEARTBEAT: Sample1 = 0x");
    os_uart_printf("%x", hb1);
    os_uart_puts(", Sample2 = 0x");
    os_uart_printf("%x\r\n", hb2);

    if (magic_check == 0) {
        os_uart_puts("[!] FATAL: Core 1 NEVER executed the payload. BootROM jump failed.\r\n");
    } else if (hb2 == hb1) {
        os_uart_puts("[!] WARNING: Core 1 ran the payload but is NOT looping (crashed/stuck).\r\n");
    } else {
        os_uart_puts("[+++] SUCCESS: Core 1 is alive and actively spinning in its task loop!\r\n");
    }
    
    // 8. SIO FIFO Echo Test
    os_uart_puts("\r\n[+] Executing Live Architecture FIFO Echo Test...\r\n");
    tud_task();

    uint32_t test_command = 0xABCDEF12;
    os_uart_puts("  -> Sending Task Token: 0x");
    os_uart_printf("%x\r\n", test_command);

    // TODO: Uncomment when push_riscv_task is implemented!
    // push_riscv_task(test_command);

    // os_uart_puts("[+++] SUCCESS: Core 1 RISC-V Coprocessor responded to live task scheduling!\r\n");
    
    os_uart_puts("\r\n[+] System Boot Complete. Core 0 entering idle cycle.\r\n");
    os_uart_puts("========================================\r\n");

    // 9. Host OS Idle Loop
    while (1) {
        tud_task(); // Keep USB Shell responsive
        
        // Brief delay to prevent bus saturation
        for(volatile int i = 0; i < 50000; i++) {
            __asm volatile("nop"); 
        }
    }
}
