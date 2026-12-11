SMB2_DIR := third_party/libsmb2
SMB2_NAMES := aes aes128ccm alloc asn1-ber compat dcerpc dcerpc-lsa dcerpc-srvsvc errors init hmac hmac-md5 krb5-wrapper \
              libsmb2 md4c md5 ntlmssp pdu sha1 sha224-256 sha384-512 smb2-cmd-close smb2-cmd-create smb2-cmd-echo \
              smb2-cmd-error smb2-cmd-flush smb2-cmd-ioctl smb2-cmd-lock smb2-cmd-logoff smb2-cmd-negotiate \
              smb2-cmd-notify-change smb2-cmd-oplock-break smb2-cmd-query-directory smb2-cmd-query-info smb2-cmd-read \
              smb2-cmd-session-setup smb2-cmd-set-info smb2-cmd-tree-connect smb2-cmd-tree-disconnect smb2-cmd-write \
              smb2-data-file-info smb2-data-filesystem-info smb2-data-reparse-point smb2-data-security-descriptor \
              smb2-share-enum smb3-seal smb2-signing socket spnego-wrapper sync timestamps unicode usha
SMB2_SRC := $(addprefix $(SMB2_DIR)/lib/,$(addsuffix .c,$(SMB2_NAMES)))
TP_SRC += $(SMB2_SRC)
TP_CFLAGS += -isystem $(SMB2_DIR)/include

SMB2_OBJ = $(patsubst third_party/%.c,$(BUILD)/obj/tp/%.o,$(SMB2_SRC))
SMB2_DEFS := -DSTDC_HEADERS -DHAVE_STDINT_H -DHAVE_STDLIB_H -DHAVE_STRING_H -DHAVE_TIME_H -DHAVE_SYS_TIME_H -DHAVE_UNISTD_H \
             -DHAVE_SYS_TYPES_H -DHAVE_SYS_STAT_H -DHAVE_SYS_SOCKET_H -DHAVE_POLL_H -DHAVE_SYS_UIO_H -DHAVE_FCNTL_H \
             -DHAVE_ERRNO_H -DHAVE_STDIO_H -DHAVE_NETINET_IN_H -DHAVE_ARPA_INET_H -DHAVE_SYS_IOCTL_H -DHAVE_STRINGS_H \
             -DHAVE_NETINET_TCP_H -DHAVE_NETDB_H -DHAVE_LINGER -D_U_="__attribute__((unused))" -DHAVE_ADDRINFO -DHAVE_SOCKADDR_STORAGE \
             -I$(SMB2_DIR)/include -I$(SMB2_DIR)/include/smb2 -I$(SMB2_DIR)/lib
ifneq ($(TARGET),host)
SMB2_DEFS += -DHAVE_SOCK_SIN_LEN -DHAVE_SOCKADDR_LEN
endif

$(SMB2_OBJ): CFLAGS += $(SMB2_DEFS)
$(SMB2_OBJ): smb.mk
