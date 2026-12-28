/* A KVM guest must be able to use host visible Vulkan memory as normal memory: unaligned loads and DC ZVA fault if
 * KVM maps it as device memory. ARCVM's Vulkan driver maps such memory. Usage: kvm-blob  (exit 0 = pass) */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/kvm.h>
#include <linux/udmabuf.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#define CK(x) do { if ((x) < 0) { perror(#x); return 2; } } while (0)
#define CODE_SIZE 0x210
extern char code[];
__asm__(".pushsection .rodata\n.balign 4096\n"
        "code: mov x1, #0x80000000\n mov x2, #0x09000000\n ldur x3, [x1, #1]\n add x4, x1, #0x1000\n dc zva, x4\n"
        " mov x6, #0x77\n add x7, x1, #0x800\n stur x6, [x7, #1]\n str x3, [x2]\n b .\n"
        ".org code + 0x200\n mrs x5, esr_el1\n mov x2, #0x09000000\n str x5, [x2, #8]\n b .\n.popsection\n");
#define SYS(o0, o1, n, m, o2) (KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM64_SYSREG | ((uint64_t)(o0) << 14) | ((o1) << 11) | ((n) << 7) | ((m) << 3) | (o2))
#define CORE(f) (KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE | (offsetof(struct kvm_regs, f) / 4))
static int set(int v, uint64_t id, uint64_t val) { struct kvm_one_reg r = {id, (uintptr_t)&val}; return ioctl(v, KVM_SET_ONE_REG, &r); }

static uint64_t get(int v, uint64_t id) { uint64_t val = 0; struct kvm_one_reg r = {id, (uintptr_t)&val}; ioctl(v, KVM_GET_ONE_REG, &r); return val; }
static void on_alarm(int sig) { (void)sig; }

static int run(void *blob, size_t size, const char *name) {
   int kvm = open("/dev/kvm", O_RDWR), vm, cpu; CK(kvm); CK(vm = ioctl(kvm, KVM_CREATE_VM, 0));
   uint8_t *ram = mmap(0, 1 << 21, 3, MAP_SHARED | MAP_ANONYMOUS, -1, 0); memcpy(ram, code, CODE_SIZE);
   uint64_t *l1 = (uint64_t *)(ram + 0x10000);
   l1[0] = 0 | 1 << 10 | 1 << 2 | 1; l1[1] = 0x40000000 | 1 << 10 | 3 << 8 | 1; l1[2] = 0x80000000ull | 1 << 10 | 3 << 8 | 1;
   struct kvm_userspace_memory_region a = {0, 0, 0x40000000, 1 << 21, (uintptr_t)ram}, b = {1, 0, 0x80000000, size, (uintptr_t)blob};
   CK(ioctl(vm, KVM_SET_USER_MEMORY_REGION, &a)); CK(ioctl(vm, KVM_SET_USER_MEMORY_REGION, &b));
   CK(cpu = ioctl(vm, KVM_CREATE_VCPU, 0)); struct kvm_vcpu_init in; CK(ioctl(vm, KVM_ARM_PREFERRED_TARGET, &in)); CK(ioctl(cpu, KVM_ARM_VCPU_INIT, &in));
   struct kvm_run *r = mmap(0, ioctl(kvm, KVM_GET_VCPU_MMAP_SIZE, 0), 3, MAP_SHARED, cpu, 0);
   CK(set(cpu, SYS(3, 0, 10, 2, 0), 0xff)); /* MAIR: 0 normal, 1 device */
   CK(set(cpu, SYS(3, 0, 2, 0, 2), 25 | 1 << 8 | 1 << 10 | 3 << 12 | 1 << 23 | 2ull << 32)); /* TCR */
   CK(set(cpu, SYS(3, 0, 2, 0, 0), 0x40010000)); CK(set(cpu, SYS(3, 0, 12, 0, 0), 0x40000000)); /* TTBR0, VBAR */
   CK(set(cpu, SYS(3, 0, 1, 0, 0), 0x30d01805)); CK(set(cpu, CORE(regs.pc), 0x40000000)); /* SCTLR */
   for (size_t i = 0; i < size; i++) ((uint8_t *)blob)[i] = i;
   struct sigaction sa = {.sa_handler = on_alarm}; sigaction(SIGALRM, &sa, 0); alarm(2);
   if (ioctl(cpu, KVM_RUN, 0) < 0) {
      const char *why = errno == EINTR ? "no exit" : strerror(errno); /* "Bad address": KVM refused to map the memory */
      uint64_t pc = get(cpu, CORE(regs.pc)), esr = get(cpu, SYS(3, 0, 5, 2, 0)), far = get(cpu, SYS(3, 0, 6, 0, 0)), elr = get(cpu, CORE(elr_el1));
      printf("FAIL %s: %s, pc %llx esr %llx far %llx elr %llx\n", name, why, (unsigned long long)pc, (unsigned long long)esr, (unsigned long long)far, (unsigned long long)elr);
      return 1;
   }
   alarm(0);
   uint64_t v; memcpy(&v, r->mmio.data, 8);
   int ok = r->exit_reason == KVM_EXIT_MMIO && r->mmio.phys_addr == 0x09000000 && v == 0x0807060504030201 &&
            ((uint8_t *)blob)[0x1001] == 0 && ((uint8_t *)blob)[0x801] == 0x77;
   printf("%s %s: exit %u, address %llx, value %llx\n", ok ? "ok  " : "FAIL", name, r->exit_reason, (unsigned long long)r->mmio.phys_addr, (unsigned long long)v);
   return !ok;
}
/* A dma-buf made from huge pages, as ARCVM's shared images are. All its pages but the first of each huge page have a
 * zero reference count of their own, and ChromeOS's 6.6 KVM refused those. */
static uint8_t *aligned(size_t size) { /* free address space at a 2 MiB boundary */
   uint8_t *p = mmap(0, size + (2 << 20), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
   return (uint8_t *)(((uintptr_t)p + (2 << 20) - 1) & -(uintptr_t)(2 << 20));
}
static int huge_dmabuf(void) {
   size_t size = 2 << 20; int u = open("/dev/udmabuf", O_RDWR), m = memfd_create("huge", MFD_ALLOW_SEALING);
   if (u < 0) { perror("FAIL /dev/udmabuf"); return 1; }
   CK(m); CK(ftruncate(m, size));
   uint8_t *f = mmap(aligned(size), size, 3, MAP_SHARED | MAP_FIXED, m, 0);
   madvise(f, size, MADV_HUGEPAGE); memset(f, 1, size);
   char line[256]; unsigned long start, kb = 0; int in = 0; FILE *maps = fopen("/proc/self/smaps", "r");
   while (maps && fgets(line, sizeof(line), maps)) {
      if (sscanf(line, "%lx-", &start) == 1 && strchr(line, '-')) in = start == (unsigned long)f;
      if (in) sscanf(line, "ShmemPmdMapped: %lu", &kb); }
   if (kb != size >> 10) { printf("FAIL dma-buf in huge pages: got no huge page (needs shmem_enabled = advise or always)\n"); return 1; }
   CK(fcntl(m, F_ADD_SEALS, F_SEAL_SHRINK));
   struct udmabuf_create c = {.memfd = m, .size = size}; int d = ioctl(u, UDMABUF_CREATE, &c); CK(d);
   /* One page past a 2 MiB boundary, or KVM maps it as one block and never looks at the other pages. */
   void *p = mmap(aligned(2 * size) + 4096, size, 3, MAP_SHARED | MAP_FIXED, d, 0); if (p == MAP_FAILED) { perror("mmap dma-buf"); return 1; }
   return run(p, size, "dma-buf in huge pages");
}
/* A dma-buf made from scattered pages at a 2 MiB boundary: KVM must not map it as one block. Every page is checked, because
 * a wrong block shows the guest (and lets it write to) somebody else's memory. */
static int scattered_dmabuf(void) {
   size_t size = 2 << 20, n = size / 4096; int u = open("/dev/udmabuf", O_RDWR), m = memfd_create("small", MFD_ALLOW_SEALING);
   CK(u); CK(m); CK(ftruncate(m, 2 * size)); uint8_t *f = mmap(0, 2 * size, 3, MAP_SHARED, m, 0); madvise(f, 2 * size, MADV_NOHUGEPAGE);
   for (size_t i = 0; i < 2 * n; i++) f[(i * 389 % (2 * n)) * 4096] = 1; /* out of order, so the pages are not contiguous */
   CK(fcntl(m, F_ADD_SEALS, F_SEAL_SHRINK));
   struct udmabuf_create c = {.memfd = m, .size = size}; int d = ioctl(u, UDMABUF_CREATE, &c); CK(d);
   void *p = mmap(aligned(size), size, 3, MAP_SHARED | MAP_FIXED, d, 0); if (p == MAP_FAILED) { perror("mmap dma-buf"); return 1; }
   return run(p, size, "dma-buf in scattered pages");
}
int main(void) {
   setvbuf(stdout, 0, _IONBF, 0); size_t size = 1 << 20;
   int bad = run(mmap(0, size, 3, MAP_SHARED | MAP_ANONYMOUS, -1, 0), size, "plain memory");
   bad += huge_dmabuf();
   bad += scattered_dmabuf();
   VkInstance in; VkPhysicalDevice pd; VkDevice dev; uint32_t n = 1; float pr = 1; void *p;
   VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; if (vkCreateInstance(&ic, 0, &in) || vkEnumeratePhysicalDevices(in, &n, &pd) < 0 || !n) return 2;
   VkDeviceQueueCreateInfo qc = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &pr};
   VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc}; if (vkCreateDevice(pd, &dc, 0, &dev)) return 2;
   VkPhysicalDeviceMemoryProperties m; vkGetPhysicalDeviceMemoryProperties(pd, &m);
   for (uint32_t i = 0; i < m.memoryTypeCount; i++) if ((m.memoryTypes[i].propertyFlags & 6) == 6) {
      VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, size, i}; VkDeviceMemory mem; char name[40]; snprintf(name, 40, "Vulkan memory type %u", i);
      if (vkAllocateMemory(dev, &ma, 0, &mem) || vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, &p)) { printf("FAIL map %s\n", name); bad++; continue; }
      bad += run(p, size, name); }
   printf("%d failed\n", bad); return bad != 0;
}
