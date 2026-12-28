# Needs an arm64 Linux compiler; the result is static, so it runs in ChromeOS.
CC ?= gcc
vm-reserve-memory: vm-reserve-memory.c
	$(CC) -O2 -Wall -static -o $@ $<
