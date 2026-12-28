/* Lavapipe must accept, and render safely into, a linear dma-buf that has no padding rows below the image.
 * Android's gralloc allocates page_align(stride * height); Lavapipe used to ask for height rounded up to 4
 * rows, so Venus refused every window whose height is not a multiple of 4.
 * On a virtio-gpu guest it also checks that finished rendering reaches the host: the host GPU samples its own
 * copy of a virtio-gpu buffer, so without a transfer Android windows stay black.
 * Usage: dmabuf-height   (exit 0 = all pass). Needs /dev/udmabuf. */
#define _GNU_SOURCE
#include <vulkan/vulkan.h>
#include <fcntl.h>
#include <linux/udmabuf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "vert.h"
#include "frag.h"

#define CK(x) do { VkResult r_ = (x); if (r_) { printf("  %s:%d %s = %d\n", __FILE__, __LINE__, #x, r_); return 1; } } while (0)
static VkInstance inst; static VkPhysicalDevice pd; static VkDevice dev; static VkQueue q; static VkCommandPool pool;
static VkPipeline pipe_; static VkPipelineLayout lay;

static int make_image(uint32_t w, uint32_t h, uint32_t stride, VkImage *img, VkMemoryRequirements *mr) {
   VkSubresourceLayout pl = {.rowPitch = stride};
   VkImageDrmFormatModifierExplicitCreateInfoEXT mod = {VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT,
      .drmFormatModifier = 0, .drmFormatModifierPlaneCount = 1, .pPlaneLayouts = &pl};
   VkExternalMemoryImageCreateInfo ext = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, &mod,
      VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
   VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ext, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM,
      {w, h, 1}, 1, 1, 1, VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
   CK(vkCreateImage(dev, &ci, 0, img));
   vkGetImageMemoryRequirements(dev, *img, mr);
   return 0;
}

/* External images change hands through queue family ownership transfers; Venus copies on them. */
static void transfer(VkCommandBuffer cb, VkImage img, uint32_t from, uint32_t to) {
   VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
      .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
      .srcQueueFamilyIndex = from, .dstQueueFamilyIndex = to, .image = img, .subresourceRange = {1, 0, 1, 0, 1}};
   vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b);
}
static void give_back(VkCommandBuffer cb, VkImage img) { transfer(cb, img, 0, VK_QUEUE_FAMILY_FOREIGN_EXT); }

static int draw(VkImage img, uint32_t w, uint32_t h) {
   VkImageView view; VkCommandBuffer cb;
   VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
      .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {1, 0, 1, 0, 1}};
   CK(vkCreateImageView(dev, &vi, 0, &view));
   VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, 0, 1};
   CK(vkAllocateCommandBuffers(dev, &ai, &cb));
   VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
   CK(vkBeginCommandBuffer(cb, &bi));
   VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
      .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = -1, .dstQueueFamilyIndex = -1, .image = img,
      .subresourceRange = {1, 0, 1, 0, 1}};
   vkCmdPipelineBarrier(cb, 1, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b);
   VkRenderingAttachmentInfo at = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view,
      .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
   VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {w, h}}, .layerCount = 1,
      .colorAttachmentCount = 1, .pColorAttachments = &at};
   vkCmdBeginRendering(cb, &ri);
   vkCmdBindPipeline(cb, 0, pipe_);
   VkViewport vp = {0, 0, w, h, 0, 1}; VkRect2D sc = {{0, 0}, {w, h}};
   vkCmdSetViewport(cb, 0, 1, &vp); vkCmdSetScissor(cb, 0, 1, &sc);
   vkCmdDraw(cb, 3, 1, 0, 0);
   vkCmdEndRendering(cb);
   give_back(cb, img);
   CK(vkEndCommandBuffer(cb));
   VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
   CK(vkQueueSubmit(q, 1, &si, 0)); CK(vkQueueWaitIdle(q));
   vkDestroyImageView(dev, view, 0); vkFreeCommandBuffers(dev, pool, 1, &cb);
   return 0;
}

static int one(uint32_t w, uint32_t h) {
   uint32_t stride = (w * 4 + 63) & ~63u;
   size_t size = ((size_t)stride * h + 4095) & ~4095ul, extra = 1 << 16;
   int mfd = memfd_create("t", MFD_ALLOW_SEALING), ufd = open("/dev/udmabuf", O_RDWR);
   if (mfd < 0 || ufd < 0 || ftruncate(mfd, size + extra) || fcntl(mfd, F_ADD_SEALS, F_SEAL_SHRINK)) { perror("udmabuf"); return 1; }
   uint8_t *p = mmap(0, size + extra, 3, MAP_SHARED, mfd, 0); memset(p + size, 0x5a, extra);
   struct udmabuf_create uc = {mfd, UDMABUF_FLAGS_CLOEXEC, 0, size};
   int fd = ioctl(ufd, UDMABUF_CREATE, &uc); if (fd < 0) { perror("UDMABUF_CREATE"); return 1; }
   VkImage img; VkMemoryRequirements mr;
   if (make_image(w, h, stride, &img, &mr)) return 1;
   if (mr.size > size) { printf("  buffer %zu < required %llu: refused\n", size, (unsigned long long)mr.size); return 1; }
   VkImportMemoryFdInfoKHR im = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, 0, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, fd};
   VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &im, mr.size, 0};
   VkDeviceMemory mem; CK(vkAllocateMemory(dev, &ma, 0, &mem)); CK(vkBindImageMemory(dev, img, mem, 0));
   if (draw(img, w, h)) return 1;
   for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
      uint32_t c = *(uint32_t *)(p + (size_t)y * stride + x * 4);
      if (c != 0xffcc6633) { printf("  pixel %u,%u = %08x\n", x, y, c); return 1; } }
   for (size_t i = 0; i < extra; i++) if (p[size + i] != 0x5a) { printf("  wrote past the buffer at +%zu\n", i); return 1; }
   vkDestroyImage(dev, img, 0); vkFreeMemory(dev, mem, 0); munmap(p, size + extra); close(mfd); close(ufd);
   return 0;
}

/* Exported dma-buf memory of exactly the required size must be safe too; plain memory must be refused or safe. */
static int own(uint32_t w, uint32_t h, int export) {
   VkImage img; VkMemoryRequirements mr; if (make_image(w, h, (w * 4 + 63) & ~63u, &img, &mr)) return 1;
   VkExportMemoryAllocateInfo ex = {VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, 0, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
   VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, export ? &ex : 0, mr.size, 0};
   VkDeviceMemory mem; CK(vkAllocateMemory(dev, &ma, 0, &mem));
   VkResult r = vkBindImageMemory(dev, img, mem, 0);
   if (r && export) { printf("  bind = %d\n", r); return 1; }
   int bad = r ? 0 : draw(img, w, h);
   vkDestroyImage(dev, img, 0); vkFreeMemory(dev, mem, 0); return bad;
}

static uint32_t mtype(uint32_t bits, VkMemoryPropertyFlags want) {
   VkPhysicalDeviceMemoryProperties m; vkGetPhysicalDeviceMemoryProperties(pd, &m);
   for (uint32_t i = 0; i < m.memoryTypeCount; i++) if ((bits >> i & 1) && (m.memoryTypes[i].propertyFlags & want) == want) return i;
   return 0;
}

/* The GPU must see what another process wrote into a dma-buf, each time the image is acquired. */
static int read_shared(uint32_t w, uint32_t h) {
   uint32_t stride = (w * 4 + 63) & ~63u; size_t size = ((size_t)stride * h + 4095) & ~4095ul;
   int mfd = memfd_create("t", MFD_ALLOW_SEALING), ufd = open("/dev/udmabuf", O_RDWR);
   if (mfd < 0 || ufd < 0 || ftruncate(mfd, size) || fcntl(mfd, F_ADD_SEALS, F_SEAL_SHRINK)) { perror("udmabuf"); return 1; }
   uint8_t *p = mmap(0, size, 3, MAP_SHARED, mfd, 0);
   struct udmabuf_create uc = {mfd, UDMABUF_FLAGS_CLOEXEC, 0, size};
   int fd = ioctl(ufd, UDMABUF_CREATE, &uc); if (fd < 0) { perror("UDMABUF_CREATE"); return 1; }
   VkImage img; VkMemoryRequirements mr; if (make_image(w, h, stride, &img, &mr)) return 1;
   VkImportMemoryFdInfoKHR im = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, 0, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, fd};
   VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &im, mr.size, 0};
   VkDeviceMemory mem, bm; CK(vkAllocateMemory(dev, &ma, 0, &mem)); CK(vkBindImageMemory(dev, img, mem, 0));
   VkBuffer buf; VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = w * h * 4, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
   CK(vkCreateBuffer(dev, &bi, 0, &buf)); VkMemoryRequirements br; vkGetBufferMemoryRequirements(dev, buf, &br);
   VkMemoryAllocateInfo ba = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, br.size,
      mtype(br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
   CK(vkAllocateMemory(dev, &ba, 0, &bm)); CK(vkBindBufferMemory(dev, buf, bm, 0));
   uint32_t *out; CK(vkMapMemory(dev, bm, 0, VK_WHOLE_SIZE, 0, (void **)&out));
   size_t bad = 0;
   for (uint32_t round = 1; round <= 3 && !bad; round++) {
      for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) *(uint32_t *)(p + (size_t)y * stride + x * 4) = (y << 16 | x) * round;
      VkCommandBuffer cb; VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, 0, 1};
      CK(vkAllocateCommandBuffers(dev, &ai, &cb)); VkCommandBufferBeginInfo bg = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
      CK(vkBeginCommandBuffer(cb, &bg)); transfer(cb, img, VK_QUEUE_FAMILY_FOREIGN_EXT, 0);
      VkBufferImageCopy cp = {.imageSubresource = {1, 0, 0, 1}, .imageExtent = {w, h, 1}};
      vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_GENERAL, buf, 1, &cp); CK(vkEndCommandBuffer(cb));
      VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
      CK(vkQueueSubmit(q, 1, &si, 0)); CK(vkQueueWaitIdle(q));
      for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) bad += out[y * w + x] != (y << 16 | x) * round;
      if (bad) printf("  round %u: %zu of %u pixels wrong\n", round, bad, w * h);
      vkFreeCommandBuffers(dev, pool, 1, &cb);
   }
   vkDestroyBuffer(dev, buf, 0); vkFreeMemory(dev, bm, 0); vkDestroyImage(dev, img, 0); vkFreeMemory(dev, mem, 0);
   munmap(p, size); close(mfd); close(ufd); return bad != 0;
}

/* A program may take a new image with "contents don't matter" and give it back without drawing. The shared buffer
 * then keeps what it had on real GPUs. The spec allows anything, but Android's notifications flashed magenta (what
 * an unwritten Metal texture looks like) when Venus copied its never-written image out. */
static int undrawn(uint32_t w, uint32_t h, int mode) {
   uint32_t stride = (w * 4 + 63) & ~63u; size_t size = ((size_t)stride * h + 4095) & ~4095ul;
   int mfd = memfd_create("t", MFD_ALLOW_SEALING), ufd = open("/dev/udmabuf", O_RDWR);
   if (mfd < 0 || ufd < 0 || ftruncate(mfd, size) || fcntl(mfd, F_ADD_SEALS, F_SEAL_SHRINK)) { perror("udmabuf"); return 1; }
   uint32_t *p = mmap(0, size, 3, MAP_SHARED, mfd, 0); for (size_t i = 0; i < size / 4; i++) p[i] = 0x01000000u + i;
   struct udmabuf_create uc = {mfd, UDMABUF_FLAGS_CLOEXEC, 0, size};
   int fd = ioctl(ufd, UDMABUF_CREATE, &uc); if (fd < 0) { perror("UDMABUF_CREATE"); return 1; }
   VkImage img; VkMemoryRequirements mr; if (make_image(w, h, stride, &img, &mr)) return 1;
   VkImportMemoryFdInfoKHR im = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, 0, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, fd};
   VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &im, mr.size, 0};
   VkDeviceMemory mem; CK(vkAllocateMemory(dev, &ma, 0, &mem)); CK(vkBindImageMemory(dev, img, mem, 0));
   VkImageView view; VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
      .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {1, 0, 1, 0, 1}};
   CK(vkCreateImageView(dev, &vi, 0, &view));
   VkCommandBuffer cb; VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, 0, 1};
   CK(vkAllocateCommandBuffers(dev, &ai, &cb)); VkCommandBufferBeginInfo bg = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
   CK(vkBeginCommandBuffer(cb, &bg));
   uint32_t from = mode == 1 ? VK_QUEUE_FAMILY_IGNORED : VK_QUEUE_FAMILY_FOREIGN_EXT;
   VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
      .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = from, .dstQueueFamilyIndex = mode == 1 ? VK_QUEUE_FAMILY_IGNORED : 0,
      .image = img, .subresourceRange = {1, 0, 1, 0, 1}};
   if (mode == 3) { b.srcQueueFamilyIndex = 0; b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT; } /* straight back */
   vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b);
   if (mode == 2) {
      VkRenderingAttachmentInfo at = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view,
         .imageLayout = VK_IMAGE_LAYOUT_GENERAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
      VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {w, h}}, .layerCount = 1,
         .colorAttachmentCount = 1, .pColorAttachments = &at};
      vkCmdBeginRendering(cb, &ri); vkCmdEndRendering(cb);
   }
   if (mode != 3) give_back(cb, img);
   CK(vkEndCommandBuffer(cb)); VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
   CK(vkQueueSubmit(q, 1, &si, 0)); CK(vkQueueWaitIdle(q));
   size_t bad = 0; for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) { size_t i = (size_t)y * stride / 4 + x; bad += p[i] != 0x01000000u + i; }
   if (bad) printf("  %zu of %u pixels lost, first %08x\n", bad, w * h, p[0]);
   vkFreeCommandBuffers(dev, pool, 1, &cb); vkDestroyImageView(dev, view, 0); vkDestroyImage(dev, img, 0); vkFreeMemory(dev, mem, 0);
   munmap(p, size); close(mfd); close(ufd); return bad != 0;
}

struct vg_create { uint32_t target, format, bind, width, height, depth, array_size, last_level, nr_samples, flags, bo, res, size, stride; };
struct vg_xfer { uint32_t bo, x, y, z, w, h, d, level, offset, stride, layer_stride; };
struct vg_wait { uint32_t bo, flags; };
struct prime { uint32_t handle, flags; int32_t fd; };
static int host_visible(int drm, uint32_t w, uint32_t h) {
   struct vg_create c = {2, 67 /* R8G8B8A8_UNORM */, 2 | 8 | 1 << 20 | 1 << 22, w, h, 1, 1};
   c.size = ((size_t)w * 4 * h + 4095) & ~4095ul;
   if (ioctl(drm, _IOWR('d', 0x44, struct vg_create), &c)) { perror("  create"); return 1; }
   struct prime p = {c.bo, O_CLOEXEC | O_RDWR}; if (ioctl(drm, _IOWR('d', 0x2d, struct prime), &p)) { perror("  export"); return 1; }
   uint32_t *m = mmap(0, c.size, 3, MAP_SHARED, p.fd, 0); if (m == MAP_FAILED) { perror("  mmap"); return 1; }
   memset(m, 0, c.size);
   VkImage img; VkMemoryRequirements mr; if (make_image(w, h, w * 4, &img, &mr)) return 1;
   if (mr.size > c.size) { printf("  refused\n"); return 1; }
   VkImportMemoryFdInfoKHR im = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, 0, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, dup(p.fd)};
   VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &im, mr.size, 0};
   VkDeviceMemory mem; CK(vkAllocateMemory(dev, &ma, 0, &mem)); CK(vkBindImageMemory(dev, img, mem, 0));
   if (draw(img, w, h)) return 1;
   struct vg_wait wt = {c.bo}; ioctl(drm, _IOWR('d', 0x48, struct vg_wait), &wt);
   memset(m, 0, c.size); /* only the host copy is left */
   struct vg_xfer x = {c.bo, 0, 0, 0, w, h, 1};
   if (ioctl(drm, _IOWR('d', 0x46, struct vg_xfer), &x)) { perror("  from_host"); return 1; }
   ioctl(drm, _IOWR('d', 0x48, struct vg_wait), &wt);
   size_t bad = 0; for (size_t i = 0; i < (size_t)w * h; i++) bad += m[i] != 0xffcc6633;
   if (bad) printf("  host copy: %zu of %u pixels wrong, first %08x\n", bad, w * h, m[0]);
   vkDestroyImage(dev, img, 0); vkFreeMemory(dev, mem, 0); munmap(m, c.size); close(p.fd);
   struct { uint32_t h, pad; } gc = {c.bo}; ioctl(drm, _IOW('d', 0x09, gc), &gc);
   return bad != 0;
}

int main(void) {
   setvbuf(stdout, 0, _IONBF, 0);
   VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
   VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
   CK(vkCreateInstance(&ic, 0, &inst)); uint32_t n = 1; vkEnumeratePhysicalDevices(inst, &n, &pd);
   VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(pd, &pp); printf("%s\n", pp.deviceName);
   float pr = 1; VkDeviceQueueCreateInfo qc = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &pr};
   const char *e[] = {"VK_KHR_external_memory_fd", "VK_EXT_external_memory_dma_buf", "VK_EXT_image_drm_format_modifier", "VK_EXT_queue_family_foreign",
      "VK_KHR_dynamic_rendering", "VK_KHR_depth_stencil_resolve", "VK_KHR_create_renderpass2"};
   VkPhysicalDeviceVulkan13Features f = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .dynamicRendering = 1};
   VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc,
      .enabledExtensionCount = 7, .ppEnabledExtensionNames = e};
   CK(vkCreateDevice(pd, &dc, 0, &dev)); vkGetDeviceQueue(dev, 0, 0, &q);
   VkCommandPoolCreateInfo pc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; CK(vkCreateCommandPool(dev, &pc, 0, &pool));
   VkPipelineLayoutCreateInfo lc = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; CK(vkCreatePipelineLayout(dev, &lc, 0, &lay));
   VkShaderModule m[2]; VkShaderModuleCreateInfo sm[2] = {{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, sizeof vert, vert},
      {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, sizeof frag, frag}};
   CK(vkCreateShaderModule(dev, sm, 0, m)); CK(vkCreateShaderModule(dev, sm + 1, 0, m + 1));
   VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = m[0], .pName = "main"},
      {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = m[1], .pName = "main"}};
   VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
   VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
   VkPipelineViewportStateCreateInfo vs = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
   VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
   VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1};
   VkPipelineColorBlendAttachmentState ba = {1, 1, 1, 0, 1, 1, 0, 15}; /* additive: reads the destination */
   VkPipelineColorBlendStateCreateInfo bs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba};
   VkDynamicState ds[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
   VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = ds};
   VkFormat cf = VK_FORMAT_R8G8B8A8_UNORM;
   VkPipelineRenderingCreateInfo rc = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &cf};
   VkGraphicsPipelineCreateInfo gp = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rc, 0, 2, st, &vi, &ia, 0, &vs, &rs, &ms, 0, &bs, &dy, lay};
   CK(vkCreateGraphicsPipelines(dev, 0, 1, &gp, 0, &pipe_));
   static const uint32_t s[][2] = {{1280, 800}, {1280, 1821}, {1280, 1822}, {1280, 1823}, {1280, 1824}, {2560, 911}, {1024, 1023}, {333, 77}};
   int fails = 0;
   for (int i = 0; i < 8; i++) { int r = one(s[i][0], s[i][1]); fails += r; printf("%s import %ux%u\n", r ? "FAIL" : "ok  ", s[i][0], s[i][1]); }
   for (int i = 0; i < 8; i++) { int r = read_shared(s[i][0], s[i][1]); fails += r; printf("%s read %ux%u\n", r ? "FAIL" : "ok  ", s[i][0], s[i][1]); }
   static const char *un[] = {"taken from outside", "taken without a transfer", "empty render pass", "straight back"};
   for (int k = 0; k < 4; k++) for (int i = 0; i < 8; i += 7) { int r = undrawn(s[i][0], s[i][1], k); fails += r;
      printf("%s undrawn, %s %ux%u\n", r ? "FAIL" : "ok  ", un[k], s[i][0], s[i][1]); }
   for (int i = 0; i < 2; i++) for (int k = 1; k < 7; k += 5) { int r = 0; for (int j = 0; j < 20; j++) r |= own(s[k][0], s[k][1], !i);
      fails += r; printf("%s %s %ux%u x20\n", r ? "FAIL" : "ok  ", i ? "plain " : "export", s[k][0], s[k][1]); }
   int drm = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC); char nm[32] = "";
   struct { int32_t v[3]; size_t nl; char *n; size_t dl; char *d; size_t el; char *e; } ver = {.nl = 31, .n = nm};
   if (drm >= 0) ioctl(drm, _IOWR('d', 0x00, ver), &ver);
   if (strcmp(nm, "virtio_gpu")) printf("skip host copy: no virtio-gpu\n");
   else for (int i = 0; i < 8; i++) for (int k = 0; k < 2; k++) { /* twice: handles must survive a free */
      int r = host_visible(drm, s[i][0], s[i][1]); fails += r; printf("%s host copy %ux%u\n", r ? "FAIL" : "ok  ", s[i][0], s[i][1]); }
   printf("%d failed\n", fails); return fails != 0;
}
