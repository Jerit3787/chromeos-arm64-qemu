/* vkQueueWaitIdle must always return. Threads with a device each submit fills of many sizes, wait, and pause for
 * 0-3 ms, so that the renderer falls asleep in between; memory comes and goes. Usage: idle-wait [seconds [threads]]  (exit 0 = pass) */
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#define CK(x) do { VkResult r_ = (x); if (r_) { printf("FAIL line %d: %s = %d\n", __LINE__, #x, r_); _exit(1); } } while (0)
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static VkPhysicalDevice pd; static VkPhysicalDeviceMemoryProperties mp; static double end, worst; static int bad; static _Atomic long early; static _Atomic long early; static double worst;
typedef struct { _Atomic long rounds; _Atomic double since; } T; static T st[16];
static uint32_t rnd(uint32_t *s) { *s ^= *s << 13; *s ^= *s >> 17; return *s ^= *s << 5; }
static void buffer(VkDevice dev, VkDeviceSize size, VkBuffer *b, VkDeviceMemory *m, uint32_t **p) {
   VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT}; CK(vkCreateBuffer(dev, &bi, 0, b));
   VkMemoryRequirements mr; vkGetBufferMemoryRequirements(dev, *b, &mr); uint32_t t = 0; while (!((mr.memoryTypeBits >> t & 1) && (mp.memoryTypes[t].propertyFlags & 6) == 6)) t++;
   VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, mr.size, t}; CK(vkAllocateMemory(dev, &ma, 0, m)); CK(vkBindBufferMemory(dev, *b, *m, 0)); CK(vkMapMemory(dev, *m, 0, VK_WHOLE_SIZE, 0, (void **)p)); }
static void *run(void *a) {
   T *t = a; uint32_t s = 7 + (t - st) * 7919; float pr = 1; VkDevice dev; VkQueue q;
   VkDeviceQueueCreateInfo qc = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &pr}; VkPhysicalDeviceTimelineSemaphoreFeatures tf = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES, 0, 1}; VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &tf, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc};
   CK(vkCreateDevice(pd, &dc, 0, &dev)); vkGetDeviceQueue(dev, 0, 0, &q); VkSemaphore ts = 0; uint64_t tv = 0; const int tl = getenv("TL") != 0; if (tl) { VkSemaphoreTypeCreateInfo ty = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, 0, VK_SEMAPHORE_TYPE_TIMELINE, 0}; VkSemaphoreCreateInfo sc = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &ty}; CK(vkCreateSemaphore(dev, &sc, 0, &ts)); }
   VkCommandPool pool; VkCommandPoolCreateInfo pc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT}; CK(vkCreateCommandPool(dev, &pc, 0, &pool));
   VkCommandBuffer cb; VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, 0, 1}; CK(vkAllocateCommandBuffers(dev, &ca, &cb));
   while (now() < end) {
      VkBuffer b; VkDeviceMemory m; uint32_t *p; VkDeviceSize size = 4096u << rnd(&s) % 12; buffer(dev, size, &b, &m, &p); VkFence f[4]; VkFenceCreateInfo fc = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; for (int i = 0; i < 4; i++) CK(vkCreateFence(dev, &fc, 0, &f[i]));
      for (int i = 0; i < 40 && now() < end; i++) {
         uint32_t v = rnd(&s); VkCommandBufferBeginInfo bg = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; CK(vkBeginCommandBuffer(cb, &bg)); vkCmdFillBuffer(cb, b, 0, VK_WHOLE_SIZE, v); CK(vkEndCommandBuffer(cb));
         VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb}; uint64_t nv = tv + 1; VkTimelineSemaphoreSubmitInfo tsi = {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, .signalSemaphoreValueCount = 1, .pSignalSemaphoreValues = &nv}; if (tl) { si.pNext = &tsi; si.signalSemaphoreCount = 1; si.pSignalSemaphores = &ts; }
         t->since = now(); if (i % 3 == 1) CK(vkQueueWaitIdle(q)); CK(vkQueueSubmit(q, 1, &si, i < 4 && !getenv("NOFENCE") ? f[i] : 0)); if (i % 5 == 2) usleep(rnd(&s) % 1500); if (tl) { tv = nv; VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, 0, 0, 1, &ts, &tv}; CK(vkWaitSemaphores(dev, &wi, UINT64_MAX)); } else CK(vkQueueWaitIdle(q)); t->since = 0;
         if (p[0] != v || p[size / 4 - 1] != v) if (getenv("GOON")) { early++; double t0 = now(); while ((p[0] != v || p[size / 4 - 1] != v) && now() - t0 < 1) ; if (now() - t0 > worst) worst = now() - t0; } else { uint32_t a = p[0], z = p[size / 4 - 1]; double t0 = now(); while ((p[0] != v || p[size / 4 - 1] != v) && now() - t0 < 1) ; printf("FAIL thread %d round %ld (i %d, %llu bytes): returned before the work was done: %x %x, not %x; %s %.2f ms later\n", (int)(t - st), (long)t->rounds, i, (unsigned long long)size, a, z, v, p[0] == v ? "right" : "still wrong", (now() - t0) * 1e3); _exit(1); } t->rounds++; if (i & 1) usleep(rnd(&s) % 3000); }
      for (int i = 0; i < 4; i++) vkDestroyFence(dev, f[i], 0); vkDestroyBuffer(dev, b, 0); vkFreeMemory(dev, m, 0); }
   vkDestroyCommandPool(dev, pool, 0); vkDestroyDevice(dev, 0); return 0; }
int main(int c, char **v) {
   setvbuf(stdout, 0, _IONBF, 0); double secs = c > 1 ? atof(v[1]) : 10; int n = c > 2 ? atoi(v[2]) : 4; pthread_t th[16]; VkInstance in; uint32_t k = 1;
   VkApplicationInfo ai = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_2}; VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai}; CK(vkCreateInstance(&ic, 0, &in));
   if (vkEnumeratePhysicalDevices(in, &k, &pd) < 0 || !k) return 1; vkGetPhysicalDeviceMemoryProperties(pd, &mp); end = now() + secs; for (int i = 0; i < n; i++) pthread_create(&th[i], 0, run, &st[i]);
   while (now() < end + 1) { usleep(200000); for (int i = 0; i < n; i++) { double s = st[i].since; if (s && now() - s > 3) { printf("FAIL thread %d: stuck for %.1f s in round %ld\n", i, now() - s, (long)st[i].rounds); bad = 1; } } if (bad) { sleep(4); _exit(1); } }
   long r = 0; for (int i = 0; i < n; i++) pthread_join(th[i], 0), r += st[i].rounds; printf("%s   %ld rounds in %.0f s, %d threads; %ld too early, by up to %.2f ms\n", early ? "FAIL" : "ok", r, secs, n, (long)early, worst * 1e3); return 0; }
