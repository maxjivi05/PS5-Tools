PS5_PAYLOAD_SDK ?=
VERSION         ?= 0.0.0

TARGET  := ps5-ddd-bypass.elf
SOURCES := src/main.c

CFLAGS := -Wall -Wextra -Werror -O2 -DVERSION=\"$(VERSION)\"

.PHONY: all clean

ifneq ($(wildcard $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk),)
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
else ifneq ($(wildcard $(PS5_PAYLOAD_SDK)/make/toolchain.mk),)
include $(PS5_PAYLOAD_SDK)/make/toolchain.mk
endif

all: $(TARGET)

$(TARGET): $(SOURCES)
ifndef CC
	$(error PS5_PAYLOAD_SDK is unset or toolchain not found — set PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk)
endif
	$(CC) $(CFLAGS) -o $@ $^

clean:
	rm -f $(TARGET)
