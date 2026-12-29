/* How long does a KVM guest take to touch a graphics buffer for the first time, and does it get the right pages?
 * kvm-touch [MAX_NS]     in ChromeOS, as root. Exit status 0: contents right, and the first touch takes at most MAX_NS a page (default: any)
 *
 * The buffers are like those that Android gets: dma-bufs and virtio-gpu objects, mapped page by page (VM_PFNMAP). Two such buffers lie next to each
 * other in the guest, in two memory slots, each cut out of the middle of a larger mapping, so a kernel that maps neighbours too can't
 * go too far without being noticed. Then the mapping is replaced all the time while the guest counts in it, and nothing may get lost; the buffer is
 * replaced by another, which the guest must see; and at last the guest writes to a read-only slot, which has to fail.
 * Build: zig cc -target aarch64-linux-musl -static -O2 (needs drm/virtgpu_drm.h's two structs, which are here) */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/kvm.h>
#include <linux/udmabuf.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#define CK(x) do { if ((long)(x) < 0) { printf("FAIL line %d: %s: %s\n", __LINE__, #x, strerror(errno)); exit(2); } } while (0)
#define PG 4096ul
#define BUF 0x80000000ull
struct vg_create { uint32_t target, format, bind, width, height, depth, array_size, last_level, nr_samples, flags, bo_handle, res_handle, size, stride; };
struct vg_map { uint64_t offset; uint32_t handle, pad; };
#define VG_CREATE _IOWR('d', 0x44, struct vg_create)
#define VG_MAP _IOWR('d', 0x41, struct vg_map)

/* x0: address, x1: pages, x2: what to add to the first word of each page (0: only read). Sums the first words, then exits to 0x09000000. */
extern char code[], code_end[];
__asm__(".pushsection .rodata\n.balign 4096\ncode:\n mov x3, #0\n1: ldr x4, [x0]\n add x3, x3, x4\n cbz x2, 2f\n add x4, x4, x2\n str x4, [x0]\n2: add x0, x0, #0x1000\n"
        " subs x1, x1, #1\n b.ne 1b\n dsb sy\n mov x5, #0x09000000\n str x3, [x5]\n b .\ncode_end:\n.popsection\n");
#define CORE(f) (KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE | (offsetof(struct kvm_regs, f) / 4))
#define SYS(o0, o1, n, m, o2) (KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM64_SYSREG | ((uint64_t)(o0) << 14) | ((o1) << 11) | ((n) << 7) | ((m) << 3) | (o2))
static int vm, cpu; static struct kvm_run *r;
static void set(uint64_t id, uint64_t v) { struct kvm_one_reg o = {id, (uintptr_t)&v}; CK(ioctl(cpu, KVM_SET_ONE_REG, &o)); }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e9 + t.tv_nsec; }
static int slot(int n, uint64_t gpa, void *p, size_t size, int flags) { struct kvm_userspace_memory_region m = {n, flags, gpa, size, (uintptr_t)p}; return ioctl(vm, KVM_SET_USER_MEMORY_REGION, &m); }
static void on_alarm(int s) { (void)s; }

static void start(void) {
   int kvm = open("/dev/kvm", O_RDWR); CK(kvm); CK(vm = ioctl(kvm, KVM_CREATE_VM, 0));
   uint8_t *ram = mmap(0, 2 * PG, 3, MAP_SHARED | MAP_ANONYMOUS, -1, 0); memcpy(ram, code, code_end - code); CK(slot(0, 0x40000000, ram, 2 * PG, 0));
   uint64_t *l1 = (uint64_t *)(ram + PG); l1[0] = 1 << 10 | 1 << 2 | 1; l1[1] = 0x40000000 | 1 << 10 | 3 << 8 | 1; l1[2] = BUF | 1 << 10 | 3 << 8 | 1; /* device, RAM, buffers */
   CK(cpu = ioctl(vm, KVM_CREATE_VCPU, 0)); struct kvm_vcpu_init in; CK(ioctl(vm, KVM_ARM_PREFERRED_TARGET, &in)); CK(ioctl(cpu, KVM_ARM_VCPU_INIT, &in));
   set(SYS(3, 0, 10, 2, 0), 0xff); set(SYS(3, 0, 2, 0, 2), 25 | 1 << 8 | 1 << 10 | 3 << 12 | 1 << 23 | 2ull << 32); /* MAIR: 0 normal, 1 device; TCR */
   set(SYS(3, 0, 2, 0, 0), 0x40001000); set(SYS(3, 0, 1, 0, 0), 0x30d01805); /* TTBR0, SCTLR: MMU and caches on */
   r = mmap(0, ioctl(kvm, KVM_GET_VCPU_MMAP_SIZE, 0), 3, MAP_SHARED, cpu, 0);
}
/* After an exit to a device, KVM still has to step over the instruction, or it does that to the next program. */
static void finish(void) { r->immediate_exit = 1; ioctl(cpu, KVM_RUN, 0); r->immediate_exit = 0; r->exit_reason = 0; }
/* returns the sum, or ~0 if the guest did something else; ns: time a page */
static uint64_t touch(uint64_t gpa, size_t pages, uint64_t add, double *ns) {
   finish(); set(CORE(regs.pc), 0x40000000); set(CORE(regs.regs[0]), gpa); set(CORE(regs.regs[1]), pages); set(CORE(regs.regs[2]), add);
   alarm(20); double t = now(); int e = ioctl(cpu, KVM_RUN, 0); if (ns) *ns = (now() - t) / pages; alarm(0);
   if (e < 0 || r->exit_reason != KVM_EXIT_MMIO || r->mmio.phys_addr != 0x09000000) {
      printf("  guest stopped: %s, reason %u, address %llx\n", e < 0 ? strerror(errno) : "exit", r->exit_reason, (unsigned long long)r->mmio.phys_addr); return ~0ull; }
   uint64_t v; memcpy(&v, r->mmio.data, 8); return v;
}

static int gem_fd = -1, last_fd; static off_t last_off; /* what the last buffer can be mapped from again */
static uint64_t *again(size_t size, void *at) { void *p = mmap(at, size, 3, MAP_SHARED | (at ? MAP_FIXED : 0), last_fd, last_off); return p == MAP_FAILED ? NULL : p; }
static uint64_t *udma(size_t size) { /* a dma-buf from scattered small pages */
   size_t n = size / PG; int u = open("/dev/udmabuf", O_RDWR), m = memfd_create("small", MFD_ALLOW_SEALING); CK(u); CK(m); CK(ftruncate(m, 2 * size));
   uint8_t *f = mmap(0, 2 * size, 3, MAP_SHARED, m, 0); madvise(f, 2 * size, MADV_NOHUGEPAGE); for (size_t i = 0; i < 2 * n; i++) f[(i * 389 % (2 * n)) * PG] = 1;
   CK(fcntl(m, F_ADD_SEALS, F_SEAL_SHRINK)); struct udmabuf_create c = {.memfd = m, .size = size}; int d = ioctl(u, UDMABUF_CREATE, &c); CK(d);
   munmap(f, 2 * size); close(m); close(u); last_fd = d; last_off = 0; return again(size, 0);
}
static uint64_t *gem(size_t size) { /* a virtio-gpu buffer, as minigbm makes for Android */
   if (gem_fd < 0) CK(gem_fd = open("/dev/dri/renderD128", O_RDWR));
   struct vg_create c = {.target = 0, .format = 64 /* R8 */, .bind = 1 << 4, .width = size, .height = 1, .depth = 1, .array_size = 1, .size = size}; CK(ioctl(gem_fd, VG_CREATE, &c));
   struct vg_map m = {.handle = c.bo_handle}; CK(ioctl(gem_fd, VG_MAP, &m)); last_fd = gem_fd; last_off = m.offset; return again(size, 0);
}
static uint64_t *shm(size_t size) { CK(last_fd = memfd_create("shm", 0)); CK(ftruncate(last_fd, size)); last_off = 0; return again(size, 0); }

static struct { uint64_t *p; size_t size; volatile int stop; int rounds; } rep;
static void *replacer(void *o) { while (!rep.stop) { if (!again(rep.size, rep.p)) { printf("FAIL: can't map again\n"); break; } rep.rounds++; usleep(300); } return o; }

static int one(const char *name, uint64_t *(*make)(size_t), double max) {
   enum { N = 2025, CUT = 37 }; int bad = 0; double a, b, w; uint64_t sum[2] = {0, 0}, *p[2];
   for (int k = 0; k < 2; k++) {
      if (!(p[k] = make((N + 2 * CUT) * PG))) { printf("FAIL %s: no mapping\n", name); return 1; }
      for (int i = 0; i < N + 2 * CUT; i++) p[k][i * 512] = 1000000ull * (k + 1) + i * 7;                    /* also maps it in this process */
      if (!again((N + 2 * CUT) * PG, p[k])) return 1;                                                         /* and not any more */
      for (int i = CUT; i < N + CUT; i++) sum[k] += 1000000ull * (k + 1) + i * 7;
      CK(slot(1 + k, BUF + k * N * PG, p[k] + CUT * 512, N * PG, 0)); }
   uint64_t s = touch(BUF, N, 0, &a), s2 = touch(BUF, N, 0, &b); bad |= s != sum[0] || s2 != sum[0];
   s = touch(BUF, 2 * N, 5, &w); bad |= s != sum[0] + sum[1]; s = touch(BUF, 2 * N, 0, 0); bad |= s != sum[0] + sum[1] + 2 * N * 5;
   if (bad) printf("FAIL %s: wrong sums\n", name);
   for (int k = 0; k < 2; k++) for (int i = 0; i < N + 2 * CUT; i++) { uint64_t want = 1000000ull * (k + 1) + i * 7 + (i >= CUT && i < N + CUT ? 5 : 0);
      if (p[k][i * 512] != want) { printf("FAIL %s: buffer %d page %d has %llu, not %llu\n", name, k, i, (unsigned long long)p[k][i * 512], (unsigned long long)want); bad = 1; break; } }
   /* The guest adds 1 to every page, 12 times, while the same buffer (p[1], the last one made) is mapped anew all the time. */
   pthread_t t; rep.p = p[1]; rep.size = (N + 2 * CUT) * PG; rep.stop = rep.rounds = 0; pthread_create(&t, 0, replacer, 0);
   for (int i = 0; i < 12; i++) if (touch(BUF + N * PG, N, 1, 0) != sum[1] + N * 5 + (uint64_t)i * N) { printf("FAIL %s: lost something in round %d of the stress test\n", name, i); bad = 1; break; }
   rep.stop = 1; pthread_join(t, 0); if (rep.rounds < 20) { printf("FAIL %s: only %d replacements\n", name, rep.rounds); bad = 1; }
   /* something else in its place: the guest must not keep any old page */
   uint64_t *q = make(N * PG), s3 = 0; for (int i = 0; i < N; i++) { q[i * 512] = 3000000 + i; s3 += 3000000 + i; }
   if (mremap(q, N * PG, N * PG, MREMAP_MAYMOVE | MREMAP_FIXED, p[0] + CUT * 512) == MAP_FAILED) { printf("FAIL %s: mremap: %s\n", name, strerror(errno)); bad = 1; }
   else if (touch(BUF, N, 0, 0) != s3) { printf("FAIL %s: the guest still sees replaced pages\n", name); bad = 1; }
   CK(slot(1, BUF, p[0] + CUT * 512, 0, 0)); CK(slot(2, BUF + N * PG, p[1] + CUT * 512, 0, 0));
   /* a read-only slot: reading works, writing has to stop the guest */
   if (slot(1, BUF, p[1], N * PG, KVM_MEM_READONLY)) { printf("FAIL %s: read-only slot: %s\n", name, strerror(errno)); bad = 1; }
   else { touch(BUF, N, 0, 0); finish(); set(CORE(regs.pc), 0x40000000); set(CORE(regs.regs[0]), BUF + 8 * PG); set(CORE(regs.regs[1]), 1); set(CORE(regs.regs[2]), 5); uint64_t before = p[1][8 * 512];
      alarm(5); ioctl(cpu, KVM_RUN, 0); alarm(0);
      if (r->exit_reason != KVM_EXIT_MMIO || r->mmio.phys_addr != BUF + 8 * PG || !r->mmio.is_write || p[1][8 * 512] != before) { printf("FAIL %s: wrote to a read-only slot\n", name); bad = 1; }
      CK(slot(1, BUF, p[1], 0, 0)); }
   close(last_fd == gem_fd ? -1 : last_fd); munmap(p[0], (N + 2 * CUT) * PG); munmap(p[1], (N + 2 * CUT) * PG);
   int slow = max && a > max;
   printf("%s %s: first touch %.0f ns a page (%.1f ms), second %.0f, first write (half of it new) %.0f; mapped anew %d times\n", bad || slow ? "FAIL" : "ok  ", name, a, a * N / 1e6, b, w, rep.rounds); return bad || slow;
}
int main(int argc, char **argv) {
   setvbuf(stdout, 0, _IONBF, 0); double max = argc > 1 ? atof(argv[1]) : 0; struct sigaction sa = {.sa_handler = on_alarm}; sigaction(SIGALRM, &sa, 0);
   start(); int bad = 0;
   for (int k = 0; k < 2; k++) bad += one("dma-buf", udma, max) + one("virtio-gpu buffer", gem, max) + one("ordinary shared memory", shm, 0);
   printf("%d failed\n", bad); return bad != 0;
}
