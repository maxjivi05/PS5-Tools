.DEFAULT_GOAL := all

WOLFSSL_DIR := third_party/wolfssl
WOLFSSH_DIR := third_party/wolfssh

TP_SRC += $(addprefix $(WOLFSSL_DIR)/wolfcrypt/src/,aes.c sha256.c sha512.c hmac.c hash.c random.c \
          curve25519.c ed25519.c fe_operations.c ge_operations.c asn.c coding.c memory.c wc_port.c \
          error.c logging.c wolfmath.c kdf.c sp_int.c)
TP_SRC += $(addprefix $(WOLFSSH_DIR)/src/,ssh.c internal.c io.c log.c port.c keygen.c ossh.c)

TP_CFLAGS += -DWOLFSSL_USER_SETTINGS -isystem src/toolbox -isystem $(WOLFSSL_DIR) -isystem $(WOLFSSH_DIR)

$(patsubst third_party/%.c,$(BUILD)/obj/tp/%.o,$(TP_SRC)): src/toolbox/user_settings.h toolbox.mk
