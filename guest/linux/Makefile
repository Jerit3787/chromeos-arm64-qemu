# Needs only libc's and Linux's headers. libdbus-1.so.3 is linked to by name: LIBDBUS=path to one.
LIBDBUS ?= /usr/lib/aarch64-linux-gnu/libdbus-1.so.3
CFLAGS = -O2 -g0 -s -Wall -std=gnu11
linux-launch: linux-launch.c ../mac-video/dbus_min.h
	$(CC) $(CFLAGS) -Wl,--allow-shlib-undefined -o $@ $< $(LIBDBUS)
clean:
	rm -f linux-launch
