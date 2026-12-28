# Builds cros-tpm. OpenSSL 3 is linked statically; swtpm is only needed at run time.
OPENSSL ?= $(shell brew --prefix openssl@3)
CFLAGS ?= -O2 -g -Wall -Wextra -Wno-unused-parameter
CPPFLAGS += -I. -Ipinweaver -I$(OPENSSL)/include -DOPENSSL_SUPPRESS_DEPRECATED -D_GNU_SOURCE
SRC = cros-tpm.c pw-host.c pinweaver/pinweaver.c
cros-tpm: $(SRC) cros-tpm.h $(wildcard pinweaver/*.h)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $(SRC) $(OPENSSL)/lib/libcrypto.a
test: cros-tpm
	./test-cros-tpm.py
clean:
	rm -rf cros-tpm cros-tpm.dSYM
.PHONY: test clean
