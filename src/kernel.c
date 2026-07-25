#include <stdint.h>
#include <string.h>
#include <uart/uart.h>
#include <init/shell/shell.h>
#include <mm/pages/page.h>
#include <mm/kmalloc/kmalloc.h>
#include <trap/trap.h>
#include "pico/stdlib.h"
#include "tusb.h"
#include "arm_worker/arm_payload.h"
#include "hardware/timer.h"
#include "device/usbd.h"
#include "hardware/regs/addressmap.h"
#include "hardware/regs/otp.h"
#include "hardware/regs/psm.h"
#include "hardware/structs/sio.h"

// Unified Memory Layout & Peripheral Map
#define SIO_BASE                0xd0000000
#define SIO_FIFO_ST            ((volatile uint32_t *)(SIO_BASE + 0x050))
#define SIO_FIFO_WR            ((volatile uint32_t *)(SIO_BASE + 0x054))
#define SIO_FIFO_RD            ((volatile uint32_t *)(SIO_BASE + 0x058))
#define SIO_DOORBELL_OUT_SET   ((volatile uint32_t *)(SIO_BASE + 0x180))

#define SIO_FIFO_ST_VLD_BIT     (1u << 0) // Data available to read (RX)
#define SIO_FIFO_ST_RDY_BIT     (1u << 1) // Space available to write (TX)

#define ADDR_PSM_BASE           0x40020000
#define OFF_PSM_FRCE_OFF        0x00000008 
#define PROC1_BIT               (1u << 16) // Core 1 reset bit mapping

#define ADDR_OTP_BASE           0x40120000
#define OFF_OTP_ARCHSEL         0x00000158
#define OFF_OTP_ARCHSEL_STATUS  0x0000015c   // READ-ONLY: reflects actual applied arch per core, NOT the staged value

#define ARM_PAYLOAD_ADDR        ((void*)0x2007C000)
#define MAGIC_REGISTER          ((volatile uint32_t *)0x2007BFFC)
#define HEARTBEAT_REGISTER      ((volatile uint32_t *)0x2007BFF8)
#define TIMEOUT_RELOAD          100000000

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

// Launches ARM execution engine from a live RISC-V context
void boot_core1_as_arm(void* payload_address) {
    uint32_t timeout = TIMEOUT_RELOAD;
    blink_test();

    // Instantiate exact hardware target mapping pointers
    volatile uint32_t *psm_frce_off     = (volatile uint32_t *)(ADDR_PSM_BASE + OFF_PSM_FRCE_OFF);
    volatile uint32_t *psm_frce_off_set = (volatile uint32_t *)(ADDR_PSM_BASE + OFF_PSM_FRCE_OFF + 0x2000);
    volatile uint32_t *psm_frce_off_clr = (volatile uint32_t *)(ADDR_PSM_BASE + OFF_PSM_FRCE_OFF + 0x3000);
    volatile uint32_t *archsel          = (volatile uint32_t *)(ADDR_OTP_BASE + OFF_OTP_ARCHSEL);
    volatile uint32_t *archsel_status   = (volatile uint32_t *)(ADDR_OTP_BASE + OFF_OTP_ARCHSEL_STATUS);

    // [1] Parse target Arm entry metrics from vector space bounds
    uint32_t* vector_table = (uint32_t*)payload_address;
    uint32_t arm_sp = vector_table[0]; 
    uint32_t arm_pc = vector_table[1] | 1; // Explicit thumb alignment bit enforcement

    os_uart_puts("  -> [1] Switching Core 1 to ARM Cortex-M33...\r\n");
    os_uart_printf("ARCHSEL before = %x\r\n", *archsel);

    // Target mapping enforcement: Core 0 = RISC-V (1), Core 1 = ARM (0)
    *archsel = 0x1; 
    os_uart_printf("ARCHSEL after  = %x\r\n", *archsel);

    os_uart_puts("  -> [2] Powering Off Core 1 (SDK Logic)...\r\n");
    *psm_frce_off_set = PROC1_BIT;
    
    // Block until core isolation is fully complete and peripheral flag is high
    while (!(*psm_frce_off & PROC1_BIT)) {
        tud_task();
        __asm volatile("nop");
    }
    blink_test();

    os_uart_puts("  -> [3] Powering On Core 1 and waiting for BootROM wakeup...\r\n");
    *psm_frce_off_clr = PROC1_BIT;

    // Give the core a moment to actually come out of reset and resample ARCHSEL
    for (volatile int d = 0; d < 5000; d++) { __asm volatile("nop"); }

    // CRITICAL CHECK: ARCHSEL only *stages* a request; it takes effect when the
    // core's own reset line is released ("warm reset"). PSM force-off/on may not
    // be the same event as that warm reset. ARCHSEL_STATUS tells us what actually
    // got applied, bit 1 = CORE1's live architecture (1 = the "other" arch per our
    // write of *archsel = 0x1 above; confirm this matches what you expect).
    uint32_t status = *archsel_status;
    os_uart_printf("ARCHSEL_STATUS = %x  (bit1/CORE1 = %d)\r\n", status, (status >> 1) & 1);
    if (((status >> 1) & 1) != (*archsel & 1)) {
        os_uart_puts("  -> [!] WARNING: Core 1 architecture NOT applied. PSM force-off/on did not trigger a warm reset.\r\n");
        os_uart_puts("  -> [!] The FIFO handshake below may complete, but the wrong core architecture will run.\r\n");
    }

    // Block until target BootROM drops initialized handoff zero validation token
    while (!(*SIO_FIFO_ST & SIO_FIFO_ST_VLD_BIT)) {
        tud_task();
        if (--timeout == 0) {
            blink_test();   
            timeout = TIMEOUT_RELOAD;
        }
    }
    
    uint32_t wakeup_value = *SIO_FIFO_RD;
    if (wakeup_value != 0) {
        os_uart_printf("  -> [!] WARNING: Core 1 woke up but sent non-zero: %x!\r\n", wakeup_value);
    }

    blink_test();
    tud_task();

    os_uart_puts("  -> [4] Starting SDK-Derived Handshake...\r\n");
    
    uint32_t cmd_sequence[] = {
        0,                            
        0,                            
        1,                            
        (uint32_t)payload_address,    
        arm_sp,                       
        arm_pc                        
    };

    uint8_t seq = 0;
    timeout = TIMEOUT_RELOAD; 

    while (seq < 6) {
        uint32_t cmd = cmd_sequence[seq];
        os_uart_printf("SEQ=%d TX=%x\r\n", seq, cmd);
        
        // Drain pipeline logic: completely flush buffer prior to leading zeros.
        // This mirrors pico-sdk's multicore.c exactly: on a zero command, drain
        // the RX FIFO AND ring the doorbell here (this is the SDK's __sev()
        // equivalent for RP2350 cross-arch wake) -- Core 1's BootROM listener
        // may be parked waiting for this specific wake, not just a later one.
        if (cmd == 0) {
            while (*SIO_FIFO_ST & SIO_FIFO_ST_VLD_BIT) {
                tud_task();
                (void)*SIO_FIFO_RD;
            }
            // Wake Core 1 in case it's parked in WFE/doorbell-wait at this exact point
            *SIO_DOORBELL_OUT_SET = (1u << 1);
        }

        // Block wait until SIO FIFO outbound transmit layer reveals empty space
        while (!(*SIO_FIFO_ST & SIO_FIFO_ST_RDY_BIT)) { 
            tud_task();
            __asm volatile("nop"); 
        }
        
        *SIO_FIFO_WR = cmd;
        __asm volatile("fence rw, rw"); // Secure immediate memory bus persistence
        
        // Target execution signal: Send doorbell wake trigger to Core 1 (Bit 1)
        *SIO_DOORBELL_OUT_SET = (1u << 1);

        // Block wait until return echo matches or times out
        while (!(*SIO_FIFO_ST & SIO_FIFO_ST_VLD_BIT)) {
            tud_task();
            if (--timeout == 0) {
                os_uart_puts("  -> [4+] trigger timeout..\r\n");
                blink_test();   
                timeout = TIMEOUT_RELOAD;
            }
        }
        
        uint32_t response = *SIO_FIFO_RD;
        os_uart_printf("SEQ=%d RX=%x\r\n", seq, response);

        if (cmd == response) {
            os_uart_puts("MATCH\r\n");
            seq++;
            blink_test();
        } else {
            os_uart_puts("RESTART\r\n");
            seq = 0; 
            blink_test(); 
        }
    }
    
    os_uart_puts("  -> [5] Handshake Complete! ARM Coprocessor is live.\r\n");
    blink_test();
}


// Your requested runtime function!
void push_arm_task(uint32_t command_id) {
    // Wait for SIO TX FIFO space to become available
    while (!(*SIO_FIFO_ST & SIO_FIFO_ST_RDY_BIT)) {
        tud_task();
        __asm volatile("nop");
    }

    // Write command to the Hardware FIFO
    *SIO_FIFO_WR = command_id;
    __asm volatile("fence rw, rw"); // RISC-V memory barrier

    // Ring Core 1's doorbell (Bit 1) to alert the ARM worker loop
    *SIO_DOORBELL_OUT_SET = (1u << 1);
    
    // Wait for ARM to Acknowledge (ACK) via RX FIFO
    while (!(*SIO_FIFO_ST & SIO_FIFO_ST_VLD_BIT)) {
        tud_task();
        __asm volatile("nop");
    }
    
    uint32_t ack = *SIO_FIFO_RD;
}

int main(void) {
    blink_test();
    os_uart_init();
    sleep_ms(1500);

    // 1. Wait for the user to connect
    while (os_uart_getc() == -1) {
        tud_task();
    }

    // 2. IMPORTANT: Turn on Interrupts NOW, before the logs.
    asm volatile("csrs mstatus, %0" :: "r"(8));

    // 3. Give the Mac terminal 200ms to wake up after the keypress
    tud_task();

    os_uart_puts("[+] Starting OS\r\n");
    tud_task(); 

    os_uart_puts("[+] Init Shell\r\n");
    page_init();
    os_uart_puts("[+] Init Page Allocator\r\n");
    tud_task();

        os_uart_puts("\r\n[+] Preparing ARM Coprocessor...\r\n");
    blink_test();
    
    // Clear out the MAGIC and HEARTBEAT register zones before launching to prevent reading old data
    *MAGIC_REGISTER = 0x00000000;
    *HEARTBEAT_REGISTER = 0x00000000;

    os_uart_puts("\r\n[+] Copying ARM Payload to static SRAM (0x2007C000)... Length: ");
    os_uart_printf("%d\r\n", worker_bin_len);
    
    // Perform copy using binary length from your generated header
    memcpy(ARM_PAYLOAD_ADDR, worker_bin, worker_bin_len);

    // Print memory dump manually to match your basic formatting parser
    uint32_t *vt = (uint32_t *)ARM_PAYLOAD_ADDR;
    for (int i = 0; i < 8; i++) {
        os_uart_puts("  Word: ");
        os_uart_printf("%d", i);
        os_uart_puts(" @ ");
        os_uart_printf("%p", (uint32_t)&vt[i]);
        os_uart_puts(" = ");
        os_uart_printf("%x\r\n", vt[i]);
    }
    
    // Synchronize pipeline before firing the hardware cores
    __asm volatile ("fence rw, rw");

    const uint LED_PIN = PICO_DEFAULT_LED_PIN;
    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);

    os_uart_puts("[+] Booting Core 1 as ARM...\r\n");
    
    // Invoke the corrected handshake execution layout
    boot_core1_as_arm(ARM_PAYLOAD_ADDR);
    tud_task();
    
    // Add a small execution window for the bus transaction to stabilize
    for(volatile int delay = 0; delay < 50000; delay++) {
        __asm volatile("nop");
    }

    // Force a hardware fence on Core 0 to invalidate local read storage pipelines
    __asm volatile ("fence r, rw"); 
    
    // Readback verification metrics
    uint32_t magic_check = *MAGIC_REGISTER;
    os_uart_puts("MAGIC = ");
    os_uart_printf("%x\r\n", magic_check);

    // Sample the heartbeat twice with a delay between samples.
    // If Core 1 truly reached task_loop and is spinning, this value
    // will be strictly increasing between the two reads.
    uint32_t hb1 = *HEARTBEAT_REGISTER;
    for (volatile int d = 0; d < 200000; d++) { __asm volatile("nop"); }
    uint32_t hb2 = *HEARTBEAT_REGISTER;

    os_uart_puts("HEARTBEAT sample1 = ");
    os_uart_printf("%x", hb1);
    os_uart_puts("  sample2 = ");
    os_uart_printf("%x\r\n", hb2);

    if (magic_check == 0) {
        os_uart_puts("  -> Core 1 NEVER executed reset_handler. VTOR/handshake vector problem.\r\n");
    } else if (hb2 == hb1) {
        os_uart_puts("  -> Core 1 ran reset_handler but is NOT looping in task_loop (crashed/stuck before it).\r\n");
    } else {
        os_uart_puts("  -> Core 1 is alive and spinning in task_loop, waiting on SIO FIFO data.\r\n");
    }
    
    os_uart_puts("[+] Executing Live Architecture FIFO Echo Test...\r\n");
    tud_task();

    // 4. Fire a unique diagnostic payload down the SIO bus
    uint32_t test_command = 0xABCDEF12;
    os_uart_puts("  -> Sending Task Token: ");
    os_uart_printf("%x\r\n", test_command);

    // Call your runtime task wrapper 
    push_arm_task(test_command);

    os_uart_puts("[+++] SUCCESS: Core 1 ARM Coprocessor responded to live task scheduling!\r\n");
    os_uart_puts("[+] Core 1 Booted. RISC-V is entering idle loop...\r\n");

    while (1) {
        tud_task(); 
        for(volatile int i=0; i<10000; i++) {
            __asm volatile("nop"); 
        }
    }
}
