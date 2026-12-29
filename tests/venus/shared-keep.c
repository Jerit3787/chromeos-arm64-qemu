/* A shared picture (dma-buf) that is acquired once, drawn many times and never released, as Android's ANGLE does with a WebGL canvas. Every drawing must be in
 * the dma-buf when its fence signals. Once a program has released a picture, only its releases may write the dma-buf (no needless copies). (exit 0 = pass) */
#define _GNU_SOURCE
#include <fcntl.h>
#include <linux/udmabuf.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#define CK(x) do { VkResult r_ = (x); if (r_) { printf("FAIL line %d: %s = %d\n", __LINE__, #x, r_); exit(1); } } while (0)
#define W 642
#define H 401
#define PITCH 2624
static VkDevice dev; static VkQueue q; static VkPhysicalDeviceMemoryProperties mp; static VkCommandPool pool; static VkFence fence; static int bad; static uint32_t *p; static size_t size = (PITCH * H + 4095) & ~4095;
static PFN_vkCmdBeginRenderingKHR BeginRendering; static PFN_vkCmdEndRenderingKHR EndRendering;
static const VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
static VkDeviceMemory memory(VkMemoryRequirements mr, uint32_t want, const void *next) { uint32_t t = 0; while (!((mr.memoryTypeBits >> t & 1) && (mp.memoryTypes[t].propertyFlags & want) == want)) t++;
   VkMemoryAllocateInfo a = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, next, mr.size, t}; VkDeviceMemory m; CK(vkAllocateMemory(dev, &a, 0, &m)); return m; }
static VkImage shared(void) {
   int mfd = memfd_create("t", MFD_ALLOW_SEALING), ufd = open("/dev/udmabuf", O_RDWR); if (mfd < 0 || ufd < 0 || ftruncate(mfd, size) || fcntl(mfd, F_ADD_SEALS, F_SEAL_SHRINK)) { perror("FAIL udmabuf"); exit(1); }
   p = mmap(0, size, 3, MAP_SHARED, mfd, 0); struct udmabuf_create uc = {mfd, UDMABUF_FLAGS_CLOEXEC, 0, size}; int fd = ioctl(ufd, UDMABUF_CREATE, &uc); if (fd < 0) { perror("FAIL UDMABUF_CREATE"); exit(1); } close(ufd);
   VkSubresourceLayout pl = {0, 0, PITCH}; VkImageDrmFormatModifierExplicitCreateInfoEXT mod = {VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT, 0, 0, 1, &pl}; VkExternalMemoryImageCreateInfo ext = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, &mod, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
   VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ext, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {W, H, 1}, 1, 1, 1, VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
   VkImage im; CK(vkCreateImage(dev, &ci, 0, &im)); VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, im, &mr); VkMemoryDedicatedAllocateInfo da = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, 0, im};
   VkImportMemoryFdInfoKHR in = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, &da, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, fd}; CK(vkBindImageMemory(dev, im, memory(mr, 0, &in), 0)); return im; }
static VkImage plain(int samples) { VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, 0, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {W, H, 1}, 1, 1, samples, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT};
   VkImage im; CK(vkCreateImage(dev, &ci, 0, &im)); VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, im, &mr); CK(vkBindImageMemory(dev, im, memory(mr, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0), 0)); return im; }
static VkImageView view(VkImage im) { VkImageViewCreateInfo i = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, 0, 0, im, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {0}, range}; VkImageView v; CK(vkCreateImageView(dev, &i, 0, &v)); return v; }
static void barrier(VkCommandBuffer c, VkImage im, uint32_t from, uint32_t to, VkImageLayout old) { VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, old, VK_IMAGE_LAYOUT_GENERAL, from, to, im, range};
   vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b); }
static VkClearColorValue color(uint32_t c) { return (VkClearColorValue){{(c & 255) / 255.f, (c >> 8 & 255) / 255.f, (c >> 16 & 255) / 255.f, (c >> 24) / 255.f}}; }
static void submit(VkCommandBuffer c, int late) { VkSubmitInfo s = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &c}; CK(vkQueueSubmit(q, 1, &s, late ? 0 : fence)); if (late) CK(vkQueueSubmit(q, 0, 0, fence)); /* as Google's renderer does */
   CK(vkWaitForFences(dev, 1, &fence, 1, 5000000000ull)); CK(vkResetFences(dev, 1, &fence)); }
static long wrong(uint32_t c) { long n = 0; for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) n += p[y * (PITCH / 4) + x] != c; return n; }
static void check(const char *way, const char *what, uint32_t c) { long n = wrong(c); if (n) bad = 1; printf("%s %s, %s", n ? "FAIL" : "ok  ", way, what); if (n) printf(": %ld of %d pixels wrong, first %08x, expected %08x", n, W * H, p[0], c); puts(""); }
static VkCommandBuffer alloc(VkCommandBufferLevel l) { VkCommandBufferAllocateInfo a = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, l, 1}; VkCommandBuffer c; CK(vkAllocateCommandBuffers(dev, &a, &c)); return c; }

enum { CLEAR, COPY, BLIT, UPLOAD, PASS, RESOLVE, DYNAMIC, SECONDARY, WAYS };
static const char *names[] = {"clear", "copy", "blit", "upload", "render pass", "render pass with resolve (WebGL)", "dynamic rendering", "secondary command buffer"};
static VkImage src, ms; static VkBuffer buf; static uint32_t *bp; static VkCommandBuffer sec;
static void draw(VkCommandBuffer c, int way, VkImage im, VkRenderPass rp, VkFramebuffer fb, VkImageView v, uint32_t col) {
   VkClearColorValue cv = color(col); VkImageSubresourceLayers l = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
   if (way == CLEAR) vkCmdClearColorImage(c, im, VK_IMAGE_LAYOUT_GENERAL, &cv, 1, &range);
   if (way == COPY || way == BLIT) { barrier(c, src, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED); vkCmdClearColorImage(c, src, VK_IMAGE_LAYOUT_GENERAL, &cv, 1, &range); barrier(c, src, 0, 0, VK_IMAGE_LAYOUT_GENERAL); }
   if (way == COPY) { VkImageCopy r = {l, {0}, l, {0}, {W, H, 1}}; vkCmdCopyImage(c, src, VK_IMAGE_LAYOUT_GENERAL, im, VK_IMAGE_LAYOUT_GENERAL, 1, &r); }
   if (way == BLIT) { VkImageBlit r = {l, {{0}, {W, H, 1}}, l, {{0}, {W, H, 1}}}; vkCmdBlitImage(c, src, VK_IMAGE_LAYOUT_GENERAL, im, VK_IMAGE_LAYOUT_GENERAL, 1, &r, VK_FILTER_NEAREST); }
   if (way == UPLOAD) { for (int i = 0; i < W * H; i++) bp[i] = col; VkBufferImageCopy r = {0, 0, 0, l, {0}, {W, H, 1}}; vkCmdCopyBufferToImage(c, buf, im, VK_IMAGE_LAYOUT_GENERAL, 1, &r); }
   if (way == PASS || way == RESOLVE) { VkClearValue k[2] = {{.color = cv}}; VkRenderPassBeginInfo b = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, 0, rp, fb, {{0}, {W, H}}, 1, k}; vkCmdBeginRenderPass(c, &b, 0); vkCmdEndRenderPass(c); }
   if (way == DYNAMIC) { VkRenderingAttachmentInfo a = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = v, .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue = {.color = cv}}; VkRenderingInfo i = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0}, {W, H}}, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &a}; BeginRendering(c, &i); EndRendering(c); }
   if (way == SECONDARY) { VkCommandBufferInheritanceInfo ih = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO}; VkCommandBufferBeginInfo b = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .pInheritanceInfo = &ih}; CK(vkBeginCommandBuffer(sec, &b)); vkCmdClearColorImage(sec, im, VK_IMAGE_LAYOUT_GENERAL, &cv, 1, &range); CK(vkEndCommandBuffer(sec)); vkCmdExecuteCommands(c, 1, &sec); }
}
int main(void) {
   setvbuf(stdout, 0, _IONBF, 0); VkInstance in; VkPhysicalDevice pd; uint32_t n = 1; VkApplicationInfo ai = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3}; VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai};
   CK(vkCreateInstance(&ic, 0, &in)); if (vkEnumeratePhysicalDevices(in, &n, &pd) < 0 || !n) { puts("FAIL no device"); return 1; } vkGetPhysicalDeviceMemoryProperties(pd, &mp); float pr = 1; const char *ex[] = {"VK_KHR_external_memory_fd", "VK_EXT_external_memory_dma_buf", "VK_EXT_image_drm_format_modifier", "VK_EXT_queue_family_foreign"};
   VkPhysicalDeviceDynamicRenderingFeatures dr = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES, .dynamicRendering = 1}; VkDeviceQueueCreateInfo qc = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &pr}; VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &dr, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc, .enabledExtensionCount = 4, .ppEnabledExtensionNames = ex};
   CK(vkCreateDevice(pd, &dc, 0, &dev)); vkGetDeviceQueue(dev, 0, 0, &q); BeginRendering = (void *)vkGetDeviceProcAddr(dev, "vkCmdBeginRendering"); EndRendering = (void *)vkGetDeviceProcAddr(dev, "vkCmdEndRendering");
   VkCommandPoolCreateInfo pc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT}; CK(vkCreateCommandPool(dev, &pc, 0, &pool)); VkFenceCreateInfo fc = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; CK(vkCreateFence(dev, &fc, 0, &fence));
   src = plain(1); ms = plain(4); VkImageView msv = view(ms); sec = alloc(VK_COMMAND_BUFFER_LEVEL_SECONDARY); VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = W * H * 4, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT}; CK(vkCreateBuffer(dev, &bi, 0, &buf));
   VkMemoryRequirements mr; vkGetBufferMemoryRequirements(dev, buf, &mr); VkDeviceMemory bm = memory(mr, 6, 0); CK(vkBindBufferMemory(dev, buf, bm, 0)); CK(vkMapMemory(dev, bm, 0, VK_WHOLE_SIZE, 0, (void **)&bp));
   static const uint32_t col[] = {0xff0000ff, 0xff00ff00, 0xffff0000}; static const char *nth[] = {"first drawing", "second, not acquired again", "third, fence in a submit of its own"}; VkCommandBufferBeginInfo bg = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
   for (int way = 0; way < WAYS; way++) {
      VkImage im = shared(); VkImageView v = view(im); VkRenderPass rp = 0; VkFramebuffer fb = 0; VkCommandBuffer c = alloc(VK_COMMAND_BUFFER_LEVEL_PRIMARY); for (size_t i = 0; i < size / 4; i++) p[i] = 0x11223344;
      if (way == PASS || way == RESOLVE) { int r = way == RESOLVE; VkAttachmentDescription at[2] = {{0, VK_FORMAT_R8G8B8A8_UNORM, r ? 4 : 1, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, 2, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL}, {0, VK_FORMAT_R8G8B8A8_UNORM, 1, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE, 2, 1, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL}};
         VkAttachmentReference a0 = {0, VK_IMAGE_LAYOUT_GENERAL}, a1 = {1, VK_IMAGE_LAYOUT_GENERAL}; VkSubpassDescription sp = {.colorAttachmentCount = 1, .pColorAttachments = &a0, .pResolveAttachments = r ? &a1 : 0}; VkRenderPassCreateInfo ri = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1 + r, .pAttachments = at, .subpassCount = 1, .pSubpasses = &sp}; CK(vkCreateRenderPass(dev, &ri, 0, &rp));
         VkImageView vs[2] = {r ? msv : v, v}; VkFramebufferCreateInfo fi = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, 0, 0, rp, 1 + r, vs, W, H, 1}; CK(vkCreateFramebuffer(dev, &fi, 0, &fb)); }
      for (int k = 0; k < 3; k++) { CK(vkBeginCommandBuffer(c, &bg)); if (!k) barrier(c, im, VK_QUEUE_FAMILY_FOREIGN_EXT, 0, VK_IMAGE_LAYOUT_GENERAL); draw(c, way, im, rp, fb, v, col[k]); CK(vkEndCommandBuffer(c)); submit(c, k == 2); check(names[way], nth[k], col[k]); }
      if (way == PASS) { for (size_t i = 0; i < size / 4; i++) p[i] = 0; submit(c, 0); check(names[way], "same command buffer again", col[2]); }
      // From here on this picture is released properly
      CK(vkBeginCommandBuffer(c, &bg)); draw(c, way, im, rp, fb, v, 0xff112233); barrier(c, im, 0, VK_QUEUE_FAMILY_FOREIGN_EXT, VK_IMAGE_LAYOUT_GENERAL); CK(vkEndCommandBuffer(c)); submit(c, 0); check(names[way], "released", 0xff112233);
      CK(vkBeginCommandBuffer(c, &bg)); barrier(c, im, VK_QUEUE_FAMILY_FOREIGN_EXT, 0, VK_IMAGE_LAYOUT_GENERAL); draw(c, way, im, rp, fb, v, 0xff445566); CK(vkEndCommandBuffer(c)); submit(c, 0); check(names[way], "half-drawn picture stays private", 0xff112233);
      CK(vkBeginCommandBuffer(c, &bg)); barrier(c, im, 0, VK_QUEUE_FAMILY_FOREIGN_EXT, VK_IMAGE_LAYOUT_GENERAL); CK(vkEndCommandBuffer(c)); submit(c, 0); check(names[way], "released again", 0xff445566);
   }
   puts(bad ? "FAILED" : "all passed"); return bad; }
