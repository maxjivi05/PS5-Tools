VERSION := $(shell cat VERSION)
TARGET ?= ps5
BUILD := build/$(TARGET)
DEPS := $(BUILD)/deps
PS5_HOST ?= ps5
PS5_PORT ?= 9021
PYTHON ?= python3

SRC_COMMON := $(wildcard src/*.c src/core/*.c src/cloud/*.c src/features/*.c src/toolbox/*.c) src/ingame/ig_inject.c src/ingame/ig_graph.c src/ingame/ig_words.c \
              src/net/https_common.c src/net/https_curl.c src/net/dnsfb.c src/net/httpd.c src/net/oauth_device.c src/platform/platform_common.c
WEB_FILES := $(shell find web -type f)
LAUNCHER_FILES := $(shell find launcher -type f) $(shell find third_party/ps5-galberik/document/en/ps5/src -type f 2>/dev/null) $(shell find third_party/elnino/src third_party/elnino/index.html third_party/elnino/styles.css third_party/elnino/elfldr.elf -type f 2>/dev/null) $(shell find third_party/ps5-webkit-remote-loader/src third_party/ps5-webkit-remote-loader/offsets third_party/ps5-webkit-remote-loader/shared third_party/ps5-webkit-remote-loader/payloads third_party/ps5-webkit-remote-loader/vendor/wobkot/src -type f 2>/dev/null)
GEN := $(BUILD)/gen/assets.c
DEPS_STAMP := $(DEPS)/lib/libcurl.a

OAUTH_MK := $(firstword $(wildcard oauth.mk $(dir $(shell git rev-parse --path-format=absolute --git-common-dir 2>/dev/null))oauth.mk))
-include $(OAUTH_MK)

DEFS := -DPS5T_VERSION=\"$(VERSION)\"
ifneq ($(GDRIVE_CLIENT_ID),)
DEFS += -DPS5T_GDRIVE_CLIENT_ID=\"$(GDRIVE_CLIENT_ID)\"
endif
ifneq ($(GDRIVE_CLIENT_SECRET),)
DEFS += -DPS5T_GDRIVE_CLIENT_SECRET=\"$(GDRIVE_CLIENT_SECRET)\"
endif
ifneq ($(GDRIVE_WEB_CLIENT_ID),)
DEFS += -DPS5T_GDRIVE_WEB_CLIENT_ID=\"$(GDRIVE_WEB_CLIENT_ID)\"
endif
ifneq ($(GDRIVE_WEB_CLIENT_SECRET),)
DEFS += -DPS5T_GDRIVE_WEB_CLIENT_SECRET=\"$(GDRIVE_WEB_CLIENT_SECRET)\"
endif
ifneq ($(GITHUB_CLIENT_ID),)
DEFS += -DPS5T_GITHUB_CLIENT_ID=\"$(GITHUB_CLIENT_ID)\"
endif

INGAME_STAGE ?=
FG_STAGES := buffers jump copy generate
INGAME_STAGES := stop space pass meet hooks $(FG_STAGES)
INGAME_DEFS = -DPS5T_$(if $(filter $(1),$(FG_STAGES)),FG_STAGE=IG_FG_STAGE_,INGAME_STAGE=IG_STAGE_)$(shell echo $(1) | tr a-z A-Z)
ifneq ($(INGAME_STAGE),)
ifeq ($(filter $(INGAME_STAGE),$(INGAME_STAGES)),)
$(error INGAME_STAGE is one of: $(INGAME_STAGES))
endif
STAGE_DEFS := $(call INGAME_DEFS,$(INGAME_STAGE))
endif

TP_SRC :=
TP_CFLAGS :=
-include toolbox.mk
-include smb.mk

ifeq ($(TARGET),host)
CC := cc
SRC := $(SRC_COMMON) src/platform/platform_host.c src/platform/ingame_host.c
CFLAGS := -O2 -g -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation -pthread -DPS5T_HOST=1
LDLIBS := -pthread
IG_CC := $(CC) -fcf-protection=none
IG_LD := ld -z noexecstack
OUT := $(BUILD)/ps5-tools
else
ifdef PS5_PAYLOAD_SDK
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
else
CC = $(error PS5_PAYLOAD_SDK is undefined, install https://github.com/ps5-payload-dev/sdk or run make TARGET=host)
endif
SRC := $(SRC_COMMON) src/platform/platform_ps5.c src/platform/ingame_ps5.c src/ingame/ig_kernel.c
CFLAGS := -O2 -std=gnu11 -Wall -Wextra -Wno-unused-parameter
LDLIBS := -lSceUserService -lSceSystemService -lSceAppInstUtil -lSceRegMgr
OUT := $(BUILD)/ps5-tools.elf
CRT_DIR := third_party/ps5upload/payload/third_party/sdk-crt
CRT_TABLE := upstream/ps5-payload-sdk/crt/kernel.c
CRT_RTLD := upstream/ps5-payload-sdk/crt/rtld.c
CRT_NAMES := crt syscall klog nid kernel rtld rtld_so rtld_sprx rtld_payload rtld_dlfcn mdbg patch kernel_procio kernel_iommu _start
CRT_OBJ := $(addprefix $(BUILD)/crt/,$(addsuffix .o,$(CRT_NAMES)))
CRT1 := $(BUILD)/crt/crt1.o
LIBC_CALLS := upstream/ps5-payload-sdk/libc/syscalls.c
LIBC_OBJ := $(BUILD)/crt/libc_syscalls.o
CRT_CC := $(PS5_PAYLOAD_SDK)/bin/clang
CRT_LD := $(shell $(PS5_PAYLOAD_SDK)/bin/prospero-llvm-config --bindir 2>/dev/null)/ld.lld
CRT_CFLAGS := -ffreestanding -fno-builtin -nostdlib -fPIC -target x86_64-sie-ps5 -fno-plt -fno-stack-protector \
              -fvisibility-nodllstorageclass=default -Wall -fms-extensions -Wno-microsoft-anon-tag -O1
CRT_LINK := -nostartfiles
IG_CC := $(CRT_CC) -target x86_64-sie-ps5 -fvisibility-nodllstorageclass=hidden
IG_LD := $(CRT_LD)
endif

TAILNET := third_party/ps5upload/tailnet
TN_BUILD := $(abspath $(BUILD)/tailnet)
TN_TARGET := $(if $(filter host,$(TARGET)),host,ps5)
TN_LIBS := $(TN_BUILD)/libtailnet.a $(TN_BUILD)/liblwip.a $(TN_BUILD)/libbearssl.a

CFLAGS += -I$(DEPS)/include -I$(TAILNET)/include $(TP_CFLAGS)
LDLIBS := $(DEPS)/lib/libarchive.a $(DEPS)/lib/liblzma.a $(DEPS)/lib/libz.a $(DEPS)/lib/libcurl.a \
          $(DEPS)/lib/libmbedtls.a $(DEPS)/lib/libmbedx509.a $(DEPS)/lib/libmbedcrypto.a \
          $(DEPS)/lib/libeverest.a $(DEPS)/lib/libp256m.a $(LDLIBS)

OBJ := $(patsubst src/%.c,$(BUILD)/obj/%.o,$(SRC)) $(BUILD)/obj/gen/assets.o $(BUILD)/obj/gen/launcher.o $(BUILD)/obj/gen/cacert.o $(BUILD)/obj/gen/icon0.o $(BUILD)/obj/gen/ingame.o $(BUILD)/obj/gen/ingame_stub.o \
       $(patsubst third_party/%.c,$(BUILD)/obj/tp/%.o,$(TP_SRC))
DIST := dist
HB := $(DIST)/homebrew/PS5-Tools

.PHONY: all host deps test check homebrew dist linux-app send clean upstream-status upstream-update

all: $(OUT)

deps: $(DEPS_STAMP)

$(DEPS_STAMP):
	tools/build_deps.sh $(TARGET) $(DEPS)

$(GEN): $(WEB_FILES) tools/gen_assets.py
	$(PYTHON) tools/gen_assets.py web $@

$(BUILD)/obj/%.o: src/%.c $(wildcard src/*.h src/*/*.h) $(DEPS_STAMP) VERSION $(OAUTH_MK)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEFS) -c -o $@ $<

STAGE_FILES := features/ingame
STAGE_OBJ := $(STAGE_FILES:%=$(BUILD)/obj/%.o)

$(BUILD)/ingame/stage: FORCE
	@mkdir -p $(dir $@)
	@echo "$(INGAME_STAGE)" | cmp -s - $@ || echo "$(INGAME_STAGE)" > $@

$(STAGE_OBJ): $(BUILD)/ingame/stage
$(STAGE_OBJ): DEFS += $(STAGE_DEFS)

$(BUILD)/ps5-tools-%: $(OUT)
	for f in $(STAGE_FILES); do $(CC) $(CFLAGS) $(DEFS) $(call INGAME_DEFS,$*) -c -o $(BUILD)/obj/$$f.$*.o src/$$f.c || exit 1; done
	$(CC) $(CFLAGS) -o $@ $(filter-out $(STAGE_OBJ),$(OBJ)) $(STAGE_FILES:%=$(BUILD)/obj/%.$*.o) $(TN_LIBS) $(LDLIBS)

.PHONY: FORCE ingame-stages
ingame-stages: $(INGAME_STAGES:%=$(BUILD)/ps5-tools-%)

$(BUILD)/obj/tp/%.o: third_party/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -w -c -o $@ $<

$(BUILD)/gen/launcher.c: $(LAUNCHER_FILES) $(wildcard web/i18n/*.json) art/icon0.png src/platform/platform_ps5.c VERSION tools/gen_launcher.py tools/gen_assets.py
	$(PYTHON) tools/gen_launcher.py $(BUILD)/launcher
	$(PYTHON) tools/gen_assets.py $(BUILD)/launcher $@ g_launcher

$(BUILD)/gen/cacert.c: src/net/cacert.pem tools/gen_blob.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/gen_blob.py $< ps5t_cacert $@

$(BUILD)/gen/icon0.c: art/icon0.png tools/gen_blob.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/gen_blob.py $< ps5t_icon0 $@

IG_CFLAGS := -ffreestanding -fno-builtin -nostdlib -fPIC -fno-plt -fvisibility=hidden -fno-stack-protector -fno-jump-tables \
             -fno-asynchronous-unwind-tables -fno-math-errno -O2 -std=gnu11 -Wall -Wextra -I$(BUILD)/gen
IG_OBJ := $(addprefix $(BUILD)/ingame/,ig_module.o ig_clock.o ig_core.o ig_ui.o ig_draw.o ig_pad.o ig_stats.o ig_gpu.o ig_words.o ig_graph.o ig_pace.o ig_fg.o)

$(BUILD)/gen/ig_text.h: tools/gen_ingame_text.py $(wildcard web/i18n/*.json)
	$(PYTHON) tools/gen_ingame_text.py $(BUILD)/gen

$(BUILD)/ingame/%.o: src/ingame/%.c $(wildcard src/ingame/*.h) $(BUILD)/gen/ig_text.h
	@mkdir -p $(dir $@)
	$(IG_CC) $(IG_CFLAGS) -c -o $@ $<

$(BUILD)/ingame/module.bin: $(IG_OBJ) src/ingame/ig_module.ld tools/gen_ingame_image.py
	$(IG_LD) -m elf_x86_64 -pie --no-dynamic-linker -e 0 -T src/ingame/ig_module.ld -o $(BUILD)/ingame/module.elf $(IG_OBJ)
	$(PYTHON) tools/gen_ingame_image.py $(BUILD)/ingame/module.elf $@

$(BUILD)/ingame/ig_stub.o: IG_CFLAGS += -Os -mgeneral-regs-only

$(BUILD)/ingame/stub.bin: $(BUILD)/ingame/ig_stub.o src/ingame/ig_stub.ld tools/gen_ingame_image.py
	$(IG_LD) -m elf_x86_64 -pie --no-dynamic-linker -e 0 -T src/ingame/ig_stub.ld -o $(BUILD)/ingame/stub.elf $<
	$(PYTHON) tools/gen_ingame_image.py $(BUILD)/ingame/stub.elf $@ stub

$(BUILD)/gen/ingame.c: $(BUILD)/ingame/module.bin tools/gen_blob.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/gen_blob.py $< ps5t_ingame $@

$(BUILD)/gen/ingame_stub.c: $(BUILD)/ingame/stub.bin tools/gen_blob.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/gen_blob.py $< ps5t_ingame_stub $@

$(BUILD)/obj/gen/%.o: $(BUILD)/gen/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

$(OUT): $(OBJ) $(TN_LIBS) $(CRT1) $(LIBC_OBJ) Makefile
	$(CC) $(CFLAGS) $(CRT_LINK) -o $@ $(LIBC_OBJ) $(OBJ) $(CRT1) $(TN_LIBS) $(LDLIBS)

ifdef CRT1
$(CRT1): $(CRT_OBJ)
	$(CRT_LD) -m elf_x86_64 -r -o $@ $^

$(BUILD)/gen/crt/kernel.c: $(CRT_DIR)/kernel.c $(CRT_TABLE) tools/gen_crt_kernel.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/gen_crt_kernel.py $(CRT_DIR)/kernel.c $(CRT_TABLE) $@

$(CRT_TABLE) $(CRT_RTLD) $(LIBC_CALLS):
	$(error Run git submodule update --init upstream/ps5-payload-sdk)

$(BUILD)/crt/kernel.o: $(BUILD)/gen/crt/kernel.c $(wildcard $(CRT_DIR)/*.h)
	@mkdir -p $(dir $@)
	$(CRT_CC) -c $(CRT_CFLAGS) -I$(CRT_DIR) -o $@ $<

$(BUILD)/gen/crt/libc_syscalls.c: $(LIBC_CALLS) tools/gen_libc_syscalls.py
	@mkdir -p $(dir $@)
	$(PYTHON) tools/gen_libc_syscalls.py $(LIBC_CALLS) $@

$(LIBC_OBJ): $(BUILD)/gen/crt/libc_syscalls.c
	@mkdir -p $(dir $@)
	$(CRT_CC) -c -w -target x86_64-sie-ps5 -fPIC -fno-plt -fno-stack-protector -fvisibility-nodllstorageclass=default -O1 -ffunction-sections -o $@ $<

$(BUILD)/crt/rtld.o: $(CRT_RTLD) $(wildcard $(dir $(CRT_RTLD))*.h)
	@mkdir -p $(dir $@)
	$(CRT_CC) -c $(CRT_CFLAGS) -o $@ $<

$(BUILD)/crt/%.o: $(CRT_DIR)/%.c $(wildcard $(CRT_DIR)/*.h)
	@mkdir -p $(dir $@)
	$(CRT_CC) -c $(CRT_CFLAGS) -o $@ $<

$(BUILD)/crt/%.o: $(CRT_DIR)/%.S
	@mkdir -p $(dir $@)
	$(CRT_CC) -c $(CRT_CFLAGS) -masm=intel -o $@ $<
endif

$(TN_LIBS): tailnet-libs

.PHONY: tailnet-libs rptool
tailnet-libs:
	$(MAKE) -C $(TAILNET) TARGET=$(TN_TARGET) BUILD=$(TN_BUILD) WITH_MONO=1 lib

host:
	$(MAKE) TARGET=host

RP_SRC := $(wildcard src/rp/*.c)

rptool: $(RP_SRC) $(wildcard src/rp/*.h)
	$(MAKE) TARGET=host
	$(CC) -O2 -std=gnu11 -Wall -Wextra -pthread -Ibuild/host/deps/include -o build/host/rptool $(filter-out src/rp/rptool.c,$(RP_SRC)) src/rp/rptool.c build/host/deps/lib/libmbedcrypto.a

test:
	$(MAKE) TARGET=host all ingame-stages
	$(MAKE) -C tests
	$(MAKE) TARGET=host rptool
	$(PYTHON) tests/e2e.py build/host/ps5-tools
	$(PYTHON) tests/e2e_toolbox.py build/host/ps5-tools
	$(PYTHON) tests/e2e_tools.py build/host/ps5-tools
	$(PYTHON) tests/e2e_games.py build/host/ps5-tools
	$(PYTHON) tests/e2e_pkg.py build/host/ps5-tools
	$(PYTHON) tests/e2e_moves.py build/host/ps5-tools
	$(PYTHON) tests/e2e_notices.py build/host/ps5-tools
	$(PYTHON) tests/e2e_framegen.py build/host/ps5-tools
	$(PYTHON) tests/e2e_lossless.py build/host/ps5-tools
	$(PYTHON) tests/e2e_net.py build/host/ps5-tools
	$(PYTHON) tests/e2e_safety.py build/host/ps5-tools
	$(PYTHON) tests/e2e_dests.py build/host/ps5-tools
	$(PYTHON) tests/e2e_backup_health.py build/host/ps5-tools
	$(PYTHON) tests/e2e_space.py build/host/ps5-tools
	$(PYTHON) tests/e2e_launcher.py build/host/ps5-tools
	$(PYTHON) tests/e2e_services.py build/host/ps5-tools
	$(PYTHON) tests/e2e_changes.py build/host/ps5-tools
	$(PYTHON) tests/e2e_guard.py build/host/ps5-tools
	$(PYTHON) tests/e2e_setup.py build/host/ps5-tools
	$(PYTHON) tests/e2e_ingame.py build/host/ps5-tools
	$(PYTHON) tests/e2e_stability.py build/host/ps5-tools
	$(PYTHON) tests/e2e_discfix.py
	$(PYTHON) tests/kernel_lock_test.py
	$(PYTHON) tests/crt_kernel_test.py
	$(PYTHON) tests/libc_syscalls_test.py
	node tests/ui_time_test.js
	$(PYTHON) tests/release_notes_test.py
	$(PYTHON) tests/signin_check_test.py
	$(PYTHON) tests/scam_replies_test.py

upstream-status:
	python3 tools/upstream.py status

upstream-update:
	python3 tools/upstream.py update $(NAME)

check:
	$(PYTHON) tools/check_i18n.py
	$(PYTHON) tools/check_no_comments.py
	$(PYTHON) tools/gen_ingame_text.py --check
	for f in web/js/*.js web/js/views/*.js homebrew/*.js; do node --check $$f || exit 1; done

homebrew: $(OUT)
	@mkdir -p $(HB)/sce_sys
	cp $(OUT) $(HB)/eboot.elf
	cp art/icon0.png $(HB)/sce_sys/icon0.png
	cp homebrew/homebrew.js $(HB)/homebrew.js
	@$(PYTHON) tools/check_signin.py --warn $(HB)/eboot.elf

dist: homebrew
	@test -z "$(INGAME_STAGE)" || { echo "INGAME_STAGE is for tests, not for a release"; exit 1; }
	cp $(OUT) $(DIST)/ps5-tools.elf
	cd $(DIST)/homebrew && zip -qr ../PS5-Tools-homebrew-$(VERSION).zip PS5-Tools
	cd $(DIST) && sha256sum ps5-tools.elf PS5-Tools-homebrew-$(VERSION).zip > SHA256SUMS

linux-app: homebrew
	tools/build_appimage.sh

send: $(OUT)
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $(OUT)

clean:
	rm -rf build dist
	$(MAKE) -C tests clean
