/* Shared pictures (dma-bufs) must be complete when the fence signals, and waits must end. Threads with a device each submit fills of many sizes, wait, and pause for
 * 0-3 ms, so that the renderer falls asleep in between; memory comes and goes. Usage: shared-wait [seconds [threads]]  (exit 0 = pass) */
#define _GNU_SOURCE
#include <fcntl.h>
#include <linux/udmabuf.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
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
#define N 3
static void *run(void *a) {
   T *t = a; uint32_t s = 7 + (t - st) * 7919, w = 1024, h = 768; float pr = 1; VkDevice dev; VkQueue q; const char *ex[] = {"VK_KHR_external_memory_fd", "VK_EXT_external_memory_dma_buf", "VK_EXT_image_drm_format_modifier", "VK_EXT_queue_family_foreign"};
   VkDeviceQueueCreateInfo qc = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &pr}; VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc, .enabledExtensionCount = 4, .ppEnabledExtensionNames = ex};
   CK(vkCreateDevice(pd, &dc, 0, &dev)); vkGetDeviceQueue(dev, 0, 0, &q); VkCommandPool pool; VkCommandPoolCreateInfo pc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT}; CK(vkCreateCommandPool(dev, &pc, 0, &pool));
   VkCommandBuffer cb[2]; VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, 0, 2}; CK(vkAllocateCommandBuffers(dev, &ca, cb)); VkFence f; VkFenceCreateInfo fc = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; CK(vkCreateFence(dev, &fc, 0, &f));
   VkBuffer b; VkDeviceMemory bm; uint32_t *bp; buffer(dev, 32 << 20, &b, &bm, &bp); VkImage img[N]; VkDeviceMemory mem[N]; uint32_t *p[N]; size_t size = w * h * 4;
   for (int i = 0; i < N; i++) { int mfd = memfd_create("t", MFD_ALLOW_SEALING), ufd = open("/dev/udmabuf", O_RDWR); if (mfd < 0 || ufd < 0 || ftruncate(mfd, size) || fcntl(mfd, F_ADD_SEALS, F_SEAL_SHRINK)) { perror("FAIL udmabuf"); _exit(1); }
      p[i] = mmap(0, size, 3, MAP_SHARED, mfd, 0); struct udmabuf_create uc = {mfd, UDMABUF_FLAGS_CLOEXEC, 0, size}; int fd = ioctl(ufd, UDMABUF_CREATE, &uc); if (fd < 0) { perror("FAIL UDMABUF_CREATE"); _exit(1); }
      VkSubresourceLayout pl = {0, 0, w * 4}; VkImageDrmFormatModifierExplicitCreateInfoEXT mod = {VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT, 0, 0, 1, &pl}; VkExternalMemoryImageCreateInfo ext = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, &mod, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
      VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ext, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {w, h, 1}, 1, 1, 1, VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT}; CK(vkCreateImage(dev, &ci, 0, &img[i]));
      VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, img[i], &mr); VkMemoryDedicatedAllocateInfo da = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, 0, img[i]}; VkImportMemoryFdInfoKHR im = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, &da, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, fd};
      VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &im, mr.size, 0}; CK(vkAllocateMemory(dev, &ma, 0, &mem[i])); CK(vkBindImageMemory(dev, img[i], mem[i], 0)); }
   for (int i = 0; now() < end; i++) {
      uint32_t c = rnd(&s); int k = i % N; VkCommandBufferBeginInfo bg = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
      CK(vkBeginCommandBuffer(cb[0], &bg)); for (int j = 0; j < 6; j++) vkCmdFillBuffer(cb[0], b, 0, (1u << 20) << rnd(&s) % 6, c); CK(vkEndCommandBuffer(cb[0]));
      CK(vkBeginCommandBuffer(cb[1], &bg)); VkImageMemoryBarrier br = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT, .image = img[k], .subresourceRange = {1, 0, 1, 0, 1}};
      vkCmdPipelineBarrier(cb[1], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &br); VkClearColorValue cv = {{(c & 255) / 255.f, (c >> 8 & 255) / 255.f, (c >> 16 & 255) / 255.f, (c >> 24) / 255.f}}; vkCmdClearColorImage(cb[1], img[k], VK_IMAGE_LAYOUT_GENERAL, &cv, 1, &br.subresourceRange);
      br.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; br.dstAccessMask = 0; br.srcQueueFamilyIndex = 0; br.dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT; vkCmdPipelineBarrier(cb[1], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &br); CK(vkEndCommandBuffer(cb[1]));
      VkSubmitInfo si[2] = {{VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb[0]}, {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb[1]}};
      t->since = now(); CK(vkQueueSubmit(q, 1, &si[0], 0)); if (i % 5 == 2) usleep(rnd(&s) % 1500); CK(vkQueueSubmit(q, 1, &si[1], f)); CK(vkWaitForFences(dev, 1, &f, 1, UINT64_MAX)); t->since = 0; CK(vkResetFences(dev, 1, &f));
      long wrong = 0; for (size_t j = 0; j < size / 4; j += 61) wrong += p[k][j] != c; if (wrong) early++; t->rounds++; if (i & 1) usleep(rnd(&s) % 3000); }
   CK(vkDeviceWaitIdle(dev)); return 0; }
int main(int c, char **v) {
   setvbuf(stdout, 0, _IONBF, 0); double secs = c > 1 ? atof(v[1]) : 10; int n = c > 2 ? atoi(v[2]) : 4; pthread_t th[16]; VkInstance in; uint32_t k = 1;
   VkApplicationInfo ai = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1}; VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai}; CK(vkCreateInstance(&ic, 0, &in));
   if (vkEnumeratePhysicalDevices(in, &k, &pd) < 0 || !k) return 1; vkGetPhysicalDeviceMemoryProperties(pd, &mp); end = now() + secs; for (int i = 0; i < n; i++) pthread_create(&th[i], 0, run, &st[i]);
   while (now() < end + 1) { usleep(200000); for (int i = 0; i < n; i++) { double s = st[i].since; if (s && now() - s > 3) { printf("FAIL thread %d: stuck for %.1f s in round %ld\n", i, now() - s, (long)st[i].rounds); bad = 1; } } if (bad) { sleep(4); _exit(1); } }
   long r = 0; for (int i = 0; i < n; i++) pthread_join(th[i], 0), r += st[i].rounds; printf("%s   %ld rounds in %.0f s, %d threads; %ld pictures incomplete\n", early ? "FAIL" : "ok", r, secs, n, (long)early); return 0; }
