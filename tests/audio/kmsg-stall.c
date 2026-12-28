/* First program of a tiny VM on Android's kernel (tests/audio/kmsg-stall.sh). Prints bursts of kernel messages like the security notes
 * Android makes when an app starts, and measures how long real-time threads, such as the sound's, are held up. Result goes to /dev/ttyS1. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#define BURSTS 8
#define LINES 6
static volatile int stop, cpus; static double most[64]; static long late[64], n[64];
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static void *timer(void *p) {
   long c = (long)p; cpu_set_t s; CPU_ZERO(&s); CPU_SET(c, &s); sched_setaffinity(0, sizeof s, &s); struct sched_param q = {50}; sched_setscheduler(0, SCHED_FIFO, &q);
   for (double next = now() + 2; !stop; next += 2) {
      struct timespec t = {(long)(next / 1e3), 0}; t.tv_nsec = (long)((next - t.tv_sec * 1e3) * 1e6); clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL);
      double d = now() - next; n[c]++; if (d > most[c]) most[c] = d; if (d > 20) late[c]++; if (d > 2) next += d;
   }
   return NULL;
}
int main(void) {
   double boot = now(); mkdir("/dev", 0755); mount("dev", "/dev", "devtmpfs", 0, ""); mkdir("/proc", 0755); mount("proc", "/proc", "proc", 0, "");
   FILE *o = fopen("/dev/ttyS1", "w"); int k = open("/dev/kmsg", O_WRONLY); char l[400], pad[180]; cpus = sysconf(_SC_NPROCESSORS_ONLN);
   memset(pad, 'x', sizeof pad); pad[sizeof pad - 1] = 0; pthread_t t[64]; for (long i = 0; i < cpus; i++) pthread_create(&t[i], NULL, timer, (void *)i);
   sleep(1); double sum = 0, worst = 0;
   for (int b = 0; b < BURSTS; b++) {
      double a = now(); for (int i = 0; i < LINES; i++) { int c = snprintf(l, sizeof l, "<5>type=1400 audit(%d:%d): avc: denied %s\n", b, i, pad); if (write(k, l, c) != c) sum = -1e9; }
      a = now() - a; sum += a; if (a > worst) worst = a; usleep(400000);
   }
   stop = 1; double m = 0; long lt = 0, w = 0; for (int i = 0; i < cpus; i++) { pthread_join(t[i], NULL); if (most[i] > m) m = most[i]; lt += late[i]; w += n[i]; }
   if (!o) o = stderr;
   fprintf(o, "started after %.1f s; %d bursts of %d messages: %.0f ms each, worst %.0f; real-time threads held up at most %.0f ms, over 20 ms %ld times of %ld\n", boot / 1e3, BURSTS, LINES, sum / BURSTS, worst, m, lt, w);
   FILE *c = fopen("/proc/consoles", "r"); while (c && fgets(l, sizeof l, c)) fprintf(o, "console: %s", l);
   fflush(o); sleep(1); reboot(RB_POWER_OFF); return 0;
}
