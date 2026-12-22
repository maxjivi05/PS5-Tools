CC := cc
CFLAGS := -O1 -g -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Wno-format-truncation -fsanitize=address,undefined -pthread
CORE := ../src/core/util.c ../src/core/json.c ../src/core/sha256.c ../src/core/tar.c ../src/core/fspolicy.c ../src/core/vfs.c ../src/net/https_common.c ../src/net/dnsfb.c

RP := ../src/rp/rp_regist.c ../src/rp/rp_ddp.c ../src/rp/rp_net.c ../src/rp/rp_keys.c ../src/rp/rp_json.c ../src/rp/rp_crypt.c ../src/rp/rp_feedback.c ../src/rp/rp_proto.c
DEPS := ../build/host/deps

.PHONY: all clean

all: test_core test_rp test_rp_av test_ingame test_ingame_trace
	cd .. && tests/test_core
	cd .. && tests/test_rp
	cd .. && tests/test_rp_av
	cd .. && tests/test_ingame
	cd .. && tests/test_ingame_trace

INGAME := $(addprefix ../src/ingame/,ig_core.c ig_ui.c ig_draw.c ig_pad.c ig_stats.c ig_gpu.c ig_words.c ig_graph.c ig_pace.c ig_fg.c)

test_ingame_trace: test_ingame_trace.c ../src/ingame/ig_trace.c ../src/ingame/ig_trace.h
	$(CC) $(CFLAGS) -o $@ $(filter %.c,$^)

test_ingame: test_ingame.c ../src/ingame/ig_inject.c $(INGAME) $(wildcard ../src/ingame/*.h)
	$(CC) $(CFLAGS) -fno-math-errno -DIG_SHADER_WINDOW=0x2000u -I../build/host/gen -o $@ $(filter %.c,$^)

ingame_preview: ingame_preview.c $(INGAME) $(wildcard ../src/ingame/*.h)
	$(CC) $(CFLAGS) -fno-math-errno -I../build/host/gen -o $@ $(filter-out $(addprefix ../src/ingame/,ig_core.c ig_gpu.c ig_words.c ig_graph.c ig_pace.c ig_fg.c),$(filter %.c,$^))

test_rp_av: test_rp_av.c ../src/rp/rp_fec.c ../src/rp/rp_av.c
	$(CC) $(CFLAGS) -o $@ $^

test_rp: test_rp.c $(RP)
	$(CC) $(CFLAGS) -I$(DEPS)/include -o $@ $^ $(DEPS)/lib/libmbedcrypto.a

test_core: test_core.c $(CORE)
	$(CC) $(CFLAGS) -o $@ $^

clean:
	rm -f test_core test_rp test_rp_av test_ingame test_ingame_trace ingame_preview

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
