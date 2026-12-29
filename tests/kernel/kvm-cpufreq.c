/* Android's kernel asks ChromeOS's KVM for the processor's speed and its list of speeds. A speed driver without such a list made ChromeOS's kernel crash
 * (a NULL pointer) as soon as Android started, so use a throwaway VM. Run it in ChromeOS as root. (exit 0 = pass)
 * The answers have to be the same as without a speed driver, or Android would start to manage the speed itself.
 * Build: zig cc -target aarch64-linux-musl -static -O2 */
#include <errno.h>
#include <fcntl.h>
#include <linux/kvm.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#define CK(x) do { if ((long)(x) < 0) { printf("FAIL line %d: %s: %s\n", __LINE__, #x, strerror(errno)); exit(2); } } while (0)
#define CORE(f) (KVM_REG_ARM64 | KVM_REG_SIZE_U64 | KVM_REG_ARM_CORE | (offsetof(struct kvm_regs, f) / 4))
#define CALL(n) (0x86000000u | (n)) /* a fast call to the hypervisor's vendor */
static const uint32_t code[] = {0xd4000002 /* hvc #0 */, 0xf9000140 /* str x0, [x10] */, 0x14000000 /* b . */};
static int cpu;
static void set(uint64_t id, uint64_t v) { struct kvm_one_reg o = {id, (uintptr_t)&v}; CK(ioctl(cpu, KVM_SET_ONE_REG, &o)); }

int main(void) {
   int kvm = open("/dev/kvm", O_RDWR), vm, bad = 0; CK(kvm); CK(vm = ioctl(kvm, KVM_CREATE_VM, 0));
   void *ram = mmap(0, 4096, 3, MAP_SHARED | MAP_ANONYMOUS, -1, 0); memcpy(ram, code, sizeof code);
   struct kvm_userspace_memory_region m = {0, 0, 0x40000000, 4096, (uintptr_t)ram}; CK(ioctl(vm, KVM_SET_USER_MEMORY_REGION, &m));
   CK(cpu = ioctl(vm, KVM_CREATE_VCPU, 0)); struct kvm_vcpu_init in; CK(ioctl(vm, KVM_ARM_PREFERRED_TARGET, &in)); CK(ioctl(cpu, KVM_ARM_VCPU_INIT, &in));
   struct kvm_run *r = mmap(0, ioctl(kvm, KVM_GET_VCPU_MMAP_SIZE, 0), 3, MAP_SHARED, cpu, 0);
   static const struct { const char *what; uint32_t call, arg; int64_t want; } t[] = {
      {"current speed", 65, 0, 0}, {"first speed in the list", 67, 0, -1}, {"second speed in the list", 67, 1, -1}, {"a speed beyond the list", 67, 1000, -1}};
   for (int i = 0; i < 4; i++) {
      r->immediate_exit = 1; ioctl(cpu, KVM_RUN, 0); r->immediate_exit = 0; /* step over the last instruction */
      set(CORE(regs.pc), 0x40000000); set(CORE(regs.regs[0]), CALL(t[i].call)); set(CORE(regs.regs[1]), t[i].arg); set(CORE(regs.regs[10]), 0x09000000);
      CK(ioctl(cpu, KVM_RUN, 0)); int64_t v = 0; memcpy(&v, r->mmio.data, 8); int ok = r->exit_reason == KVM_EXIT_MMIO && r->mmio.phys_addr == 0x09000000 && v == t[i].want;
      printf("%s  %s: %lld\n", ok ? "ok  " : "FAIL", t[i].what, (long long)v); fflush(stdout); bad += !ok;
   }
   return bad != 0;
}
