KERNEL := kernos
BUILD := build
ISO_DIR := iso
BOOT_DIR := $(ISO_DIR)/boot
GRUB_DIR := $(BOOT_DIR)/grub
GRUB_MKRESCUE := $(shell command -v grub-mkrescue 2>/dev/null || command -v grub2-mkrescue 2>/dev/null)
CC = clang
HOSTCC ?= cc
QEMU_MEMORY ?= 256M
CFLAGS = -Ikernel/include -m64 -ffreestanding -fno-pie -fno-stack-protector \
	-mno-red-zone -mgeneral-regs-only -fno-asynchronous-unwind-tables -O2 -Wall -Wextra

SOURCES := kernel/kernel.c $(wildcard kernel/arch/x86_64/*.c kernel/drivers/*.c kernel/fonts/*.c kernel/fs/*.c kernel/storage/*.c kernel/lib/*.c kernel/mm/*.c kernel/terminal/*.c kernel/process/*.c)
OBJECTS := $(SOURCES:%.c=$(BUILD)/%.o) $(BUILD)/entry.o

.PHONY: all iso run run-storage run-nvme test-disk clean clangd-check
all: iso
iso: $(KERNEL).iso

$(BUILD)/%.o: %.c
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/entry.o: kernel/kernel.asm
	mkdir -p $(dir $@)
	nasm -f elf64 $< -o $@

$(BOOT_DIR)/$(KERNEL): $(OBJECTS) kernel/link.ld
	mkdir -p $(BOOT_DIR)
	$(LD) -m elf_x86_64 -T kernel/link.ld $(OBJECTS) -o $@

$(GRUB_DIR)/grub.cfg: grub.cfg
	mkdir -p $(GRUB_DIR)
	cp $< $@

$(KERNEL).iso: $(BOOT_DIR)/$(KERNEL) $(GRUB_DIR)/grub.cfg flash-apps tools/package_flash.py tools/iso_time.c
	cp -r $(ISO_DIR) flash/system/.
	python3 tools/package_flash.py "$(GRUB_MKRESCUE)" "$(HOSTCC)" $@ $(BOOT_DIR) $(BUILD) flash

USER_SOURCES := $(shell find user -name '*.c' | sort)

compile_commands.json: Makefile $(SOURCES) $(USER_SOURCES)
	@printf '%s\n' $(SOURCES) $(USER_SOURCES) | python3 -c 'import json, os, sys; print(json.dumps([{"directory": os.getcwd(), "file": f, "command": "$(CC) " + ("$(USER_CFLAGS)" if f.startswith("user/") else "$(CFLAGS)") + " -c " + f} for f in sys.stdin.read().splitlines()], indent=2))' > $@

clangd-check: compile_commands.json
	@set -e; for file in $(SOURCES) $(USER_SOURCES) $(wildcard kernel/fs/*.h kernel/include/*.h user/*.h kernel/process/*.h user/lib/*.h user/scallop/*.h); do \
		printf 'clangd %s\n' "$$file"; \
		clangd --tweaks=none --check="$$file" --compile-commands-dir=. --log=error; \
	done

run: iso
	qemu-system-x86_64 -cpu max -m $(QEMU_MEMORY) -accel tcg -machine q35 \
		-cdrom $(KERNEL).iso -display sdl -serial stdio \

test-disk:
	python3 tests/storage_image.py $(BUILD)

run-storage: iso test-disk
	qemu-system-x86_64 -cpu max -m $(QEMU_MEMORY) -accel tcg -machine q35 \
		-cdrom $(KERNEL).iso -display sdl -serial stdio -boot order=d \
		-drive if=none,id=kernos_disk,file=$(BUILD)/kernos-test-disk.img,format=raw \
		-device ich9-ahci,id=ahci -device ide-hd,drive=kernos_disk,bus=ahci.0

run-nvme: iso
	python3 tests/storage_image.py $(BUILD)/nvme
	qemu-system-x86_64 -cpu max -m $(QEMU_MEMORY) -accel tcg -machine q35 \
		-cdrom $(KERNEL).iso -display sdl -serial stdio -boot order=d \
		-drive if=none,id=kernos_disk,file=$(BUILD)/nvme/kernos-test-disk.img,format=raw \
		-device nvme,drive=kernos_disk,serial=KERNOS07

clean:
	rm -rf $(BUILD) $(ISO_DIR) $(KERNEL).iso flash/system/$(ISO_DIR) compile_commands.json .flash-programs
	find flash/ -type f -name "*.elf" -delete

-include $(SOURCES:%.c=$(BUILD)/%.d)

$(BUILD)/test-high-framebuffer.o: tests/high_framebuffer.asm
	mkdir -p $(dir $@)
	nasm -f elf64 $< -o $@

$(BUILD)/test-high-framebuffer: $(OBJECTS) $(BUILD)/test-high-framebuffer.o kernel/link.ld
	$(LD) -m elf_x86_64 -T kernel/link.ld -e test_high_framebuffer $(OBJECTS) $(BUILD)/test-high-framebuffer.o -o $@

.PHONY: qemu-test
qemu-test: iso $(BUILD)/test-high-framebuffer
	python3 tests/qemu_boot.py

$(BUILD)/test-block-fixture.o: tests/block_fixture.c
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/test-storage: $(OBJECTS) $(BUILD)/test-block-fixture.o $(BUILD)/tests/system_fixture.o kernel/link.ld
	$(LD) -m elf_x86_64 -T kernel/link.ld --wrap=ahci_init --wrap=storage_init \
		$(filter %.o,$^) -o $@

.PHONY: qemu-storage-test
qemu-storage-test: iso $(BUILD)/test-storage
	python3 tests/qemu_storage.py

USER_CFLAGS := -m64 -mcmodel=large -ffreestanding -fno-pie -fno-stack-protector \
	-mno-red-zone -mgeneral-regs-only -fno-asynchronous-unwind-tables -O2 -Wall -Wextra

ifneq ($(MAKECMDGOALS),clean)
include $(BUILD)/programs.mk
endif

$(BUILD)/programs.mk: user/programs.toml tools/user_programs.py
	python3 tools/user_programs.py $< make $@

.PHONY: user-apps flash-apps
user-apps: $(USER_ELFS)
flash-apps: user-apps
	python3 tools/user_programs.py user/programs.toml install flash $(BUILD)/user .flash-programs

$(BUILD)/user/start.o: user/start.asm
	mkdir -p $(dir $@)
	nasm -f elf64 $< -o $@

$(BUILD)/user/objects/%.o: %.c Makefile
	mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -MMD -MP -c $< -o $@

-include $(shell test ! -d $(BUILD)/user/objects || find $(BUILD)/user/objects -name '*.d')

$(BUILD)/graphics-framebuffer-%.o: tools/graphics_framebuffer.asm
	mkdir -p $(dir $@)
	nasm -DDEPTH=$* -f elf64 $< -o $@

$(BUILD)/test-graphics-framebuffer-%: $(OBJECTS) $(BUILD)/graphics-framebuffer-%.o kernel/link.ld
	$(LD) -m elf_x86_64 -T kernel/link.ld -e test_graphics_framebuffer $(filter %.o,$^) -o $@

.PHONY: qemu-graphics-test
qemu-graphics-test: iso $(BUILD)/test-graphics-framebuffer-15 $(BUILD)/test-graphics-framebuffer-32
	python3 tools/qemu_092.py --output evidence/evidence-v0.9/0.9.2

QEMU_093_EVIDENCE ?= evidence/evidence-v0.9/0.9.3

.PHONY: qemu-graphics-api-test
qemu-graphics-api-test: iso $(BUILD)/test-graphics-framebuffer-15 $(BUILD)/test-graphics-framebuffer-32
	python3 tools/qemu_093.py --output "$(QEMU_093_EVIDENCE)/api"
	python3 tools/qemu_092.py --output "$(QEMU_093_EVIDENCE)/framebuffer"

QEMU_094_EVIDENCE ?= evidence/evidence-v0.9/0.9.4

.PHONY: qemu-scallop-test test-hid-pointer
qemu-scallop-test: iso
	python3 tools/qemu_094.py --output "$(QEMU_094_EVIDENCE)/scallop"

test-hid-pointer:
	mkdir -p $(BUILD)
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -fsanitize=undefined tools/test_hid_pointer.c kernel/drivers/hid_pointer.c -o $(BUILD)/test-hid-pointer
	$(BUILD)/test-hid-pointer

$(BUILD)/i2c-descriptor-fixture.o: tools/i2c_pointer_fixture.asm doc/archftrhardware/syna3132-report-descriptor.bin
	mkdir -p $(dir $@)
	nasm -f elf64 $< -o $@

$(BUILD)/test-i2c-pointer: $(OBJECTS) $(BUILD)/tools/i2c_pointer_fixture.o $(BUILD)/i2c-descriptor-fixture.o kernel/link.ld
	$(LD) -m elf_x86_64 -T kernel/link.ld --wrap=elitebook_touchpad_bind $(filter %.o,$^) -o $@

.PHONY: test-elitebook-gpio
test-elitebook-gpio:
	mkdir -p $(BUILD)
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -fsanitize=undefined tools/test_elitebook_gpio.c kernel/arch/x86_64/elitebook_gpio.c -o $(BUILD)/test-elitebook-gpio
	$(BUILD)/test-elitebook-gpio doc/archftrhardware/dsdt.dat

.PHONY: test-elitebook-pci
test-elitebook-pci:
	mkdir -p $(BUILD)
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -fsanitize=undefined tools/test_elitebook_pci.c kernel/drivers/elitebook_touchpad.c kernel/drivers/pci_bar.c kernel/arch/x86_64/elitebook_gpio.c -o $(BUILD)/test-elitebook-pci
	$(BUILD)/test-elitebook-pci doc/archftrhardware/dsdt.dat

.PHONY: test-acpi-s5
test-acpi-s5:
	mkdir -p $(BUILD)
	$(HOSTCC) -std=c11 -ffreestanding -ffunction-sections -Wall -Wextra -Werror -Dstrncmp=kernos_strncmp -c kernel/arch/x86_64/acpi_sleep.c -o $(BUILD)/acpi-s5-test.o
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -Wl,--gc-sections tools/test_acpi_s5.c $(BUILD)/acpi-s5-test.o -o $(BUILD)/test-acpi-s5
	$(BUILD)/test-acpi-s5 doc/archftrhardware/dsdt.dat
