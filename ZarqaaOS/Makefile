# Zarqaa OS Makefile
.DEFAULT_GOAL := all
.PHONY: all iso clean run run-e1000 run-hda run-e1000-hda check

ifeq ($(OS),Windows_NT)
    $(warning Build might fail on Windows without a Unix-like environment (WSL, MSYS2, Git Bash) due to Unix commands like mkdir, rm, cp.)
endif

ifeq ($(OS),Windows_NT)
    LLVM_PATH ?= C:/Program Files/LLVM/bin/
    CC = "$(LLVM_PATH)clang.exe"
    LD = "$(LLVM_PATH)ld.lld.exe"
    AR = "$(LLVM_PATH)llvm-ar.exe"
else
    CC = clang
    LD = ld.lld
    AR = llvm-ar
endif

# Compiler Flags
# -nostdinc keeps host libc headers (/usr/include) out of the freestanding build
CLANG_INC := $(shell $(CC) -print-resource-dir)/include

CFLAGS = -target x86_64-pc-none-elf -nostdinc -isystem "$(CLANG_INC)" \
         -ffreestanding -fno-stack-protector -fno-stack-check -fno-lto -fno-pic -fno-pie \
         -m64 -march=x86-64 -mno-80387 -mno-mmx -msse -msse2 -mno-red-zone \
         -Wall -Wextra -isystem include/compat -Iinclude -Ilibs/lexbor_src/source \
         -Idesktop/applications/browser/include -Ilibs/lwip/src/include -Iinclude/net \
         -Ilibs/mbedtls/include -Ilibs/uACPI/include -Ilibs/sqlite -Ilibs/pixman -Idrivers/gpu/virgl -Ilibs/minimp3 -Ilibs/h264bsd/src -Idrivers/video -Ilibs/miniz \
         -Ilibs/stb_textedit \
         -Idrivers/gpu/intel_gen7/mesa_shim -Ithird_party/mesa-genxml/generated \
         -DSQLITE_OS_OTHER=1 -DSQLITE_TEMP_STORE=3 -DSQLITE_NO_SYNC=1 -DSQLITE_OMIT_FLOATING_POINT=1 -DSQLITE_OMIT_DATETIME_FUNCS=1 \
         -DZARQAA_ENABLE_EXPERIMENTAL_SMP=1 \
         -include string.h -include stdlib.h \
         -mcmodel=kernel
# Test-only switches, e.g. make ZARQAA_EXTRA_CFLAGS=-DZARQAA_NVME_SELFTEST=1
CFLAGS += $(ZARQAA_EXTRA_CFLAGS)

# Emit .d files so header edits rebuild every object that includes them
DEPFLAGS = -MMD -MP

# Linker Flags
LDFLAGS = -nostdlib -static -no-pie -z text -z max-page-size=0x1000 -T linker.ld

# Directories
BUILD_DIR = build
LIMINE_TOOL ?= limine/limine
OBJ_DIR = $(BUILD_DIR)/obj

# Source Files
C_SOURCES = kernel/main.c \
            kernel/string.c \
            kernel/printf.c \
            kernel/gdt.c \
            kernel/idt.c \
            kernel/irq.c \
            kernel/hardware_sensors.c \
            kernel/pci.c \
            kernel/msi.c \
            kernel/pic.c \
            kernel/pmm.c \
            kernel/vmm.c \
            kernel/heap.c \
            kernel/libgcc_stub.c \
            kernel/scheduler.c \
            kernel/sync.c \
            kernel/watchdog.c \
            kernel/mempressure.c \
            kernel/sched_selftest.c \
            kernel/syscall.c \
            kernel/syslog.c \
            kernel/clipboard.c \
            kernel/driver_manager.c \
            kernel/early_boot_log.c \
            kernel/compat/posix_syscalls.c \
            kernel/smp.c \
            kernel/apic.c \
            kernel/cpu_local.c \
            kernel/acpi.c \
            kernel/acpi_os.c \
            kernel/elf.c

ASM_SOURCES = kernel/isr.asm \
              kernel/setjmp.asm

# uACPI
UACPI_SOURCES = $(wildcard libs/uACPI/source/*.c)
C_SOURCES += $(UACPI_SOURCES)

# Drivers
C_SOURCES += drivers/serial/serial.c \
             drivers/timer/pit.c \
             drivers/framebuffer/framebuffer.c \
             drivers/framebuffer/font.c \
             drivers/gpu/gpu_hal.c \
             drivers/gpu/gpu_renderer.c \
             drivers/gpu/intel_gpu.c \
             drivers/gpu/intel_gma.c \
             drivers/gpu/intel_gen7/intel_gen7.c \
             drivers/gpu/intel_gen7/gen7_renderclear.c \
            drivers/gpu/intel_gen7/gen7_3d_state.c \
             drivers/gpu/virtio_gpu.c \
             drivers/gpu/virgl/virgl_compositor.c \
              drivers/gpu/virgl/zr.c \
              drivers/gpu/virgl/zr_soft.c \
              drivers/gpu/virgl/zr_draw.c \
              drivers/gpu/virgl/zr_demo3d.c \
             drivers/virtio/virtqueue.c \
             drivers/network/network.c \
             drivers/network/rtl8139.c \
             drivers/network/rtl8168.c \
             drivers/network/e1000.c \
             drivers/network/igb.c \
             drivers/network/ethernetif.c \
             drivers/storage/ata.c \
             drivers/storage/ahci.c \
             drivers/storage/nvme.c \
             drivers/storage/storage_detector.c \
             drivers/audio/pc_speaker.c \
             drivers/audio/ac97.c \
             drivers/audio/hda.c \
              drivers/audio/mp3_decode.c \
  drivers/video/mp4_demux.c \
  drivers/video/intel_media_decode.c \
  libs/miniz/miniz.c \
  libs/miniz/miniz_tdef.c \
  libs/miniz/miniz_tinfl.c \
  libs/miniz/miniz_zip.c \
             drivers/usb/xhci.c \
             drivers/usb/usb_core.c \
             drivers/usb/usb_hid.c \
             drivers/usb_handoff.c

# lwIP
LWIP_SOURCES = $(wildcard libs/lwip/src/core/*.c) \
               $(wildcard libs/lwip/src/core/ipv4/*.c) \
               $(wildcard libs/lwip/src/netif/ethernet.c)
C_SOURCES += $(LWIP_SOURCES)

# mbedTLS
MBEDTLS_SOURCES = $(wildcard libs/mbedtls/library/*.c)
C_SOURCES += $(MBEDTLS_SOURCES)

# SQLite
C_SOURCES += libs/sqlite/sqlite3.c \
             libs/sqlite/os_zarqaa.c

# Pixman 2D SIMD Engine
PIXMAN_SOURCES = $(wildcard libs/pixman/*.c)
C_SOURCES += $(PIXMAN_SOURCES)

H264BSD_SOURCES = $(wildcard libs/h264bsd/src/*.c)
C_SOURCES += $(H264BSD_SOURCES)

# GUI engine
C_SOURCES += kernel/gui/graphics.c \
             kernel/gui/widget.c \
             kernel/gui/layer.c \
             kernel/gui/dirty_rect.c \
             kernel/gui/gfx_tls.c \
             gui/image.c \
             gui/zml_smart_renderer.c \
             gui/zr_game.c \
             gui/bitmap_icons.c \
             gui/zpaint.c \
             gui/zicons.c \
             gui/ztext.c \
             gui/zboot_card.c \
             gui/wallpaper_thumbnails.c \
             gui/wallpaper.c
# ZUI Library (Zarqaa UI API)
C_SOURCES += libzui/zui.c \
             libzui/zui_button.c \
             libzui/zui_label.c \
             libzui/zui_panel.c \
             libzui/zui_window.c \
             libzui/zui_html_parser.c

# HTML Engine
C_SOURCES += libhtml/dom.c \
             libhtml/parser.c \
             libhtml/css.c \
             libhtml/layout.c \
             libhtml/render.c \
             libhtml/svg_parser.c \
             libhtml/scene_builder.c

# Javascript Engine (Duktape) - use shim header to satisfy freestanding stdlib requirements
DUK_SOURCES = libs/duktape/duktape.c
# CRITICAL: Do NOT include -isystem include/compat here - the shim replaces all of those
DUK_FLAGS   = -target x86_64-pc-none-elf -ffreestanding -fno-stack-protector \
              -fno-lto -fno-pic -fno-pie -m64 -march=x86-64 -mno-80387 -mno-mmx \
              -msse -msse2 -mno-red-zone -mcmodel=kernel \
              -Ilibs/duktape -Iinclude \
              -include libs/duktape/zarqaa_duk_shim.h \
              -Wno-unused-parameter -Wno-sign-compare \
              -Wno-missing-field-initializers -Wno-redundant-decls \
              -Wno-implicit-function-declaration -Wno-error

# Compile duktape.c with its own special flags
DUK_OBJ = $(OBJ_DIR)/libs/duktape/duktape.o

# js_engine.c - compiled with special DUK_FLAGS rule (not via C_SOURCES)
# C_SOURCES += kernel/js/js_engine.c   <- intentionally excluded
CFLAGS += -Ilibs/duktape

# Graphics API (Client-side & Unified)
C_SOURCES += libzargraphics/zargraphics.c \
             libzargraphics/graphics_api.c \
             libzargraphics/render_queue.c \
             kernel/graphics/software_renderer.c \
             kernel/graphics/hardware_renderer.c

# Vector Engine (Zarqaa OS Renderer 3.0)
C_SOURCES += graphics/libvector/vector.c \
             graphics/libvector/bezier.c \
             graphics/libvector/path.c \
             graphics/libvector/shape.c \
             graphics/libvector/rasterizer.c \
             graphics/libvector/scene_graph.c

# Desktop environment
# wifi_manager.c is exposed as Network Lab (simulation only); it is not a hardware Wi-Fi driver.
# zar_test_app.c remains excluded because it bypasses Window Manager for compositor testing.
# Browser Pro C++ sources remain experimental until the kernel C++ ABI/runtime is implemented.
DESKTOP_SRCS = \
	desktop/desktop.c \
	desktop/taskbar.c \
	desktop/window_manager.c \
	desktop/app_host.c \
	desktop/icons.c \
	desktop/cursor.c \
	desktop/applications/terminal.c \
	desktop/applications/word.c \
	desktop/applications/file_manager.c \
	desktop/applications/text_editor.c \
	desktop/applications/task_manager.c \
	desktop/applications/settings.c \
	desktop/applications/calculator.c \
	desktop/applications/power_menu.c \
	desktop/applications/paint.c \
	desktop/applications/python_ide.c \
	desktop/applications/debug_console.c \
	desktop/applications/audio_player.c \
	desktop/applications/boot_logger.c \
	desktop/applications/device_manager.c \
	desktop/applications/image_viewer.c \
	desktop/applications/benchmark.c \
	desktop/applications/clock_app.c \
	desktop/applications/calendar_app.c \
	desktop/applications/sysinfo_app.c \
	desktop/applications/game2048.c \
	desktop/applications/minesweeper.c \
	desktop/applications/launchpad_app.c \
	desktop/applications/storage_detector_app.c \
	desktop/applications/html_viewer.c \
	desktop/applications/quantum_viewer.c \
	desktop/applications/search_app.c \
	desktop/applications/wifi_manager.c \
	gui/new_app_icons.c

C_SOURCES += $(DESKTOP_SRCS)

# Advanced Modular Browser
BROWSER_SOURCES = $(wildcard desktop/applications/browser/core/*.c) \
                  $(wildcard desktop/applications/browser/renderer/*.c) \
                  $(wildcard desktop/applications/browser/platform/*.c) \
                  $(wildcard desktop/applications/browser/ui/*.c)
C_SOURCES += $(BROWSER_SOURCES)

# Network User Libraries
C_SOURCES += libs/net/url.c \
             libs/net/http.c \
             libs/net/dns_manager.c \
             libs/resource/resource_manager.c

# Lexbor HTML Engine
LEXBOR_SOURCES = $(wildcard libs/lexbor_src/source/lexbor/*/*.c)
LEXBOR_SOURCES += $(wildcard libs/lexbor_src/source/lexbor/*/*/*.c)
LEXBOR_SOURCES += $(wildcard libs/lexbor_src/source/lexbor/*/*/*/*.c)
LEXBOR_SOURCES += $(wildcard libs/lexbor_src/source/lexbor/*/*/*/*/*.c)
LEXBOR_SOURCES += libs/lexbor_src/source/lexbor_port.c
LEXBOR_SOURCES := $(filter-out libs/lexbor_src/source/lexbor/utils/warc.c, $(LEXBOR_SOURCES))
LEXBOR_SOURCES := $(filter-out libs/lexbor_src/source/lexbor/ports/%, $(LEXBOR_SOURCES))
C_SOURCES += $(LEXBOR_SOURCES)

# Filesystem
C_SOURCES += filesystem/vfs.c \
             filesystem/ramfs.c \
             filesystem/fat.c \
             filesystem/tar.c

# Optional NetBSD rump kernel: `make RUMP=1` (libraries come from tools/build_rump.sh).
# Default builds contain none of it.
RUMP ?= 0
RUMP_OUT ?= build/rump
RUMP_STAMP = $(BUILD_DIR)/rump.stamp
RUMP_LIBDIR = $(RUMP_OUT)/dest/rumprun-x86_64/lib/rumprun-hw
RUMP_BMKDIR = $(RUMP_OUT)/obj/lib
RUMP_PCI_AR = $(BUILD_DIR)/rump_pci.a
# Components registering through link sets need whole-archive; rump_glue.c replaces
# rumppci.o/rumpdma.o of librumpdev_pci.a (see $(RUMP_PCI_AR)).
RUMP_COMPONENTS = $(RUMP_LIBDIR)/librump.a $(RUMP_LIBDIR)/librumpdev.a $(RUMP_PCI_AR) \
                  $(RUMP_LIBDIR)/librumpdev_miiphy.a $(RUMP_LIBDIR)/librumpdev_pci_if_pcn.a \
                  $(RUMP_LIBDIR)/librumpnet.a $(RUMP_LIBDIR)/librumpnet_net.a \
                  $(RUMP_LIBDIR)/librumpnet_netinet.a $(RUMP_LIBDIR)/librumpnet_config.a \
                  $(RUMP_LIBDIR)/librumpvfs.a $(RUMP_LIBDIR)/librumpdev_bpf.a
RUMP_BMK = $(RUMP_BMKDIR)/libbmk_rumpuser/libbmk_rumpuser.a $(RUMP_BMKDIR)/libbmk_core/libbmk_core.a
ifeq ($(RUMP),1)
C_SOURCES += kernel/rump/rump_glue.c
RUMP_LD = $(BUILD_DIR)/linker_rump.ld
LDFLAGS := $(subst -T linker.ld,-T $(RUMP_LD),$(LDFLAGS)) --strip-debug
RUMP_LINK = --whole-archive $(RUMP_COMPONENTS) --no-whole-archive $(RUMP_BMK)
RUMP_DEPS = $(RUMP_COMPONENTS) $(RUMP_BMK) $(RUMP_LD)
$(OBJ_DIR)/kernel/main.o: CFLAGS += -DZARQAA_RUMP=1
# linker.ld plus a PT_TLS segment and .tdata/.tbss output sections
$(RUMP_LD): linker.ld kernel/rump/linker_tls.sed
	@mkdir -p $(BUILD_DIR)
	@sed -f kernel/rump/linker_tls.sed linker.ld > $@
endif

# main.c is the only object that reads RUMP; rebuild it when the switch flips.
$(RUMP_STAMP): FORCE
	@mkdir -p $(BUILD_DIR)
	@echo "RUMP=$(RUMP)" | cmp -s - $@ || echo "RUMP=$(RUMP)" > $@
$(OBJ_DIR)/kernel/main.o: $(RUMP_STAMP)
FORCE:

$(RUMP_PCI_AR): $(RUMP_LIBDIR)/librumpdev_pci.a
	@mkdir -p $(BUILD_DIR)
	@cp $< $@
	@$(AR) d $@ rumppci.o rumpdma.o

# Object Files
C_OBJECTS = $(patsubst %.c, $(OBJ_DIR)/%.o, $(C_SOURCES))
ASM_OBJECTS = $(patsubst %.asm, $(OBJ_DIR)/%.o, $(ASM_SOURCES))
JS_ENGINE_OBJ = $(OBJ_DIR)/kernel/js/js_engine.o
OBJECTS = $(C_OBJECTS) $(ASM_OBJECTS) $(DUK_OBJ) $(JS_ENGINE_OBJ)

# User Space Applications
USR_DIR = usr
USR_LIBC_SRC = $(USR_DIR)/src/malloc.c $(USR_DIR)/src/printf.c $(USR_DIR)/src/string.c $(USR_DIR)/src/stdlib.c
USR_LIBC_OBJ = $(BUILD_DIR)/obj/malloc.o $(BUILD_DIR)/obj/printf.o $(BUILD_DIR)/obj/string.o $(BUILD_DIR)/obj/stdlib.o
USR_LIBC = $(BUILD_DIR)/libc.a

USR_BINS = fat_root/hello.elf fat_root/sh.elf fat_root/calc.elf fat_root/snake.elf

USR_CFLAGS = -target x86_64-pc-none-elf -ffreestanding -fno-stack-protector -fno-stack-check -fno-lto -fno-pic -fno-pie -m64 -march=x86-64 -mno-80387 -mno-mmx -msse -msse2 -mno-red-zone -Wall -Wextra -I$(USR_DIR)/include -Iinclude

$(BUILD_DIR)/obj/%.o: $(USR_DIR)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(USR_CFLAGS) -c $< -o $@

$(USR_LIBC): $(USR_LIBC_OBJ)
	$(AR) rcs $@ $^

fat_root:
	@mkdir -p $@

fat_root/%.elf: $(BUILD_DIR)/obj/%.o $(USR_LIBC) | fat_root
	$(LD) -nostdlib -static -z max-page-size=0x1000 $< $(USR_LIBC) -o $@

# Targets
all: $(BUILD_DIR)/zarqaaos.iso $(USR_BINS)
iso: $(BUILD_DIR)/zarqaaos.iso

# Fast source-contract checks (does not replace a full boot test).
check:
	python3 tools/verify_zarqaa.py
	python3 tools/verify_zpaint.py
	python3 tools/verify_intel_gpu_catalog.py
	python3 tools/verify_intel_gma_sim.py
	python3 tools/verify_ztext.py
	python3 tools/verify_intel_media_decode.py
	python3 tools/verify_apps.py
	python3 tools/verify_windowing.py
	python3 tools/verify_apphost.py
	python3 tools/verify_usb.py
	python3 tools/verify_gen7_shaders.py
	python3 tools/verify_media_storage.py
	python3 tools/verify_dock_drag.py
	python3 tools/verify_gui_policy.py
	python3 tools/verify_paint_live.py
	python3 tools/check_linux_imports.py
	python3 tools/verify_linuxcompat.py
	python3 tools/check_mesa_genxml.py
	python3 tools/verify_sched.py

# Build ISO
$(BUILD_DIR)/zarqaaos.iso: $(BUILD_DIR)/zarqaaos.elf $(USR_BINS)
	@echo "=== Building ISO ==="
	@mkdir -p $(BUILD_DIR)/iso_root/boot
	@mkdir -p $(BUILD_DIR)/iso_root/EFI/BOOT
	@cp $(BUILD_DIR)/zarqaaos.elf $(BUILD_DIR)/iso_root/boot/
	@python3 tools/make_boot_bg.py $(BUILD_DIR)/iso_root/boot/boot_bg.png
	@echo "=== Creating Initrd (Ramdisk) ==="
	@cd fat_root && tar -cf ../$(BUILD_DIR)/initrd.tar *
	@cp $(BUILD_DIR)/initrd.tar $(BUILD_DIR)/iso_root/boot/
	@cp limine.conf $(BUILD_DIR)/iso_root/
	@cp limine/limine-bios.sys limine/limine-bios-cd.bin limine/limine-uefi-cd.bin $(BUILD_DIR)/iso_root/
	@cp limine/BOOTX64.EFI $(BUILD_DIR)/iso_root/EFI/BOOT/
	@cp limine/BOOTIA32.EFI $(BUILD_DIR)/iso_root/EFI/BOOT/
	@xorriso -as mkisofs -b limine-bios-cd.bin \
		-no-emul-boot -boot-load-size 4 -boot-info-table \
		--efi-boot limine-uefi-cd.bin \
		-efi-boot-part --efi-boot-image --protective-msdos-label \
		$(BUILD_DIR)/iso_root -o $(BUILD_DIR)/zarqaaos.iso
	@$(LIMINE_TOOL) bios-install $(BUILD_DIR)/zarqaaos.iso
	@echo "=== ISO created: $(BUILD_DIR)/zarqaaos.iso ==="

# Link Kernel
$(BUILD_DIR)/zarqaaos.elf: $(OBJECTS) $(RUMP_DEPS)
	@echo "=== Linking Kernel ==="
	@mkdir -p $(BUILD_DIR)
	@$(LD) $(LDFLAGS) $(OBJECTS) $(RUMP_LINK) -o $(BUILD_DIR)/zarqaaos.elf

# Compile C
$(OBJ_DIR)/%.o: %.c
	@echo "[CC]  $<"
	@mkdir -p $(dir $@)
	@$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

# Special rule: Compile Duktape with its own isolated flags (no -Wall conflicts)
$(DUK_OBJ): libs/duktape/duktape.c libs/duktape/zarqaa_duk_shim.h
	@echo "[CC]  libs/duktape/duktape.c (freestanding mode)"
	@mkdir -p $(dir $(DUK_OBJ))
	@$(CC) $(DUK_FLAGS) $(DEPFLAGS) -c libs/duktape/duktape.c -o $(DUK_OBJ)

# Special rule: Compile js_engine.c with same isolated flags (no isystem compat)
JS_ENGINE_OBJ = $(OBJ_DIR)/kernel/js/js_engine.o
$(JS_ENGINE_OBJ): kernel/js/js_engine.c libs/duktape/zarqaa_duk_shim.h
	@echo "[CC]  kernel/js/js_engine.c (duktape mode)"
	@mkdir -p $(dir $(JS_ENGINE_OBJ))
	@$(CC) $(DUK_FLAGS) $(DEPFLAGS) -c kernel/js/js_engine.c -o $(JS_ENGINE_OBJ)

# Compile ASM
$(OBJ_DIR)/%.o: %.asm
	@echo "[ASM] $<"
	@mkdir -p $(dir $@)
	@nasm -f elf64 $< -o $@

clean:
	@echo "=== Cleaning build artifacts ==="
	@rm -rf $(BUILD_DIR)
	@echo "=== Clean complete ==="

QEMU ?= qemu-system-x86_64
QEMU_MEMORY ?= 2G
QEMU_CPUS ?= 1
OVMF ?= ovmf/OVMF.fd

# QEMU hardware profiles. Override QEMU_AUDIODEV on Linux (for example: pa or alsa).
QEMU_AUDIODEV ?= dsound
QEMU_NET_DEVICE ?= rtl8139
QEMU_AUDIO_DEVICE ?= -device AC97,audiodev=snd0
QEMU_COMMON_ARGS = -accel tcg,thread=multi -smp $(QEMU_CPUS) -cpu max -m $(QEMU_MEMORY) -M q35 -bios $(OVMF) -device virtio-vga -device qemu-xhci,id=xhci -device usb-mouse,bus=xhci.0 -cdrom $(BUILD_DIR)/zarqaaos.iso -drive file=fat:rw:fat_root,format=raw,media=disk,if=ide,index=0 -no-reboot -no-shutdown -serial stdio -serial tcp:127.0.0.1:4444,server,nowait -netdev user,id=u1 -device $(QEMU_NET_DEVICE),netdev=u1 -audiodev $(QEMU_AUDIODEV),id=snd0 -machine pcspk-audiodev=snd0 $(QEMU_AUDIO_DEVICE)

run: $(BUILD_DIR)/zarqaaos.iso
	@mkdir -p fat_root/www
	@echo "This is a test file to prove the FAT driver works!" > fat_root/test.txt
	@cp -r www/* fat_root/www/
	$(QEMU) $(QEMU_COMMON_ARGS)

# Use the QEMU emulated Intel 82540EM adapter to exercise the E1000 path.
run-e1000: QEMU_NET_DEVICE = e1000
run-e1000: run

# Use QEMU Intel HD Audio + duplex codec instead of the AC'97 profile.
run-hda: QEMU_AUDIO_DEVICE = -device intel-hda -device hda-duplex,audiodev=snd0
run-hda: run

run-e1000-hda: QEMU_NET_DEVICE = e1000
run-e1000-hda: QEMU_AUDIO_DEVICE = -device intel-hda -device hda-duplex,audiodev=snd0
run-e1000-hda: run

-include $(OBJECTS:.o=.d)
