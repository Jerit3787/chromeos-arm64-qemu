/* Fences and semaphores exported as sync files must signal only when the work is done, and must be reusable.
 * Android needs this for its windows (VK_ANDROID_native_buffer). Usage: fence-fd  (exit 0 = pass) */
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#define CK(x) do { VkResult r_ = (x); if (r_) { printf("FAIL line %d: %s = %d\n", __LINE__, #x, r_); return 1; } } while (0)
#define SIZE (64u << 20)
int main(void) {
   setvbuf(stdout, 0, _IONBF, 0);
   VkInstance in; VkPhysicalDevice pd; VkDevice dev; VkQueue q; uint32_t n = 1; float pr = 1;
   VkApplicationInfo ai = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
   VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai}; CK(vkCreateInstance(&ic, 0, &in));
   if (vkEnumeratePhysicalDevices(in, &n, &pd) < 0 || !n) return 1;
   VkPhysicalDeviceExternalFenceInfo fi = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_FENCE_INFO, 0, VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT};
   VkExternalFenceProperties fp = {VK_STRUCTURE_TYPE_EXTERNAL_FENCE_PROPERTIES}; vkGetPhysicalDeviceExternalFenceProperties(pd, &fi, &fp);
   if (!(fp.externalFenceFeatures & VK_EXTERNAL_FENCE_FEATURE_EXPORTABLE_BIT)) { printf("FAIL fences cannot be exported\n"); return 1; }
   VkDeviceQueueCreateInfo qc = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &pr};
   const char *ex[] = {"VK_KHR_external_fence_fd", "VK_KHR_external_semaphore_fd"};
   VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc, .enabledExtensionCount = 2, .ppEnabledExtensionNames = ex};
   CK(vkCreateDevice(pd, &dc, 0, &dev)); vkGetDeviceQueue(dev, 0, 0, &q);
   PFN_vkGetFenceFdKHR getFence = (void *)vkGetDeviceProcAddr(dev, "vkGetFenceFdKHR");
   PFN_vkGetSemaphoreFdKHR getSem = (void *)vkGetDeviceProcAddr(dev, "vkGetSemaphoreFdKHR");
   PFN_vkImportSemaphoreFdKHR impSem = (void *)vkGetDeviceProcAddr(dev, "vkImportSemaphoreFdKHR");
   VkBuffer b; VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = SIZE, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT}; CK(vkCreateBuffer(dev, &bi, 0, &b));
   VkMemoryRequirements mr; vkGetBufferMemoryRequirements(dev, b, &mr); VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(pd, &mp);
   uint32_t t = 0; while (!((mr.memoryTypeBits >> t & 1) && (mp.memoryTypes[t].propertyFlags & 6) == 6)) t++;
   VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, mr.size, t}; VkDeviceMemory m; CK(vkAllocateMemory(dev, &ma, 0, &m)); CK(vkBindBufferMemory(dev, b, m, 0));
   volatile uint32_t *px; CK(vkMapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, (void **)&px)); const uint32_t last = SIZE / 4 - 1;
   VkCommandPool pool; VkCommandPoolCreateInfo pc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT}; CK(vkCreateCommandPool(dev, &pc, 0, &pool));
   VkCommandBuffer cb; VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, 0, 1}; CK(vkAllocateCommandBuffers(dev, &ca, &cb));
   VkExportFenceCreateInfo ef = {VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO, 0, VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT}; VkFenceCreateInfo fc = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, &ef}; VkFence f; CK(vkCreateFence(dev, &fc, 0, &f));
   VkExportSemaphoreCreateInfo es = {VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO, 0, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT}; VkSemaphoreCreateInfo sc = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &es}; VkSemaphore s, s2; CK(vkCreateSemaphore(dev, &sc, 0, &s)); CK(vkCreateSemaphore(dev, &sc, 0, &s2));
   int early = 0;
   for (uint32_t i = 1; i <= 200; i++) {
      const int sem = i & 1; VkCommandBufferBeginInfo bg = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; CK(vkBeginCommandBuffer(cb, &bg));
      vkCmdFillBuffer(cb, b, 0, VK_WHOLE_SIZE, i); CK(vkEndCommandBuffer(cb));
      VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb, .signalSemaphoreCount = sem, .pSignalSemaphores = &s};
      CK(vkQueueSubmit(q, 1, &si, sem ? 0 : f)); int fd = -1;
      if (sem) { VkSemaphoreGetFdInfoKHR g = {VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, 0, s, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT}; CK(getSem(dev, &g, &fd)); }
      else { VkFenceGetFdInfoKHR g = {VK_STRUCTURE_TYPE_FENCE_GET_FD_INFO_KHR, 0, f, VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT}; CK(getFence(dev, &g, &fd)); }
      struct pollfd p = {fd, POLLIN}; int r = poll(&p, fd >= 0, 0); early += r == 0;
      if (fd >= 0 && poll(&p, 1, 5000) != 1) { printf("FAIL round %u: sync file never signalled\n", i); return 1; }
      if (px[0] != i || px[last] != i) { printf("FAIL round %u: signalled before the work was done (%u, %u)\n", i, px[0], px[last]); return 1; }
      if (!sem && vkGetFenceStatus(dev, f) != VK_NOT_READY) { printf("FAIL round %u: export did not reset the fence\n", i); return 1; }
      if (sem) { /* and a queue can wait for it */
         VkImportSemaphoreFdInfoKHR im = {VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR, 0, s2, VK_SEMAPHORE_IMPORT_TEMPORARY_BIT, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT, fd}; CK(impSem(dev, &im));
         VkPipelineStageFlags st = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT; VkSubmitInfo w = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &s2, .pWaitDstStageMask = &st}; CK(vkQueueSubmit(q, 1, &w, 0));
      } else if (fd >= 0) close(fd);
      CK(vkQueueWaitIdle(q)); }
   printf("ok   200 exports, %d polled before they signalled\n", early); return 0;
}
