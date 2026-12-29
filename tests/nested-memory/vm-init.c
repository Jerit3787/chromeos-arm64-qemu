/* /init of a test VM that ChromeOS starts itself (tests/android-memory/linux-vm.sh): times new memory, then waits */
#include <stdio.h>
#include <sys/mount.h>
#include <sys/wait.h>
#include <unistd.h>
int main(void) { mount("proc", "/proc", "proc", 0, 0); char l[200]; FILE *f = fopen("/proc/meminfo", "r"); if (f && fgets(l, 200, f)) printf("PAGES %s", l); fflush(stdout);
   for (int i = 0; i < 3; i++) { printf("PAGES "); fflush(stdout); if (!fork()) { execl("/page-cost", "page-cost", "sum", i ? "100" : "400", NULL); _exit(1); } wait(0); } printf("PAGES done\n"); fflush(stdout); for (;;) pause(); }
