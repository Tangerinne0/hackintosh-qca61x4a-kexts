# Makefile for QCABluetoothFirmware.kext & QCABluetoothInjector.kext
# Target: Qualcomm Atheros QCA61x4A / Rome USB Bluetooth (04CA:301F) on macOS Sonoma 14 / Sequoia 15+

KEXT_NAME       := QCABluetoothFirmware
INJECTOR_NAME   := QCABluetoothInjector

SRC_DIR         := QCABluetoothFirmware
INJ_DIR         := QCABluetoothInjector
BUILD_DIR       := build
SDK_DIR         := MacKernelSDK
SDK_REPO        := https://github.com/acidanthera/MacKernelSDK.git

SYS_SDK          = $(shell xcrun --show-sdk-path)
ARCH_FLAG       := -arch x86_64
MIN_MACOS       := -mmacosx-version-min=11.0

CXX             := xcrun clang++
CC              := xcrun clang
LD              := xcrun clang++

KFLAGS           = \
	$(ARCH_FLAG) $(MIN_MACOS) \
	-mkernel \
	-fno-stack-check -fno-stack-protector -fno-builtin -fno-common \
	-Wall -Wextra -Wno-unused-parameter -Wno-deprecated-declarations -Wno-nullability-completeness \
	-DKERNEL -DKERNEL_PRIVATE -DDRIVER_PRIVATE -DAPPLE -DNeXT -DMANUAL_KMOD_INFO \
	-isysroot $(SYS_SDK) \
	-I$(SRC_DIR) \
	-I$(SDK_DIR)/Headers \
	-I$(SYS_SDK)/System/Library/Frameworks/Kernel.framework/Headers

CXXFLAGS_BASE    = $(KFLAGS) -fapple-kext -fno-exceptions -fno-rtti -std=c++17
CFLAGS_BASE      = $(KFLAGS) -std=c11

LDFLAGS_KEXT     = \
	$(ARCH_FLAG) $(MIN_MACOS) \
	-static -nostdlib -Xlinker -kext -Xlinker -export_dynamic \
	$(SDK_DIR)/Library/x86_64/libkmod.a \
	$(SDK_DIR)/Library/universal/libkmodc++.a \
	-F$(SYS_SDK)/System/Library/Frameworks

CPP_SOURCES     := \
	$(SRC_DIR)/QCAFirmwareStore.cpp \
	$(SRC_DIR)/QCARomeUSBController.cpp \
	$(SRC_DIR)/QCABluetoothFirmware.cpp

C_SOURCES       := \
	$(SRC_DIR)/kmod_info.c

.PHONY: all kext release debug injector sdk firmware xcode clean

all: kext

sdk:
	@if [ ! -f "$(SDK_DIR)/Library/x86_64/libkmod.a" ]; then \
		echo "==> Cloning Acidanthera MacKernelSDK..."; \
		rm -rf "$(SDK_DIR)"; \
		git clone --depth 1 "$(SDK_REPO)" "$(SDK_DIR)"; \
	fi

firmware:
	@echo "==> Preparing & embedding QCA Rome USB Bluetooth firmware..."
	python3 scripts/embed_qca_firmware.py --fetch

kext: release debug injector

release: sdk firmware
	@$(MAKE) _build_variant VARIANT=Release OPT_FLAGS="-O2"

debug: sdk firmware
	@$(MAKE) _build_variant VARIANT=Debug OPT_FLAGS="-O0 -g -DDEBUG"

_build_variant:
	@echo "==> Compiling $(KEXT_NAME).kext ($(VARIANT))..."
	@mkdir -p "$(BUILD_DIR)/$(VARIANT)/obj"
	@mkdir -p "$(BUILD_DIR)/$(VARIANT)/$(KEXT_NAME).kext/Contents/MacOS"
	@for src in $(CPP_SOURCES); do \
		obj="$(BUILD_DIR)/$(VARIANT)/obj/$$(basename "$$src" .cpp).o"; \
		echo "  [CXX] $$src"; \
		$(CXX) $(CXXFLAGS_BASE) $(OPT_FLAGS) -c "$$src" -o "$$obj"; \
	done
	@for src in $(C_SOURCES); do \
		obj="$(BUILD_DIR)/$(VARIANT)/obj/$$(basename "$$src" .c).o"; \
		echo "  [CC]  $$src"; \
		$(CC) $(CFLAGS_BASE) $(OPT_FLAGS) -c "$$src" -o "$$obj"; \
	done
	@echo "  [LD]  $(KEXT_NAME) ($(VARIANT))"
	@$(LD) $(LDFLAGS_KEXT) \
		-o "$(BUILD_DIR)/$(VARIANT)/$(KEXT_NAME).kext/Contents/MacOS/$(KEXT_NAME)" \
		"$(BUILD_DIR)/$(VARIANT)/obj/"*.o
	@cp "$(SRC_DIR)/Info.plist" "$(BUILD_DIR)/$(VARIANT)/$(KEXT_NAME).kext/Contents/Info.plist"
	@plutil -lint "$(BUILD_DIR)/$(VARIANT)/$(KEXT_NAME).kext/Contents/Info.plist"
	@file "$(BUILD_DIR)/$(VARIANT)/$(KEXT_NAME).kext/Contents/MacOS/$(KEXT_NAME)"
	@echo "==> Built $(BUILD_DIR)/$(VARIANT)/$(KEXT_NAME).kext"

injector:
	@echo "==> Packaging legacy $(INJECTOR_NAME).kext (Big Sur and older only)..."
	@mkdir -p "$(BUILD_DIR)/Release/$(INJECTOR_NAME).kext/Contents"
	@cp "$(INJ_DIR)/Info.plist" "$(BUILD_DIR)/Release/$(INJECTOR_NAME).kext/Contents/Info.plist"
	@plutil -lint "$(BUILD_DIR)/Release/$(INJECTOR_NAME).kext/Contents/Info.plist"

clean:
	rm -rf "$(BUILD_DIR)"
