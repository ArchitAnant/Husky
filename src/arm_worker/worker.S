.syntax unified
.cpu cortex-m33
.thumb

.section .vectors, "a"
.align 2
.global vector_table
vector_table:
    .word _stack_top          @ Vector 0: Initial Stack Pointer (defined in worker.ld, inside our OWN 16K region)
    .word reset_handler       @ Vector 1: Reset Handler
    .word reset_handler       @ Vector 2: NMI
    .word reset_handler       @ Vector 3: HardFault

.section .text, "ax"
.align 2
.global reset_handler
.thumb_func
reset_handler:
    @ --- Write MAGIC Confirmation FIRST, before touching SP-dependent ops ---
    @ This is the very first thing that executes. If MAGIC never shows up,
    @ we know for certain Core 1 never reached this instruction at all
    @ (VTOR/handshake problem), rather than faulting on something later.

    @ Load MAGIC address (0x2007BFFC)
    movw r0, #0xBFFC
    movt r0, #0x2007

    @ Load MAGIC value (0x12345678)
    movw r1, #0x5678
    movt r1, #0x1234

    @ Store it to confirm boot execution
    str r1, [r0]              
    
    @ Set up SIO Base address in r2 for the polling loop
    movw r2, #0x0000
    movt r2, #0xD000

    @ --- Heartbeat counter setup ---
    @ HEARTBEAT address = 0x2007BFF8 (word just below MAGIC)
    @ Core 0 can poll this to see the loop is alive and incrementing,
    @ vs. permanently stuck on a single iteration.
    movw r5, #0xBFF8
    movt r5, #0x2007
    movs r6, #0

task_loop:
    @ Bump heartbeat every pass through the loop
    add r6, r6, #1
    str r6, [r5]

    @ Read SIO_FIFO_ST (SIO_BASE + 0x50)
    ldr r3, [r2, #0x50]
    @ Test Bit 0 (Valid data in RX FIFO)
    tst r3, #1
    @ If no data, keep spinning
    beq task_loop

    @ Read the incoming data word from SIO_FIFO_RD (SIO_BASE + 0x058)
    ldr r4, [r2, #0x058]

tx_wait:
    @ Read SIO_FIFO_ST again
    ldr r3, [r2, #0x50]
    @ Test Bit 1 (Space available in TX FIFO)
    tst r3, #2
    beq tx_wait

    @ Write the exact same word back to SIO_FIFO_WR (SIO_BASE + 0x054)
    str r4, [r2, #0x054]

    b task_loop