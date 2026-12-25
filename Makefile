# Compiler and toolchain definitions
CC        := ntoarmv7-gcc
LD        := ntoarm-ld
OBJCOPY   := ntoarm-objcopy
STRIP     := ntoarm-strip
ZIP       := zip
PYTHON    := python3

# Directory structure
SRC_DIR   := src
PKG_DIR   := pkg/init
ZIP_NAME  := volte.zip
VERSION   := $(shell sed -n 's/^Package-Version: *//p' pkg/MANIFEST)

# Output targets
TARGET_BIN := $(PKG_DIR)/ims_manager
TARGET_SO  := $(PKG_DIR)/devnp-volte-swcrypto.so

# Source files
SRCS_BIN  := ims_manager.c daemon_stats.c system_state.c carrier_apply.c ims_control.c ims_routes.c \
             ims_reconnect.c voice_flag.c pps_monitor.c self_test.c ims_patch.c \
             ims_carrier_config.c carrier_lookup.c carrier_profile.c \
             ims_carrier_db.c carrier_rows.c carrier_apns.c carrier_fetch.c \
             sys_utils.c log_utils.c file_utils.c proc_utils.c berry_monitor.c \
             volte_settings.c volte_settings_parse.c zip_writer.c
SRCS_BIN  := $(addprefix $(SRC_DIR)/, $(SRCS_BIN))
SRCS_SO   := $(SRC_DIR)/devnp-volte-swcrypto.c

# Object and Dependency files
OBJS_BIN  := $(SRCS_BIN:.c=.o)
OBJS_SO   := $(SRCS_SO:.c=.o)
DEPS      := $(OBJS_BIN:.o=.d) $(OBJS_SO:.o=.d)

# Generated clean-room Thumb-2 SMS ACK shim blob
SHIM_OBJ   := $(SRC_DIR)/sms_ack_shim.o
SHIM_ELF   := $(SRC_DIR)/sms_ack_shim.elf
SHIM_BIN   := $(SRC_DIR)/sms_ack_shim.bin
SHIM_HDR   := $(SRC_DIR)/sms_ack_shim_blob.h
SHIM_FLAGS := -std=gnu99 -mthumb -Os -fno-pic -fno-stack-protector -nostdlib \
              -fno-builtin -ffreestanding -fno-unwind-tables \
              -fno-asynchronous-unwind-tables -Wall -Wextra -Werror

# Base CFlags and LDFLags
CFLAGS    := -std=gnu99 -I$(SRC_DIR) -MMD -MP
LDFLAGS   := -lxml2 -lcurl -lpps -lslog2 -lsocket -lz

# Build mode toggle: DEBUG=1 vs Release (default)
ifeq ($(DEBUG), 1)
    CFLAGS += -g -O0 -DDEBUG
    STRIP_CMD = @echo "[*] Debug mode enabled: Skipping strip for $@"
else
    CFLAGS += -O2 -DNDEBUG -fomit-frame-pointer
    STRIP_CMD = @echo "[*] Stripping $@..."; $(STRIP) $@
endif

.PHONY: all clean package help debug test sms-shim

all: package

# Host-side unit tests for the portable helpers (native compiler + libxml2)
HOST_CC     ?= cc
HOST_XML2   ?= $(shell xml2-config --cflags --libs 2>/dev/null || echo -I/usr/include/libxml2 -lxml2)
TEST_BIN    := tests/test_carrier_config

# Helper target to invoke build with DEBUG=1
debug:
	@$(MAKE) DEBUG=1

# Ensure output directory exists
$(PKG_DIR):
	@mkdir -p $@

# Rebuild checked-in clean-room Thumb-2 shim header from C source
sms-shim: $(SHIM_HDR)

$(SHIM_OBJ): $(SRC_DIR)/sms_ack_shim.c $(SRC_DIR)/sms_ack_core.h
	@echo "[*] Compiling $< (freestanding Thumb-2)..."
	$(CC) $(SHIM_FLAGS) -c $< -o $@

$(SHIM_ELF): $(SHIM_OBJ) $(SRC_DIR)/sms_ack_shim.ld
	@echo "[*] Linking $@..."
	$(LD) -T $(SRC_DIR)/sms_ack_shim.ld -nostdlib $< -o $@

$(SHIM_BIN): $(SHIM_ELF)
	@echo "[*] Extracting raw shim binary $@..."
	$(OBJCOPY) -O binary $< $@

$(SHIM_HDR): $(SHIM_BIN)
	@echo "[*] Generating $@..."
	$(PYTHON) -c 'import sys; d=open(sys.argv[1],"rb").read(); \
f=open(sys.argv[2],"w"); \
f.write("/* SPDX-License-Identifier: MIT */\n"); \
f.write("/* Generated from src/sms_ack_shim.c - do not edit */\n"); \
f.write("#ifndef SMS_ACK_SHIM_BLOB_H\n#define SMS_ACK_SHIM_BLOB_H\n"); \
f.write("#define SMS_ACK_SHIM_BLOB_LEN %dU\n" % len(d)); \
f.write("static const unsigned char g_sms_ack_shim_blob[] = {\n"); \
[f.write("    " + ", ".join("0x%02x" % b for b in d[i:i+12]) + ",\n") for i in range(0, len(d), 12)]; \
f.write("};\n#endif\n"); f.close()' $< $@

$(SRC_DIR)/ims_patch.o: $(SHIM_HDR)

# Compile C source files into Object files and generate .d dependency files
%.o: %.c
	@echo "[*] Compiling $<..."
	$(CC) $(CFLAGS) -c $< -o $@

# Compile shared library object file with -fPIC
$(SRC_DIR)/devnp-volte-swcrypto.o: $(SRCS_SO)
	@echo "[*] Compiling $< (PIC)..."
	$(CC) $(CFLAGS) -fPIC -c $< -o $@

# Link and conditionally strip main executable
$(TARGET_BIN): $(OBJS_BIN) | $(PKG_DIR)
	@echo "[*] Linking $@..."
	$(CC) $^ -o $@ $(LDFLAGS)
	$(STRIP_CMD)

# Link and conditionally strip shared library
$(TARGET_SO): $(OBJS_SO) | $(PKG_DIR)
	@echo "[*] Linking shared library $@..."
	$(CC) -shared $^ -o $@
	$(STRIP_CMD)

# Include generated dependency files (.d)
-include $(DEPS)

# Pack everything inside pkg/ directory into archive
# The second copy is what an update installs while the old daemon is running; start.sh moves it in.
package: $(TARGET_BIN) $(TARGET_SO)
	cp $(TARGET_BIN) $(TARGET_BIN).new
	cp volte-debug.sh pkg/data/volte-debug.sh
	@# The installer prints each trusted path, so an empty init/version-<Package-Version> listed in
	@# init/trusted puts the version on the install screen. start.sh deletes older ones.
	rm -f $(PKG_DIR)/version-*
	touch $(PKG_DIR)/version-$(VERSION)
	grep -v '^version-' $(PKG_DIR)/trusted > $(PKG_DIR)/trusted.tmp
	echo version-$(VERSION) >> $(PKG_DIR)/trusted.tmp
	mv $(PKG_DIR)/trusted.tmp $(PKG_DIR)/trusted
	@echo "[*] Creating archive $(ZIP_NAME)..."
	@# zip -r only adds to an existing archive: start fresh so removed files do not linger.
	@rm -f $(ZIP_NAME)
	@cd pkg && $(ZIP) -r -q ../$(ZIP_NAME) ./*
	@echo "[+] All done! Package created: $(ZIP_NAME)"

# Runs on the build host, not the phone: the carrier code has no QNX dependencies
test:
	@mkdir -p build
	cc -std=gnu99 -Isrc $$(xml2-config --cflags) tests/test_carrier_config.c \
		src/ims_carrier_config.c src/carrier_lookup.c \
		$$(xml2-config --libs) -o build/test_carrier_config
	./build/test_carrier_config
	cc -std=gnu99 -Isrc $$(xml2-config --cflags) tests/test_carrier.c \
		src/ims_carrier_config.c src/carrier_lookup.c src/carrier_profile.c \
		src/ims_carrier_db.c src/carrier_rows.c src/carrier_apns.c src/carrier_fetch.c \
		$$(xml2-config --libs) -lcurl -o build/test_carrier
	./build/test_carrier
	cc -std=gnu99 -Isrc -Itests/qnx tests/test_carrier_reload.c -o build/test_carrier_reload
	./build/test_carrier_reload
	cc -std=gnu99 -Isrc tests/test_radio_reset.c -o build/test_radio_reset
	./build/test_radio_reset
	cc -std=gnu99 -Isrc tests/test_stop_sender.c -o build/test_stop_sender
	./build/test_stop_sender
	cc -std=gnu99 -Isrc tests/test_routes.c -o build/test_routes
	./build/test_routes
	cc -std=gnu99 -Isrc tests/test_stop_signal.c -lpthread -o build/test_stop_signal
	./build/test_stop_signal
	cc -std=gnu99 -Isrc -Itests/qnx tests/test_ims_patch.c -o build/test_ims_patch
	./build/test_ims_patch
	cc -std=gnu99 -DIMS_PATCH_HOST_TEST -Isrc -Itests/qnx tests/test_sms_ack.c -o build/test_sms_ack
	./build/test_sms_ack
	cc -std=gnu99 -Isrc -Itests/qnx tests/test_sim_carrier.c -o build/test_sim_carrier
	./build/test_sim_carrier
	cc -std=gnu99 -Isrc tests/test_volte_settings.c src/volte_settings_parse.c src/zip_writer.c -o build/test_volte_settings
	./build/test_volte_settings
	sh tests/test_start.sh

# Clean object files, dependency files, binaries, and archive
clean:
	@echo "[*] Cleaning build artifacts..."
	rm -f $(OBJS_BIN) $(OBJS_SO) $(DEPS) $(TARGET_BIN) $(TARGET_SO) $(ZIP_NAME) $(TEST_BIN) \
	      $(SHIM_OBJ) $(SHIM_ELF) $(SHIM_BIN)

help:
	@echo "Usage:"
	@echo "  make               - Build release binaries into pkg/init/ and create $(ZIP_NAME)"
	@echo "  make DEBUG=1       - Build debug binaries (-g -O0, no strip)"
	@echo "  make debug         - Alias for 'make DEBUG=1'"
	@echo "  make -j4           - Parallel build using 4 core workers"
	@echo "  make clean         - Remove object files, generated dependencies, and archive"
	@echo "  make test          - Build and run host-side unit tests (native cc + libxml2)"
