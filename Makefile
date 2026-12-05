# XinM_Kernel - multi-architecture build system
# Copyright (c) 2026 MengYou Studio. All rights reserved.

ARCH        ?= x86_64
BUILD       ?= build
OUT         := $(BUILD)
KCFLAGS     := -std=gnu11 -ffreestanding -fno-stack-protector -fno-pic \
               -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare \
               -Ikernel/include -Iinclude
KCFLAGS64   := $(KCFLAGS) -m64 -mno-red-zone -mcmodel=kernel -mno-sse -mno-mmx
KCFLAGS32   := $(KCFLAGS) -m32 -mno-sse -mno-mmx
BOOTCC      := clang
BOOTCFLAGS  := --target=x86_64-pc-windows-msvc -ffreestanding -fno-stack-protector \
               -fno-builtin -mno-red-zone -O2 -g -Wall -Wextra \
               -Wno-unused-parameter -Ibootloader/include -Iinclude
LD          := ld
LLD         := lld-link
ZIG         ?= $(shell command -v zig 2>/dev/null || echo /home/user/.local/lib/python3.12/site-packages/ziglang/zig)
XINM_ZIG    := $(if $(shell command -v clang 2>/dev/null),0,1)
ifeq ($(XINM_ZIG),1)
BOOTCC      := $(ZIG) cc
BOOTCFLAGS  := -target x86_64-windows -ffreestanding -fno-stack-protector \
               -fno-builtin -mno-red-zone -O2 -g -Wall -Wextra \
               -Wno-unused-parameter -Defi_main=EfiMain -Ibootloader/include -Iinclude
endif
LIBGCC64    := $(shell gcc -print-libgcc-file-name)

X64_OBJ := $(OUT)/x64/obj
X64_BIN := $(OUT)/x64

X64_KSRCS := \
    kernel/arch/x86_64/start.S \
    kernel/arch/x86_64/cpu.c \
    kernel/core/kmain.c \
    kernel/core/bootlog.c \
    kernel/core/console.c \
    kernel/mm/pmm.c \
    kernel/arch/x86_64/vmm.c \
    kernel/arch/x86_64/gdt.c \
    kernel/arch/x86_64/gdt_asm.S \
    kernel/arch/x86_64/idt.c \
    kernel/arch/x86_64/isr.S \
    kernel/arch/x86_64/context.S \
    kernel/arch/x86_64/irq.c \
    kernel/arch/x86_64/syscall_entry.S \
    kernel/core/sched.c \
    kernel/core/syscall.c \
    kernel/compat/linux/linux.c \
    kernel/compat/win32/win32.c \
    kernel/compat/x64emu/x64emu.c \
    kernel/core/elfuser.c \
    kernel/core/timer.c \
    kernel/drivers/keyboard.c \
    kernel/drivers/mouse.c \
    kernel/drivers/block.c \
    kernel/drivers/pci.c \
    kernel/drivers/virtio_blk.c \
    kernel/net/e1000.c \
    kernel/net/net.c \
    kernel/mm/heap.c \
    kernel/fs/vfs.c \
    kernel/fs/fat32.c \
    kernel/fs/fat12.c \
    kernel/fs/exfat.c \
    kernel/fs/ramfs.c \
    kernel/fs/devfs.c \
    kernel/lib/printf.c \
    kernel/lib/string.c \
    kernel/font8x16.c \
    kernel/drivers/uart16550.c

X64_KOBJS := $(patsubst kernel/%.c,$(X64_OBJ)/%.o,$(patsubst kernel/%.S,$(X64_OBJ)/%.o,$(X64_KSRCS)))

# XinM_Desktop is a separate repository.  Point DESKTOP_DIR at a checkout to
# link the graphical compositor into the kernel image; leave it empty for a
# headless kernel + userland shell build.
DESKTOP_DIR ?=
ifneq ($(strip $(DESKTOP_DIR)),)
KCFLAGS64 += -DXINM_DESKTOP -I$(DESKTOP_DIR)/include
X64_KOBJS += $(X64_OBJ)/desktop/desktop.o $(X64_OBJ)/desktop/ttf.o
$(X64_OBJ)/desktop/%.o: $(DESKTOP_DIR)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(filter-out -mno-sse -mno-mmx,$(KCFLAGS64)) -msse2 -mfpmath=sse -c $< -o $@
endif

X64_BSRCS := \
    bootloader/common/util.c \
    bootloader/x86_64/main.c \
    bootloader/x86_64/splash.c \
    bootloader/x86_64/page.c \
    bootloader/x86_64/jump.S
X64_BOBJS := $(patsubst bootloader/%.c,$(OUT)/x64/boot/%.o,$(patsubst bootloader/%.S,$(OUT)/x64/boot/%.o,$(X64_BSRCS)))

UCFLAGS     := -std=gnu11 -ffreestanding -fno-pie -fno-stack-protector \
               -mno-red-zone -mno-sse -mno-mmx -O2 -g -Wall -Wextra \
               -Iuserland/include -Iinclude
X64_UOBJ    := $(OUT)/x64/user
X64_USRCS   := userland/lib/start_x86_64.S userland/lib/lib.c userland/init/main.c
X64_UOBJS   := $(X64_UOBJ)/start.o $(X64_UOBJ)/lib.o $(X64_UOBJ)/main.o

.PHONY: all x64 ia32 arm64 image image-ia32 image-arm64 image-all run-x64 run-ia32 run-i686 run-arm64 clean dist data

all: x64 ia32 arm64

x64: $(X64_BIN)/xinm_x86_64.elf $(X64_BIN)/BOOTX64.EFI $(X64_BIN)/init_x86_64.elf

$(X64_OBJ)/%.o: kernel/%.c
	@mkdir -p $(dir $@)
	$(CC) $(KCFLAGS64) -c $< -o $@

$(X64_OBJ)/%.o: kernel/%.S
	@mkdir -p $(dir $@)
	$(CC) $(KCFLAGS64) -c $< -o $@

$(OUT)/x64/boot/%.o: bootloader/%.c
	@mkdir -p $(dir $@)
	$(BOOTCC) $(BOOTCFLAGS) -c $< -o $@

$(OUT)/x64/boot/%.o: bootloader/%.S
	@mkdir -p $(dir $@)
	$(BOOTCC) $(BOOTCFLAGS) -c $< -o $@

$(X64_BIN)/xinm_x86_64.elf: $(X64_KOBJS) kernel/arch/x86_64/linker.ld
	$(LD) -T kernel/arch/x86_64/linker.ld -o $@ $(X64_KOBJS) $(LIBGCC64)

$(X64_BIN)/BOOTX64.EFI: $(X64_BOBJS)
ifeq ($(XINM_ZIG),1)
	$(ZIG) cc -target x86_64-windows -nostdlib -Wl,--subsystem=efi_application -Wl,--entry,EfiMain -o $@ $(X64_BOBJS)
else
	$(LLD) /subsystem:efi_application /entry:efi_main /nodefaultlib /machine:x64 /out:$@ $(X64_BOBJS)
endif

$(X64_UOBJ)/start.o: userland/lib/start_x86_64.S
	@mkdir -p $(dir $@)
	$(CC) $(UCFLAGS) -m64 -c $< -o $@

$(X64_UOBJ)/%.o: userland/lib/%.c
	@mkdir -p $(dir $@)
	$(CC) $(UCFLAGS) -m64 -c $< -o $@

$(X64_UOBJ)/%.o: userland/init/%.c
	@mkdir -p $(dir $@)
	$(CC) $(UCFLAGS) -m64 -c $< -o $@

$(X64_BIN)/init_x86_64.elf: $(X64_UOBJS) userland/x86_64.ld
	$(LD) -m elf_x86_64 -T userland/x86_64.ld -o $@ $(X64_UOBJS)

linux-test:
	@mkdir -p $(OUT)
	@gcc -c -nostdlib -fno-stack-protector tools/linux_hello.S -o $(OUT)/linux_hello.o
	@ld -static -nostdlib -o $(OUT)/linux-hello $(OUT)/linux_hello.o
	@echo "Linux test ELF: $(OUT)/linux-hello"

win-test:
	@mkdir -p $(OUT)
	@if command -v x86_64-w64-mingw32-gcc >/dev/null 2>&1; then \
	  x86_64-w64-mingw32-gcc -nostdlib -fno-stack-protector -Wl,-e,entry -o $(OUT)/win-hello.exe tools/win/win_hello.c -lkernel32; \
	  echo "Windows test PE: $(OUT)/win-hello.exe"; \
	elif [ -f tools/win/win-hello.exe ]; then \
	  cp tools/win/win-hello.exe $(OUT)/win-hello.exe; echo "Windows test PE: reused tools/win/win-hello.exe"; \
	else echo "win-test: mingw not installed and no prebuilt PE" >&2; exit 1; fi

image: x64 linux-test win-test
	@mkdir -p $(OUT)
	@rm -f $(OUT)/esp-x64.img
	@truncate -s 64M $(OUT)/esp-x64.img
	@mkfs.vfat -F 32 -n XINMESP $(OUT)/esp-x64.img >/dev/null
	@mmd -i $(OUT)/esp-x64.img ::/EFI ::/EFI/BOOT ::/EFI/XinM ::/bin ::/fonts
	@mcopy -i $(OUT)/esp-x64.img $(X64_BIN)/BOOTX64.EFI ::/EFI/BOOT/BOOTX64.EFI
	@mcopy -i $(OUT)/esp-x64.img $(X64_BIN)/xinm_x86_64.elf ::/EFI/XinM/xinm_x86_64.elf
	@mcopy -i $(OUT)/esp-x64.img $(X64_BIN)/init_x86_64.elf ::/EFI/XinM/init_x86_64.elf
	@mcopy -i $(OUT)/esp-x64.img bootloader/assets/bootlogo1920.bgra ::/EFI/XinM/bootlogo1920.bgra
	@mcopy -i $(OUT)/esp-x64.img bootloader/assets/bootlogo1280.bgra ::/EFI/XinM/bootlogo1280.bgra
	@mcopy -i $(OUT)/esp-x64.img bootloader/assets/bootlogo1280x800.bgra ::/EFI/XinM/bootlogo1280x800.bgra
	@mcopy -i $(OUT)/esp-x64.img bootloader/assets/bootlogo1024.bgra ::/EFI/XinM/bootlogo1024.bgra
	@mcopy -i $(OUT)/esp-x64.img $(OUT)/linux-hello ::/bin/LXHELLO.BIN
	@mcopy -i $(OUT)/esp-x64.img $(OUT)/win-hello.exe ::/bin/WINH.EXE
ifneq ($(strip $(DESKTOP_DIR)),)
	@mcopy -i $(OUT)/esp-x64.img $(DESKTOP_DIR)/assets/UI.TTF ::/fonts/UI.TTF
endif
	@echo "ESP image: $(OUT)/esp-x64.img"

run-x64: image data
	@mkdir -p $(OUT)/firmware
	@[ -f $(OUT)/firmware/OVMF_VARS_4M.fd ] || cp /usr/share/OVMF/OVMF_VARS_4M.fd $(OUT)/firmware/OVMF_VARS_4M.fd
	@qemu-system-x86_64 -machine q35 -cpu max -m 1024 \
	    -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
	    -drive if=pflash,format=raw,file=$(OUT)/firmware/OVMF_VARS_4M.fd \
	    -drive if=virtio,format=raw,file=$(OUT)/esp-x64.img \
	    -drive if=virtio,format=raw,file=$(OUT)/data.img \
	    -netdev user,id=n0 -device e1000,netdev=n0 \
	    -serial mon:stdio -display none -no-reboot

clean:
	rm -rf $(BUILD)

# ---------------------------------------------------------------------------
# i686 (32-bit) kernel, IA32 UEFI bootloader and userland
# ---------------------------------------------------------------------------
LIBGCC32    := $(shell gcc -m32 -print-libgcc-file-name)
I686_OBJ    := $(OUT)/i686/obj
I686_BIN    := $(OUT)/i686
I686_CFLAGS := $(KCFLAGS) -m32 -fno-pic -mno-sse -mno-mmx

I686_KSRCS := \
    kernel/arch/i686/start.S \
    kernel/arch/i686/cpu.c \
    kernel/core/kmain.c \
    kernel/core/bootlog.c \
    kernel/core/console.c \
    kernel/mm/pmm.c \
    kernel/arch/i686/vmm.c \
    kernel/arch/i686/gdt.c \
    kernel/arch/i686/gdt_asm.S \
    kernel/arch/i686/idt.c \
    kernel/arch/i686/isr.S \
    kernel/arch/i686/context.S \
    kernel/arch/i686/irq.c \
    kernel/core/sched.c \
    kernel/core/syscall.c \
    kernel/compat/linux/linux.c \
    kernel/compat/win32/win32.c \
    kernel/compat/x64emu/x64emu.c \
    kernel/core/elfuser.c \
    kernel/core/timer.c \
    kernel/drivers/keyboard.c \
    kernel/drivers/block.c \
    kernel/drivers/pci.c \
    kernel/drivers/virtio_blk.c \
    kernel/mm/heap.c \
    kernel/fs/vfs.c \
    kernel/fs/fat32.c \
    kernel/fs/fat12.c \
    kernel/fs/exfat.c \
    kernel/fs/ramfs.c \
    kernel/fs/devfs.c \
    kernel/lib/printf.c \
    kernel/lib/string.c \
    kernel/font8x16.c \
    kernel/drivers/uart16550.c

I686_KOBJS := $(patsubst kernel/%.c,$(I686_OBJ)/%.o,$(patsubst kernel/%.S,$(I686_OBJ)/%.o,$(I686_KSRCS)))

I686_BSRCS := \
    bootloader/common/util.c \
    bootloader/ia32/main.c \
    bootloader/ia32/page.c \
    bootloader/ia32/jump.S \
    bootloader/ia32/longmode.S
I686_BOBJS := $(patsubst bootloader/%.c,$(OUT)/i686/boot/%.o,$(patsubst bootloader/%.S,$(OUT)/i686/boot/%.o,$(I686_BSRCS)))

BOOTCFLAGS32 := --target=i686-pc-windows-msvc -ffreestanding -fno-stack-protector \
                -fno-builtin -O2 -g -Wall -Wextra -Wno-unused-parameter \
                -Ibootloader/include -Iinclude

UCFLAGS32 := -std=gnu11 -ffreestanding -fno-pie -fno-stack-protector \
             -m32 -mno-sse -mno-mmx -O2 -g -Wall -Wextra \
             -Iuserland/include -Iinclude
I686_UOBJ := $(OUT)/i686/user

.PHONY: i686 ia32 image-ia32 run-ia32 run-i686

i686: $(I686_BIN)/xinm_i686.elf $(I686_BIN)/init_i686.elf
ia32: i686 $(I686_BIN)/BOOTIA32.EFI

$(I686_OBJ)/%.o: kernel/%.c
	@mkdir -p $(dir $@)
	$(CC) $(I686_CFLAGS) -c $< -o $@

$(I686_OBJ)/%.o: kernel/%.S
	@mkdir -p $(dir $@)
	$(CC) $(I686_CFLAGS) -c $< -o $@

$(OUT)/i686/boot/%.o: bootloader/%.c
	@mkdir -p $(dir $@)
	$(BOOTCC) $(BOOTCFLAGS32) -c $< -o $@

$(OUT)/i686/boot/%.o: bootloader/%.S
	@mkdir -p $(dir $@)
	$(BOOTCC) $(BOOTCFLAGS32) -c $< -o $@

$(I686_BIN)/xinm_i686.elf: $(I686_KOBJS) kernel/arch/i686/linker.ld
	$(LD) -m elf_i386 -T kernel/arch/i686/linker.ld -o $@ $(I686_KOBJS) $(LIBGCC32)

$(I686_BIN)/BOOTIA32.EFI: $(I686_BOBJS)
	$(LLD) /subsystem:efi_application /entry:efi_main /nodefaultlib /machine:x86 /safeseh:no /out:$@ $(I686_BOBJS)

$(I686_UOBJ)/start.o: userland/lib/start_i686.S
	@mkdir -p $(dir $@)
	$(CC) $(UCFLAGS32) -c $< -o $@

$(I686_UOBJ)/%.o: userland/lib/%.c
	@mkdir -p $(dir $@)
	$(CC) $(UCFLAGS32) -c $< -o $@

$(I686_UOBJ)/%.o: userland/init/%.c
	@mkdir -p $(dir $@)
	$(CC) $(UCFLAGS32) -c $< -o $@

$(I686_BIN)/init_i686.elf: $(I686_UOBJ)/start.o $(I686_UOBJ)/lib.o $(I686_UOBJ)/main.o userland/i686.ld
	$(LD) -m elf_i386 -T userland/i686.ld -o $@ $(I686_UOBJ)/start.o $(I686_UOBJ)/lib.o $(I686_UOBJ)/main.o $(LIBGCC32)

image-ia32: x64 i686 ia32 linux-test
	@mkdir -p $(OUT)
	@rm -f $(OUT)/esp-ia32.img
	@truncate -s 96M $(OUT)/esp-ia32.img
	@mkfs.vfat -F 32 -n XINMIA32 $(OUT)/esp-ia32.img >/dev/null
	@mmd -i $(OUT)/esp-ia32.img ::/EFI ::/EFI/BOOT ::/EFI/XinM ::/bin
	@mcopy -i $(OUT)/esp-ia32.img $(I686_BIN)/BOOTIA32.EFI ::/EFI/BOOT/BOOTIA32.EFI
	@mcopy -i $(OUT)/esp-ia32.img $(I686_BIN)/xinm_i686.elf ::/EFI/XinM/xinm_i686.elf
	@mcopy -i $(OUT)/esp-ia32.img $(I686_BIN)/init_i686.elf ::/EFI/XinM/init_i686.elf
	@mcopy -i $(OUT)/esp-ia32.img $(X64_BIN)/xinm_x86_64.elf ::/EFI/XinM/xinm_x86_64.elf
	@mcopy -i $(OUT)/esp-ia32.img $(X64_BIN)/init_x86_64.elf ::/EFI/XinM/init_x86_64.elf
	@mcopy -i $(OUT)/esp-ia32.img $(OUT)/linux-hello ::/bin/LXHELLO.BIN
	@echo "IA32 ESP image: $(OUT)/esp-ia32.img"

run-ia32: image-ia32
	@mkdir -p $(OUT)/firmware
	@[ -f $(OUT)/firmware/OVMF32_VARS_4M.fd ] || cp /usr/share/OVMF/OVMF32_VARS_4M.fd $(OUT)/firmware/OVMF32_VARS_4M.fd
	@qemu-system-x86_64 -machine q35 -cpu max -m 512 \
	    -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF32_CODE_4M.secboot.fd \
	    -drive if=pflash,format=raw,file=$(OUT)/firmware/OVMF32_VARS_4M.fd \
	    -drive if=virtio,format=raw,file=$(OUT)/esp-ia32.img \
	    -drive if=virtio,format=raw,file=$(OUT)/data.img \
	    -serial mon:stdio -display none -no-reboot

run-i686: image-ia32 data
	@mkdir -p $(OUT)/firmware
	@[ -f $(OUT)/firmware/OVMF32_VARS_4M.fd ] || cp /usr/share/OVMF/OVMF32_VARS_4M.fd $(OUT)/firmware/OVMF32_VARS_4M.fd
	@qemu-system-x86_64 -machine q35 -cpu qemu32 -m 512 \
	    -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF32_CODE_4M.secboot.fd \
	    -drive if=pflash,format=raw,file=$(OUT)/firmware/OVMF32_VARS_4M.fd \
	    -drive if=virtio,format=raw,file=$(OUT)/esp-ia32.img \
	    -drive if=virtio,format=raw,file=$(OUT)/data.img \
	    -serial mon:stdio -display none -no-reboot

# ---------------------------------------------------------------------------
# ARM64 kernel, AA64 UEFI bootloader and userland
# ---------------------------------------------------------------------------
ARM64_CC    := aarch64-linux-gnu-gcc
ARM64_LD    := aarch64-linux-gnu-ld
ARM64_OBJ   := $(OUT)/arm64/obj
ARM64_BIN   := $(OUT)/arm64
ARM64_CFLAGS := $(KCFLAGS) -march=armv8-a -mgeneral-regs-only \
                -mno-outline-atomics -fno-pic -fno-pie

ARM64_KSRCS := \
    kernel/arch/arm64/start.S \
    kernel/arch/arm64/vectors.S \
    kernel/arch/arm64/context.S \
    kernel/arch/arm64/cpu.c \
    kernel/arch/arm64/vmm.c \
    kernel/core/kmain.c \
    kernel/core/bootlog.c \
    kernel/core/console.c \
    kernel/mm/pmm.c \
    kernel/mm/heap.c \
    kernel/core/sched.c \
    kernel/core/syscall.c \
    kernel/compat/linux/linux.c \
    kernel/compat/win32/win32.c \
    kernel/core/elfuser.c \
    kernel/core/timer.c \
    kernel/drivers/block.c \
    kernel/drivers/pci.c \
    kernel/drivers/virtio_mmio.c \
    kernel/drivers/uart16550.c \
    kernel/fs/vfs.c \
    kernel/fs/fat32.c \
    kernel/fs/fat12.c \
    kernel/fs/exfat.c \
    kernel/fs/ramfs.c \
    kernel/fs/devfs.c \
    kernel/lib/printf.c \
    kernel/lib/string.c \
    kernel/font8x16.c

ARM64_KOBJS := $(patsubst kernel/%.c,$(ARM64_OBJ)/%.o,$(patsubst kernel/%.S,$(ARM64_OBJ)/%.o,$(ARM64_KSRCS)))

ARM64_BSRCS := \
    bootloader/common/util.c \
    bootloader/arm64/main.c \
    bootloader/arm64/page.c \
    bootloader/arm64/jump.S
ARM64_BOBJS := $(patsubst bootloader/%.c,$(OUT)/arm64/boot/%.o,$(patsubst bootloader/%.S,$(OUT)/arm64/boot/%.o,$(ARM64_BSRCS)))

BOOTCFLAGS_ARM64 := --target=aarch64-pc-windows-msvc -ffreestanding \
                    -fno-stack-protector -fno-builtin -O2 -g -Wall -Wextra \
                    -Wno-unused-parameter -Ibootloader/include -Iinclude
ARM64_UCFLAGS := -std=gnu11 -ffreestanding -fno-pie -fno-stack-protector \
                 -O2 -g -Wall -Wextra -Iuserland/include -Iinclude
ARM64_UOBJ := $(OUT)/arm64/user
ARM64_USRCS := userland/lib/start_arm64.S userland/lib/lib.c userland/init/main.c
ARM64_UOBJS := $(ARM64_UOBJ)/start.o $(ARM64_UOBJ)/lib.o $(ARM64_UOBJ)/main.o

.PHONY: arm64 image-arm64 run-arm64

arm64: $(ARM64_BIN)/xinm_arm64.elf $(ARM64_BIN)/BOOTAA64.EFI $(ARM64_BIN)/init_arm64.elf

$(ARM64_OBJ)/%.o: kernel/%.c
	@mkdir -p $(dir $@)
	$(ARM64_CC) $(ARM64_CFLAGS) -c $< -o $@

$(ARM64_OBJ)/%.o: kernel/%.S
	@mkdir -p $(dir $@)
	$(ARM64_CC) $(ARM64_CFLAGS) -c $< -o $@

$(OUT)/arm64/boot/%.o: bootloader/%.c
	@mkdir -p $(dir $@)
	$(BOOTCC) $(BOOTCFLAGS_ARM64) -c $< -o $@

$(OUT)/arm64/boot/%.o: bootloader/%.S
	@mkdir -p $(dir $@)
	$(BOOTCC) $(BOOTCFLAGS_ARM64) -c $< -o $@

$(ARM64_BIN)/xinm_arm64.elf: $(ARM64_KOBJS) kernel/arch/arm64/linker.ld
	$(ARM64_LD) -T kernel/arch/arm64/linker.ld -o $@ $(ARM64_KOBJS) \
	    $(shell $(ARM64_CC) -print-libgcc-file-name)

$(ARM64_BIN)/BOOTAA64.EFI: $(ARM64_BOBJS)
	$(LLD) /subsystem:efi_application /entry:efi_main /nodefaultlib \
	    /machine:arm64 /out:$@ $(ARM64_BOBJS)

$(ARM64_UOBJ)/%.o: userland/lib/%.c
	@mkdir -p $(dir $@)
	$(ARM64_CC) $(ARM64_UCFLAGS) -march=armv8-a -c $< -o $@

$(ARM64_UOBJ)/%.o: userland/init/%.c
	@mkdir -p $(dir $@)
	$(ARM64_CC) $(ARM64_UCFLAGS) -march=armv8-a -c $< -o $@

$(ARM64_UOBJ)/start.o: userland/lib/start_arm64.S
	@mkdir -p $(dir $@)
	$(ARM64_CC) $(ARM64_UCFLAGS) -march=armv8-a -c $< -o $@

$(ARM64_BIN)/init_arm64.elf: $(ARM64_UOBJS) userland/arm64.ld
	$(ARM64_LD) -T userland/arm64.ld -o $@ $(ARM64_UOBJS)

image-arm64: arm64
	@mkdir -p $(OUT)
	@rm -f $(OUT)/esp-arm64.img
	@truncate -s 96M $(OUT)/esp-arm64.img
	@mkfs.vfat -F 32 -n XINMA64 $(OUT)/esp-arm64.img >/dev/null
	@mmd -i $(OUT)/esp-arm64.img ::/EFI ::/EFI/BOOT ::/EFI/XinM
	@mcopy -i $(OUT)/esp-arm64.img $(ARM64_BIN)/BOOTAA64.EFI ::/EFI/BOOT/BOOTAA64.EFI
	@mcopy -i $(OUT)/esp-arm64.img $(ARM64_BIN)/xinm_arm64.elf ::/EFI/XinM/xinm_arm64.elf
	@mcopy -i $(OUT)/esp-arm64.img $(ARM64_BIN)/init_arm64.elf ::/EFI/XinM/init_arm64.elf
	@echo "ARM64 ESP image: $(OUT)/esp-arm64.img"

run-arm64: image-arm64 data
	@mkdir -p $(OUT)/firmware
	@[ -f $(OUT)/firmware/AAVMF_VARS.fd ] || cp /usr/share/AAVMF/AAVMF_VARS.fd $(OUT)/firmware/AAVMF_VARS.fd
	@qemu-system-aarch64 -machine virt -cpu cortex-a57 -m 1024 \
	    -drive if=pflash,format=raw,readonly=on,file=/usr/share/AAVMF/AAVMF_CODE.fd \
	    -drive if=pflash,format=raw,file=$(OUT)/firmware/AAVMF_VARS.fd \
	    -drive if=none,id=data,format=raw,file=$(OUT)/data.img \
	    -device virtio-blk-device,drive=data,bootindex=2 \
	    -drive if=none,id=esp,format=raw,file=$(OUT)/esp-arm64.img \
	    -device virtio-blk-device,drive=esp,bootindex=1 \
	    -device ramfb \
	    -serial mon:stdio -display none -no-reboot

# ---------------------------------------------------------------------------
# Shared FAT32 data disk used by the QEMU smoke tests
# ---------------------------------------------------------------------------
$(OUT)/data.img:
	@mkdir -p $(OUT)
	@python3 tools/mkexfat.py $@
	@echo "Data image: $@ (exFAT)"

data: $(OUT)/data.img

image-all: image image-ia32 image-arm64
