# Needs only libc's and Linux's headers. libdbus-1.so.3 is linked to by name: LIBDBUS=path to one.
LIBDBUS ?= /usr/lib/aarch64-linux-gnu/libdbus-1.so.3
CFLAGS = -O2 -g0 -Wall -std=gnu11
GLINC ?=
all: libvda.so mac-videod vda-test vea-test yv12-test
libvda.so: libvda.c local.h dbus_min.h mac-video-proto.h
	$(CC) $(CFLAGS) -shared -fPIC -fvisibility=hidden -Wl,-soname,libvda.so -Wl,-z,defs -Wl,--allow-shlib-undefined -Wl,--allow-shlib-undefined -o $@ $< $(LIBDBUS)
mac-videod: mac-videod.c local.h dbus_min.h mac-video-proto.h
	$(CC) $(CFLAGS) -Wl,--allow-shlib-undefined -o $@ $< $(LIBDBUS)
vda-test: vda-test.c gl-read.h sandbox.h libvda_decode.h
	$(CC) $(CFLAGS) $(GLINC) -o $@ $< -ldl
vea-test: vea-test.c sandbox.h libvda_encode.h
	$(CC) $(CFLAGS) -o $@ $< -ldl
yv12-test: yv12-test.c gl-read.h
	$(CC) $(CFLAGS) $(GLINC) -o $@ $< -ldl
