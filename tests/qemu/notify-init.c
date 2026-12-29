/* First program of the small VM that notify-lock.py starts: rings the "new work" bell of a virtio device and measures how long each ring takes.
 * Part 1: 4 s of rings on two processors while the host keeps QEMU's big lock busy.
 * Part 2: 4 s of rings while the device's driver is removed and added again all the time.
 * Part 3: 4 s of starting and stopping a processor of a VM inside this VM, with the lock kept busy again. KVM changes CNTHCTL_EL2 each time, which QEMU handles. */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <linux/kvm.h>
#include <pthread.h>
#include <sched.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static int hexval(const char *dev, const char *f) { char p[300]; unsigned v = 0; snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/%s", dev, f); FILE *h = fopen(p, "r"); if (h) { if (fscanf(h, "%x", &v) != 1) v = 0; fclose(h); } return v; }
static volatile uint16_t *bell; static volatile int stop;
struct res { int cpu; long n, slow; double max; };
static void *ring(void *a) { struct res *r = a; cpu_set_t s; CPU_ZERO(&s); CPU_SET(r->cpu, &s); sched_setaffinity(0, sizeof s, &s);
	while (!stop) { double b = now(); *bell = 0; b = now() - b; r->n++; if (b > r->max) r->max = b; if (b > 2) r->slow++; usleep(100); } return 0; }
static void part(const char *name, int seconds, const char *drv, const char *vio) {
	struct res r[2] = {{1}, {2}}; pthread_t t[2]; char p[200]; int k = 0; stop = 0;
	printf("START %s\n", name); fflush(stdout);
	for (int i = 0; i < 2; i++) pthread_create(&t[i], 0, ring, &r[i]);
	double e = now() + seconds * 1e3;
	while (now() < e) if (!drv) usleep(50000); else for (int b = 0; b < 2; b++) {
		snprintf(p, sizeof p, "%s/%s", drv, b ? "bind" : "unbind"); int f = open(p, O_WRONLY); if (f >= 0) { k += write(f, vio, strlen(vio)) > 0; close(f); } }
	stop = 1; for (int i = 0; i < 2; i++) pthread_join(t[i], 0);
	printf("RESULT %s rings %ld slow %ld longest %.2f ms changes %d\n", name, r[0].n + r[1].n, r[0].slow + r[1].slow, r[0].max > r[1].max ? r[0].max : r[1].max, k); fflush(stdout); }
static int kvm_part(const char *name, int seconds) {
	int k = open("/dev/kvm", O_RDWR), vm = ioctl(k, KVM_CREATE_VM, 0), sz = ioctl(k, KVM_GET_VCPU_MMAP_SIZE, 0); if (k < 0 || vm < 0) return -1;
	uint32_t *m = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0); m[0] = 0xb900003f; m[1] = 0x17ffffff;   /* again: str wzr, [x1]; b again */
	struct kvm_userspace_memory_region r = {.guest_phys_addr = 0x40000000, .memory_size = 4096, .userspace_addr = (uintptr_t)m}; if (ioctl(vm, KVM_SET_USER_MEMORY_REGION, &r)) return -2;
	int c = ioctl(vm, KVM_CREATE_VCPU, 0); struct kvm_vcpu_init i; if (c < 0 || ioctl(vm, KVM_ARM_PREFERRED_TARGET, &i) || ioctl(c, KVM_ARM_VCPU_INIT, &i)) return -3;
	uint64_t pc = 0x40000000, x1 = 0x10000000; struct kvm_one_reg o = {KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE | KVM_REG_ARM_CORE_REG(regs.pc), (uintptr_t)&pc}; if (ioctl(c, KVM_SET_ONE_REG, &o)) return -4;
	o.id = KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE | KVM_REG_ARM_CORE_REG(regs.regs[1]); o.addr = (uintptr_t)&x1; if (ioctl(c, KVM_SET_ONE_REG, &o)) return -5;
	struct kvm_run *run = mmap(0, sz, PROT_READ | PROT_WRITE, MAP_SHARED, c, 0); struct res q = {0}; printf("START %s\n", name); fflush(stdout);
	for (double e = now() + seconds * 1e3; now() < e; usleep(100)) { double b = now(); if (ioctl(c, KVM_RUN, 0) || run->exit_reason != KVM_EXIT_MMIO) return -6; b = now() - b; q.n++; if (b > q.max) q.max = b; if (b > 2) q.slow++; }
	printf("RESULT %s rings %ld slow %ld longest %.2f ms changes 0\n", name, q.n, q.slow, q.max); fflush(stdout); return 0; }
int main(void) {
	mkdir("/proc", 0755); mkdir("/sys", 0755); mount("proc", "/proc", "proc", 0, 0); mount("sysfs", "/sys", "sysfs", 0, 0); mkdir("/dev", 0755); mount("devtmpfs", "/dev", "devtmpfs", 0, 0);
	DIR *d = opendir("/sys/bus/pci/devices"); struct dirent *x; char dev[64] = "", p[400], drv[200] = "", vio[64] = "";
	while (d && (x = readdir(d))) if (x->d_name[0] != '.' && hexval(x->d_name, "vendor") == 0x1af4 && (hexval(x->d_name, "device") == 0x1002 || hexval(x->d_name, "device") == 0x1045)) strcpy(dev, x->d_name);
	printf("DEVICE %s\n", dev); if (!*dev) goto out;
	uint8_t c[256] = {0}; snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/config", dev); int f = open(p, O_RDWR); ssize_t got = read(f, c, 256);
	int bar = -1; uint32_t off = 0, len = 0; if (got == 256) for (int a = c[0x34]; a; a = c[a + 1]) if (c[a] == 9 && c[a + 3] == 2) { bar = c[a + 4]; memcpy(&off, c + a + 8, 4); memcpy(&len, c + a + 12, 4); }
	snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/resource%d", dev, bar); f = open(p, O_RDWR); char *m = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, f, off & ~4095u);
	printf("BELL bar %d offset %#x length %#x map %s\n", bar, off, len, m == MAP_FAILED ? "failed" : "ok"); if (m == MAP_FAILED) goto out; bell = (void *)(m + (off & 4095));
	snprintf(p, sizeof p, "/sys/bus/pci/devices/%s", dev); d = opendir(p); while (d && (x = readdir(d))) if (!strncmp(x->d_name, "virtio", 6)) snprintf(vio, sizeof vio, "%s", x->d_name);
	snprintf(p, sizeof p, "/sys/bus/virtio/devices/%s/driver", vio); if (*vio && !access(p, F_OK)) strcpy(drv, p); { char q[200]; ssize_t n = readlink(p, q, sizeof q - 1); if (n > 0) { q[n] = 0; snprintf(drv, sizeof drv, "/sys/bus/virtio/drivers/%s", strrchr(q, '/') + 1); } }
	printf("DRIVER %s %s\n", vio, *drv ? drv : "none");
	part("lock", 4, 0, 0); if (*drv) part("remove", 4, drv, vio);
	printf("KVM %d\n", kvm_part("kvm", 4)); fflush(stdout);
	printf("END\n");
out:	fflush(stdout); sleep(1); reboot(RB_POWER_OFF); for (;;) pause(); }
