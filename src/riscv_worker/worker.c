typedef unsigned int uint32_t;

#define SIO_BASE 0xd0000000
#define SIO_GPIO_OUT_XOR (SIO_BASE + 0x01c)
#define LED_PIN 25

// The BootROM will automatically configure our Stack Pointer based on the handshake
void __attribute__((naked, section(".text.entry"))) _start(void) {
    while (1) {
        *(volatile uint32_t*)SIO_GPIO_OUT_XOR = (1 << LED_PIN);
        
        // Large delay
        for (volatile int i = 0; i < 20000000; i++) {
            __asm volatile("nop");
        }
    }
}