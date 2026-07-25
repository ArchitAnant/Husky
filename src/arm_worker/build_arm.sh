#!/bin/bash
set -e

echo "[+] Assembling Pure ARM Assembly Worker..."
arm-none-eabi-gcc -mcpu=cortex-m33 -mthumb -nostdlib -c worker.S -o worker.o

echo "[+] Linking with worker.ld..."
arm-none-eabi-ld -T worker.ld worker.o -o worker.elf

echo "[+] Extracting raw binary..."
arm-none-eabi-objcopy -O binary worker.elf worker.bin

echo "[+] Generating arm_payload.h..."
xxd -i worker.bin > arm_payload.h

echo "[+] Clear text preview of your genuine ARM hex array:"
cat arm_payload.h
