/* Where do gaps in the sound come from? For SECONDS, notes each time that
 *   cpu N    a real-time thread on that CPU woke up more than LIMIT ms late: the VM's processor was paused, or busy with interrupts off
 *   normal   an ordinary thread did: the VM's processors were busy
 *   sound    the sound card's buffer had less than 5 ms left or stopped (the next thing is a gap)
 * usage: stalls SECONDS [LIMIT] */
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static double limit = 10, end; static int cpus; static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static double now(int c) { struct timespec t; clock_gettime(c, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static void note(const char *who, double ms, const char *what) {
   struct timespec t; clock_gettime(CLOCK_REALTIME, &t); struct tm m; gmtime_r(&t.tv_sec, &m);
   pthread_mutex_lock(&lock); printf("%02d:%02d:%02d.%03ld %-7s %6.1f %s\n", m.tm_hour, m.tm_min, m.tm_sec, t.tv_nsec / 1000000, who, ms, what); fflush(stdout); pthread_mutex_unlock(&lock);
}
static struct { double max, sum; long n, late; } st[258];
static void *timer(void *p) {
   long c = (long)p; char who[16]; if (c < cpus) snprintf(who, sizeof who, "cpu %ld", c); else strcpy(who, "normal");
   if (c < cpus) { cpu_set_t s; CPU_ZERO(&s); CPU_SET(c, &s); sched_setaffinity(0, sizeof s, &s); struct sched_param q = {50}; if (sched_setscheduler(0, SCHED_FIFO, &q)) perror("SCHED_FIFO"); }
   for (double next = now(CLOCK_MONOTONIC) + 2; next < end; next += 2) {
      struct timespec t = {next / 1e3, (long)((next - (long)(next / 1e3) * 1e3) * 1e6)}; clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL);
      double late = now(CLOCK_MONOTONIC) - next; st[c].n++; st[c].sum += late; if (late > st[c].max) st[c].max = late;
      if (late > limit) { st[c].late++; note(who, late, "ms late"); next += late; }
   }
   return NULL;
}
static void *sound(void *p) {
   int low = 0; long n = 0, lows = 0; double min = 1e9;
   while (now(CLOCK_MONOTONIC) < end) {
      FILE *f = fopen("/proc/asound/card0/pcm0p/sub0/status", "r"); char l[128], state[32] = ""; long delay = -1; if (!f) break;
      while (fgets(l, sizeof l, f)) { sscanf(l, "state: %31s", state); sscanf(l, "delay : %ld", &delay); } fclose(f);
      if (*state && delay >= -100000 && strcmp(state, "PREPARED")) {
         n++; double ms = delay / 48.0; if (ms < min) min = ms; int is = strcmp(state, "RUNNING") || ms < 5;
         if (is && !low) { lows++; note("sound", ms, state); } low = is;
      }
      usleep(2000);
   }
   printf("sound: %ld looks while playing, %ld times nearly empty, least %.1f ms\n", n, lows, n ? min : 0); return NULL;
}
int main(int c, char **v) {
   if (c < 2) return 2; if (c > 2) limit = atof(v[2]); cpus = sysconf(_SC_NPROCESSORS_ONLN); if (cpus > 256) cpus = 256; end = now(CLOCK_MONOTONIC) + atof(v[1]) * 1e3;
   pthread_t t[258]; for (long i = 0; i <= cpus; i++) pthread_create(&t[i], NULL, timer, (void *)i); pthread_create(&t[cpus + 1], NULL, sound, NULL);
   for (int i = 0; i <= cpus + 1; i++) pthread_join(t[i], NULL);
   for (int i = 0; i <= cpus; i++) printf("%s %d: %ld wakes, average %.2f ms late, most %.1f, over %.0f ms: %ld\n", i < cpus ? "cpu" : "normal", i, st[i].n, st[i].sum / st[i].n, st[i].max, limit, st[i].late);
   return 0;
}
