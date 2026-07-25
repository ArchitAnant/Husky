# Husky

A custom bare-metal OS kernel written in C for the Raspberry Pi Pico 2 (RP2350), exploring a hybrid-architecture model (Core 0: RISC-V Hazard3, Core 1: ARM Cortex-M33).

---

## Project Status and Overview
Husky is a bare-metal kernel targeting the dual-architecture RP2350. The host OS runs on Core 0 (RISC-V Hazard3), managing physical page allocation and standard system operations. 

The current development focus is implementing Asymmetric Multiprocessing (AMP) by bootstrapping Core 1 as an ARM Cortex-M33 coprocessor. While the RISC-V host successfully executes the 6-word BootROM handshake and Core 1 exits its reset state, the ARM payload currently halts or faults immediately post-handshake. Debugging the execution environment, memory access permissions, and vector table alignment on the ARM side is ongoing.

---

## Tech Stack
- **Host OS Toolchain (Core 0):** `riscv64-unknown-elf-gcc` (Hazard3 RV32IMAC configuration)
- **Coprocessor Toolchain (Core 1):** `arm-none-eabi-gcc` (Cortex-M33 Thumb-2 configuration)
- **Build System:** CMake, custom Linker Scripts (`worker.ld`), Pico SDK (for low-level board initialization)

---

## Key Features and Development Progress

### Core 0 (RISC-V Host OS - Verified)
- [x] **Page Allocator:** Flat physical page allocator mapping memory blocks.
- [x] **Heap Manager:** Basic `kmalloc` array implementation across SRAM.
- [x] **Core 1 Bootloader:** Logic to switch Core 1 architecture via `OTP_ARCHSEL` and control Core 1 power state via `PSM_FRCE_OFF`.
- [ ] **Interrupt Vector Table:** Traps and exception handling for the Hazard3 core.

### Core 1 (ARM Coprocessor - Experimental / Debugging)
- [x] **SRAM Partitioning:** Dedicated 16KB of static SRAM reserved at `0x2007C000` via linker script.
- [x] **Vector Table Parsing:** Host reads the stack pointer and reset handler directly from the compiled ARM binary header.
- [x] **BootROM Handshake:** Successful 6-word FIFO command sequence completed and verified by BootROM echo.
- [ ] **Autonomous Execution:** Currently debugging why the ARM core hangs or faults after the BootROM hands over control to the reset handler.

---

## Evolution of the Kernel (Changelog)

### v0.2.0 — Asymmetric Multiprocessing Integration (Current Phase)
- **Implemented:** Custom ARM compilation pipeline (`src/arm_worker/`) using a custom linker script (`worker.ld`) to map code and stack boundaries (`0x20080000`) within a restricted SRAM boundary.
- **Implemented:** SDK-derived reset sequence in `boot_core1_as_arm` utilizing the `PSM_FRCE_OFF` register block and wait-for-zero BootROM synchronization.
- **Identified Roadblock:** The ARM core successfully completes the BootROM handshake, but execution of the payload currently halts post-handshake. Current investigation points to memory execution permissions (TrustZone/Secure state defaults) or vector table alignment constraints on the Cortex-M33.

### v0.1.0 — Bare-Metal Foundations
- **Implemented:** Abstracted UART driver mapping to Pico SDK stdio for serial console communication.
- **Implemented:** Base page allocation system and command shell runner.

---

## Project Structure
```text
.
├── CMakeLists.txt          # Main RISC-V build configuration
├── Makefile                # Shortcut recipes for building and cleaning
├── README.md               # Project documentation
├── pico_sdk_import.cmake   # Pico SDK import script
└── src/
    ├── asm/
    │   └── trap.S          # RISC-V assembly low-level trap handlers
    ├── init/
    │   └── shell/
    │       ├── shell.c     # Interactive kernel shell
    │       └── shell.h
    ├── mm/
    │   ├── kmalloc/
    │   │   ├── kmalloc.c   # Kernel dynamic memory allocator
    │   │   └── kmalloc.h
    │   ├── mmu/
    │   │   └── mmu.h       # MMU definitions
    │   └── pages/
    │       ├── page.c      # Physical page allocator
    │       └── page.h
    ├── trap/
    │   ├── trap.c          # RISC-V trap control and routing
    │   └── trap.h
    ├── uart/
    │   ├── uart.c          # Abstracted UART board I/O
    │   └── uart.h
    ├── arm_worker/         # [To be created] ARM Coprocessor workspace
    │   ├── worker.c        # Cortex-M33 payload source
    │   ├── worker.ld       # ARM static linker script (0x2007C000)
    │   └── arm_payload.h   # Generated binary payload header
    └── kernel.c            # Host kernel entry, memory tests, and bootloader
```

---

## How to Build and Run

To compile both architectures, the ARM payload must be generated as a header file before compiling the main RISC-V kernel.

### 1. Compile the ARM Payload
Compile the ARM code with absolute addressing, extract the raw instructions, and convert them to a header file:
```bash
cd src/arm_worker

# Link the payload into an ELF starting at 0x2007C000
arm-none-eabi-gcc -O2 -ffreestanding -nostdlib -mcpu=cortex-m33 -mthumb -T worker.ld worker.c -o worker.elf

# Extract the raw binary
arm-none-eabi-objcopy -O binary worker.elf worker.bin

# Generate the C-array header for the RISC-V compiler
xxd -i worker.bin > arm_payload.h
```

### 2. Compile the RISC-V Host OS
Return to the main build directory to compile the final `.uf2` image:
```bash
cd ../..
mkdir build && cd build

# Configure CMake targeting Pico 2 (RP2350 RISC-V cores)
cmake -DPICO_BOARD=pico2 -DPICO_PLATFORM=rp2350-riscv -DPICO_GCC_TRIPLE=riscv64-unknown-elf ..

# Compile the OS
make
```
one-line from the root directory:
```bash
make clean && mkdir build && cd build && cmake  -DPICO_BOARD=pico2 -DPICO_PLATFORM=rp2350-riscv -DPICO_GCC_TRIPLE=riscv64-unknown-elf .. && make
```

### 3. Deploy to Hardware
1. Hold the **BOOTSEL** button on the Pico 2 and connect it to your computer.
2. Drag and drop `build/os_elf.uf2` into the `RPI-RP2` drive.

---

## Mac Troubleshooting
On Apple Silicon Macs, the Homebrew package for `arm-none-eabi-gcc` may fail to find its own C libraries (`-lc` and `-lg`) during nested builds. If you encounter this, set the library path in your terminal before building:

```bash
export LIBRARY_PATH="/opt/homebrew/opt/arm-none-eabi-gcc/arm-none-eabi/lib:/opt/homebrew/share/arm-none-eabi/lib"
```

---

## Testing and Debugging
A serial terminal is required to monitor the startup logs and interact with the host shell:
```bash
# Identify port name
ls /dev/cu.usbmodem*

# Connect to the UART console
minicom -D /dev/cu.usbmodem101 -b 115200
```