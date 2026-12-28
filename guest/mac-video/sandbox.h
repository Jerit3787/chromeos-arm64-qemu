/* The system calls crosvm allows its video device (jail/seccomp/aarch64/{video_device,common_device}.policy), for tests.
 * Any other call prints its number and ends the test with SIGSYS, as it ends Android in crosvm. Arguments aren't checked. */
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <stddef.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
static void blocked(int sig, siginfo_t *i, void *c) {
   char b[] = "blocked system call 000\n"; int n = i->si_syscall; b[20] += n / 100 % 10; b[21] += n / 10 % 10; b[22] += n % 10;
   (void)!write(2, b, sizeof b - 1); signal(SIGSYS, SIG_DFL); kill(getpid(), SIGSYS);
}
static int enter_sandbox(void) {
#define S(n) SYS_##n
   static const int ok[] = {S(brk), S(clock_gettime), S(clone), S(clone3), S(close), S(dup3), S(dup), S(epoll_create1), S(epoll_ctl), S(epoll_pwait),
      S(eventfd2), S(exit), S(exit_group), S(ftruncate), S(futex), S(getcwd), S(getpid), S(gettid), S(gettimeofday), S(kill), S(lseek), S(madvise),
      S(membarrier), S(memfd_create), S(mmap), S(mprotect), S(mremap), S(munmap), S(nanosleep), S(clock_nanosleep), S(pipe2), S(ppoll), S(read),
      S(readlinkat), S(readv), S(preadv2), S(pwritev2), S(recvfrom), S(recvmsg), S(restart_syscall), S(rseq), S(rt_sigaction), S(rt_sigprocmask),
      S(rt_sigreturn), S(sched_getaffinity), S(sched_getparam), S(sched_getscheduler), S(sched_yield), S(sendmsg), S(sendto), S(set_robust_list),
      S(sigaltstack), S(tgkill), S(write), S(writev), S(fcntl), S(uname), S(ioctl), S(clock_getres), S(connect), S(newfstatat), S(faccessat), S(getegid),
      S(geteuid), S(getgid), S(getrandom), S(getresgid), S(getresuid), S(getsockname), S(getuid), S(openat), S(setpriority), S(socket), S(socketpair),
      S(prctl), S(process_vm_readv), S(pwrite64) /* the test's own */};
   enum { N = sizeof ok / sizeof *ok }; static struct sock_filter f[N + 3]; int k = 0;
   f[k++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr));
   for (int i = 0; i < N; i++) f[k++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ok[i], N - i, 0);
   f[k++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP); f[k++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
   struct sock_fprog p = {k, f}; struct sigaction a = {.sa_sigaction = blocked, .sa_flags = SA_SIGINFO}; sigaction(SIGSYS, &a, 0);
   return prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &p);
#undef S
}
