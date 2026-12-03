KERNEL := kernos
BUILD := build
ISO_DIR := iso
BOOT_DIR := $(ISO_DIR)/boot
GRUB_DIR := $(BOOT_DIR)/grub
GRUB_MKRESCUE := $(shell command -v grub-mkrescue 2>/dev/null || command -v grub2-mkrescue 2>/dev/null)
CC = clang
CFLAGS = -Iinclude -m64 -ffreestanding -fno-pie -fno-stack-protector \
	-mno-red-zone -mgeneral-regs-only -fno-asynchronous-unwind-tables -O2 -Wall -Wextra

SOURCES := kernel.c $(wildcard arch/x86_64/*.c drivers/*.c fonts/*.c fs/*.c lib/*.c mm/*.c terminal/*.c)
OBJECTS := $(SOURCES:%.c=$(BUILD)/%.o) $(BUILD)/entry.o

.PHONY: all iso run clean clangd-check
all: iso
iso: $(KERNEL).iso

$(BUILD)/%.o: %.c
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/entry.o: kernel.asm
	mkdir -p $(dir $@)
	nasm -f elf64 $< -o $@

$(BOOT_DIR)/$(KERNEL): $(OBJECTS) link.ld
	mkdir -p $(BOOT_DIR)
	$(LD) -m elf_x86_64 -T link.ld $(OBJECTS) -o $@

$(GRUB_DIR)/grub.cfg: grub.cfg
	mkdir -p $(GRUB_DIR)
	cp $< $@

$(KERNEL).iso: $(BOOT_DIR)/$(KERNEL) $(GRUB_DIR)/grub.cfg
	$(GRUB_MKRESCUE) -o $@ $(ISO_DIR)

compile_commands.json: Makefile $(SOURCES)
	@printf '%s\n' $(SOURCES) | python3 -c 'import json, os, sys; print(json.dumps([{"directory": os.getcwd(), "file": f, "command": "$(CC) $(CFLAGS) -c " + f} for f in sys.stdin.read().splitlines()], indent=2))' > $@

clangd-check: compile_commands.json
	@set -e; for file in $(SOURCES) include/*.h; do \
		printf 'clangd %s\n' "$$file"; \
		clangd --tweaks=none --check="$$file" --compile-commands-dir=. --log=error; \
	done

run: iso
	qemu-system-x86_64 -cpu max -m 64M -accel tcg -machine q35 \
		-cdrom $(KERNEL).iso -display sdl -serial stdio

clean:
	rm -rf $(BUILD) $(ISO_DIR) $(KERNEL).iso compile_commands.json

-include $(SOURCES:%.c=$(BUILD)/%.d)

$(BUILD)/test-high-framebuffer.o: tests/high_framebuffer.asm
	mkdir -p $(dir $@)
	nasm -f elf64 $< -o $@

$(BUILD)/test-high-framebuffer: $(OBJECTS) $(BUILD)/test-high-framebuffer.o link.ld
	$(LD) -m elf_x86_64 -T link.ld -e test_high_framebuffer $(OBJECTS) $(BUILD)/test-high-framebuffer.o -o $@

.PHONY: qemu-test
qemu-test: iso $(BUILD)/test-high-framebuffer
	python3 tests/qemu_boot.py
