// typedef unsigned int uint32_t;

// #define SIO_BASE 0xd0000000
// #define SIO_GPIO_OUT_XOR (SIO_BASE + 0x01c)
// #define LED_PIN 25

// // Start of stack at the very end of our 16KB block (SRAM ends at 0x20080000)
// #define ARM_STACK_TOP 0x20080000

// void reset_handler(void);

// // Force the vector table into the .vectors section
// __attribute__((section(".vectors"), used))
// const void* vector_table[] = {
//     (void*)ARM_STACK_TOP,
//     (void*)reset_handler,
//     (void*)reset_handler,   // NMI
//     (void*)reset_handler,   // HardFault
// };

// void reset_handler(void) {
//     while (1) {
//         *(volatile uint32_t*)SIO_GPIO_OUT_XOR = (1 << LED_PIN);
//         for (volatile int i = 0; i < 20000000; i++) {
//             __asm volatile("nop");
//         }
//     }
// }

typedef unsigned int uint32_t;

#define ARM_STACK_TOP 0x20080000
#define MAGIC ((volatile uint32_t *)0x2007BFFC)

void reset_handler(void);

__attribute__((section(".vectors"), used))
const void *vector_table[] = {
    (void *)ARM_STACK_TOP,
    (void *)reset_handler,
    (void *)reset_handler,   // NMI
    (void *)reset_handler,   // HardFault
};

void reset_handler(void)
{
    *MAGIC = 0x12345678;

    while (1) {
        __asm volatile("nop");
    }
}