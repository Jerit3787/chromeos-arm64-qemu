# Needs an arm64 Linux compiler; the result is static, so it runs in ChromeOS.
CC ?= gcc
vm-hugepages: vm-hugepages.c
	$(CC) -O2 -Wall -static -o $@ $<
