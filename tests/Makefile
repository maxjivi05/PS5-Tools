CC := cc
CFLAGS := -O1 -g -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Wno-format-truncation -fsanitize=address,undefined -pthread
COMMA := ,
CORE := ../src/core/util.c ../src/core/json.c ../src/core/sha256.c ../src/core/tar.c ../src/core/fspolicy.c ../src/core/vfs.c ../src/net/https_common.c ../src/net/dnsfb.c ../src/core/logscrub.c ../src/features/bootlog.c ../src/features/kraken.c ../src/features/smp_ini.c ../src/features/setup_rules.c ../src/features/source_link.c

RP := ../src/rp/rp_regist.c ../src/rp/rp_ddp.c ../src/rp/rp_net.c ../src/rp/rp_keys.c ../src/rp/rp_json.c ../src/rp/rp_crypt.c ../src/rp/rp_feedback.c ../src/rp/rp_proto.c ../src/rp/rp_session.c
DEPS := ../build/host/deps

LSFG := ../build/host/lsfg

.PHONY: all clean lsfg

all: test_core test_rp test_rp_av test_ingame test_ingame_load test_ingame_kernel test_gamefix lsfg
	cd .. && tests/test_core
	cd .. && tests/test_rp
	cd .. && tests/test_rp_av
	cd .. && tests/test_ingame
	cd .. && tests/test_ingame_load
	cd .. && tests/test_ingame_kernel
	cd .. && tests/test_gamefix
	$(LSFG)/test_lsfg

INGAME := $(addprefix ../src/ingame/,ig_core.c ig_ui.c ig_draw.c ig_pad.c ig_stats.c ig_gpu.c ig_words.c ig_graph.c ig_pace.c ig_fg.c)

test_ingame_load: test_ingame_load.c ../src/ingame/ig_inject.c $(wildcard ../src/ingame/*.h) ../build/host/gen/ingame.c ../build/host/gen/ingame_stub.c
	$(CC) $(subst address$(COMMA),,$(CFLAGS)) -o $@ $(filter %.c,$^)

test_ingame_kernel: test_ingame_kernel.c ../src/ingame/ig_kernel.c $(wildcard ../src/ingame/*.h)
	$(CC) $(CFLAGS) -o $@ $(filter %.c,$^)

test_gamefix: test_gamefix.c ../src/features/gamefix.c $(wildcard ../src/ingame/*.h) ../src/features/gamefix.h
	$(CC) $(CFLAGS) -o $@ $(filter %.c,$^)

test_ingame: test_ingame.c $(INGAME) $(wildcard ../src/ingame/*.h)
	$(CC) $(CFLAGS) -fno-math-errno -DIG_SHADER_WINDOW=0x2000u -I../build/host/gen -o $@ $(filter %.c,$^)

ingame_preview: ingame_preview.c $(INGAME) $(wildcard ../src/ingame/*.h)
	$(CC) $(CFLAGS) -fno-math-errno -I../build/host/gen -o $@ $(filter-out $(addprefix ../src/ingame/,ig_core.c ig_gpu.c ig_words.c ig_graph.c ig_pace.c ig_fg.c),$(filter %.c,$^))

lsfg:
	cmake -S ../tools/lsfg -B $(LSFG) -DCMAKE_BUILD_TYPE=Release -DLSFG_SANITIZE=ON
	cmake --build $(LSFG) -j --target test_lsfg

test_rp_av: test_rp_av.c ../src/rp/rp_fec.c ../src/rp/rp_av.c
	$(CC) $(CFLAGS) -o $@ $^

test_rp: test_rp.c $(RP)
	$(CC) $(CFLAGS) -I$(DEPS)/include -o $@ $^ $(DEPS)/lib/libmbedcrypto.a

test_core: test_core.c $(CORE)
	$(CC) $(CFLAGS) -o $@ $^

clean:
	rm -f test_core test_rp test_rp_av test_ingame test_ingame_load test_ingame_kernel test_gamefix ingame_preview

include ../toolbox.mk

CLOUD_NET_DIR := ../build/cloud_net
CLOUD_NET_WOLF := -DWOLFSSL_USER_SETTINGS -isystem ../src/toolbox -isystem ../third_party/wolfssl -isystem ../third_party/wolfssh
CLOUD_NET_TP := $(patsubst third_party/%.c,$(CLOUD_NET_DIR)/tp/%.o,$(TP_SRC))

.PHONY: cloud_net

cloud_net:
	cd .. && tests/cloud_net.sh

$(CLOUD_NET_DIR)/tp/%.o: ../third_party/%.c ../src/toolbox/user_settings.h
	@mkdir -p $(dir $@)
	$(CC) -O2 -std=gnu11 -w -pthread $(CLOUD_NET_WOLF) -c -o $@ $<

$(CLOUD_NET_DIR)/test_cloud_net: test_cloud_net.c ../src/cloud/ftp.c ../src/cloud/sftp.c ../src/cloud/netio.c ../src/core/util.c ../src/core/sha256.c ../src/net/dnsfb.c $(CLOUD_NET_TP)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CLOUD_NET_WOLF) -o $@ $(filter %.c,$^) $(CLOUD_NET_TP)
