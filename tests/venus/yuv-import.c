/* Vulkan must sample NV12 and YV12 dma-bufs (video frames), converting the colors, each time they are acquired.
 * Asks what Android's Venus driver asks first; it refuses a buffer whose plane count differs from the driver's.
 * Usage: yuv-import   (exit 0 = all pass). Needs /dev/udmabuf. */
#define _GNU_SOURCE
#include <vulkan/vulkan.h>
#include <fcntl.h>
#include <linux/udmabuf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "yuv.h"
#define CK(x) do { VkResult r_ = (x); if (r_) { printf("  line %d: %.60s = %d\n", __LINE__, #x, r_); return 1; } } while (0)
static VkPhysicalDevice pd; static VkDevice dev; static VkQueue q; static VkCommandPool pool;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static uint32_t mtype(uint32_t bits, VkMemoryPropertyFlags want) { VkPhysicalDeviceMemoryProperties m; vkGetPhysicalDeviceMemoryProperties(pd, &m);
   for (uint32_t i = 0; i < m.memoryTypeCount; i++) if ((bits >> i & 1) && (m.memoryTypes[i].propertyFlags & want) == want) return i; return 0; }

static int query(VkFormat f, uint32_t planes, VkFormatFeatureFlags *feat) {
   VkDrmFormatModifierPropertiesEXT p[8] = {0}; VkDrmFormatModifierPropertiesListEXT l = {VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT, 0, 8, p};
   VkFormatProperties2 fp = {VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, &l}; vkGetPhysicalDeviceFormatProperties2(pd, f, &fp);
   int found = 0; for (uint32_t i = 0; i < l.drmFormatModifierCount; i++) if (!p[i].drmFormatModifier) { found = 1; *feat = p[i].drmFormatModifierTilingFeatures;
      if (p[i].drmFormatModifierPlaneCount != planes) { printf("  driver says %u planes instead of %u\n", p[i].drmFormatModifierPlaneCount, planes); return 1; } }
   if (!found) { printf("  linear images are not supported\n"); return 1; }
   if (!(*feat & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) || !(*feat & (VK_FORMAT_FEATURE_MIDPOINT_CHROMA_SAMPLES_BIT | VK_FORMAT_FEATURE_COSITED_CHROMA_SAMPLES_BIT)) || (*feat & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)) { printf("  features %x\n", *feat); return 1; }
   VkPhysicalDeviceImageDrmFormatModifierInfoEXT mi = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT};
   VkPhysicalDeviceExternalImageFormatInfo ei = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO, &mi, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
   VkPhysicalDeviceImageFormatInfo2 ii = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &ei, f, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT, VK_IMAGE_USAGE_SAMPLED_BIT};
   VkSamplerYcbcrConversionImageFormatProperties yp = {VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_IMAGE_FORMAT_PROPERTIES}; VkExternalImageFormatProperties ep = {VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES, &yp};
   VkImageFormatProperties2 ip = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, &ep}; CK(vkGetPhysicalDeviceImageFormatProperties2(pd, &ii, &ip));
   if (!(ep.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT)) { printf("  not importable\n"); return 1; }
   return 0;
}

/* pad: bytes before the first plane and between planes, as other allocators have */
static int test(int yv12, uint32_t w, uint32_t h, uint32_t align, uint32_t pad, double *ms) {
   VkFormat f = yv12 ? VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM : VK_FORMAT_G8_B8R8_2PLANE_420_UNORM; uint32_t n = yv12 ? 3 : 2; VkFormatFeatureFlags feat = 0;
   if (query(f, n, &feat)) return 1;
   /* Vulkan's planes are Y, U, V; YV12 has V first in memory */
   uint32_t cw = (w + 1) / 2, ch = (h + 1) / 2, s0 = (w + align - 1) / align * align, s1 = yv12 ? (s0 / 2 + 15) & ~15u : (s0 + 1) & ~1u, o0 = pad, c0 = o0 + s0 * h + pad, c1 = c0 + s1 * ch + pad;
   uint32_t off[3] = {o0, yv12 ? c1 : c0, c0}, st[3] = {s0, s1, s1}, end = yv12 ? c1 + s1 * ch : c0 + s1 * ch;
   size_t size = (end + 4095ul) & ~4095ul; int mfd = memfd_create("t", MFD_ALLOW_SEALING), ufd = open("/dev/udmabuf", O_RDWR);
   if (mfd < 0 || ufd < 0 || ftruncate(mfd, size) || fcntl(mfd, F_ADD_SEALS, F_SEAL_SHRINK)) { perror("  udmabuf"); return 1; }
   uint8_t *p = mmap(0, size, 3, MAP_SHARED, mfd, 0); struct udmabuf_create uc = {mfd, UDMABUF_FLAGS_CLOEXEC, 0, size}; int fd = ioctl(ufd, UDMABUF_CREATE, &uc); if (fd < 0) { perror("  UDMABUF_CREATE"); return 1; }
   VkSubresourceLayout pl[3]; memset(pl, 0, sizeof pl); for (uint32_t i = 0; i < n; i++) pl[i].offset = off[i], pl[i].rowPitch = st[i];
   VkImageDrmFormatModifierExplicitCreateInfoEXT mod = {VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT, 0, 0, n, pl}; VkExternalMemoryImageCreateInfo ext = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, &mod, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
   VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ext, 0, VK_IMAGE_TYPE_2D, f, {w, h, 1}, 1, 1, 1, VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT, VK_IMAGE_USAGE_SAMPLED_BIT};
   VkImage img; CK(vkCreateImage(dev, &ci, 0, &img)); VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, img, &mr); if (mr.size > size) { printf("  buffer %zu < required %llu\n", size, (unsigned long long)mr.size); return 1; }
   for (uint32_t i = 0; i < n; i++) { VkImageSubresource sr = {VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT << i}; VkSubresourceLayout l; vkGetImageSubresourceLayout(dev, img, &sr, &l); if (l.offset != off[i] || l.rowPitch != st[i]) { printf("  plane %u: offset %llu pitch %llu\n", i, (unsigned long long)l.offset, (unsigned long long)l.rowPitch); return 1; } }
   VkMemoryDedicatedAllocateInfo da = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, 0, img}; VkImportMemoryFdInfoKHR im = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, &da, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, fd};
   VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &im, mr.size, 0}; VkDeviceMemory mem, bm; CK(vkAllocateMemory(dev, &ma, 0, &mem)); CK(vkBindImageMemory(dev, img, mem, 0));
   VkSamplerYcbcrConversionCreateInfo yc = {VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_CREATE_INFO, 0, f, VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_601, VK_SAMPLER_YCBCR_RANGE_ITU_NARROW, .xChromaOffset = feat & VK_FORMAT_FEATURE_MIDPOINT_CHROMA_SAMPLES_BIT ? VK_CHROMA_LOCATION_MIDPOINT : VK_CHROMA_LOCATION_COSITED_EVEN, .chromaFilter = VK_FILTER_NEAREST}; yc.yChromaOffset = yc.xChromaOffset;
   VkSamplerYcbcrConversion conv; CK(vkCreateSamplerYcbcrConversion(dev, &yc, 0, &conv)); VkSamplerYcbcrConversionInfo yi = {VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO, 0, conv};
   VkSamplerCreateInfo si = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, &yi, .addressModeU = 2, .addressModeV = 2, .addressModeW = 2}; VkSampler smp; CK(vkCreateSampler(dev, &si, 0, &smp));
   VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, &yi, 0, img, VK_IMAGE_VIEW_TYPE_2D, f, .subresourceRange = {1, 0, 1, 0, 1}}; VkImageView view; CK(vkCreateImageView(dev, &vi, 0, &view));
   VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = w * h * 4, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT}; VkBuffer buf; CK(vkCreateBuffer(dev, &bi, 0, &buf)); vkGetBufferMemoryRequirements(dev, buf, &mr);
   VkMemoryAllocateInfo ba = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, mr.size, mtype(mr.memoryTypeBits, 6)}; CK(vkAllocateMemory(dev, &ba, 0, &bm)); CK(vkBindBufferMemory(dev, buf, bm, 0)); uint8_t *out; CK(vkMapMemory(dev, bm, 0, VK_WHOLE_SIZE, 0, (void **)&out));
   VkDescriptorSetLayoutBinding lb[2] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, &smp}, {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT}};
   VkDescriptorSetLayoutCreateInfo dl = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = lb}; VkDescriptorSetLayout sl; CK(vkCreateDescriptorSetLayout(dev, &dl, 0, &sl));
   VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 8}; VkPipelineLayoutCreateInfo lc = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &sl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr}; VkPipelineLayout lay; CK(vkCreatePipelineLayout(dev, &lc, 0, &lay));
   VkShaderModuleCreateInfo sm = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof yuv, .pCode = yuv}; VkShaderModule mod_; CK(vkCreateShaderModule(dev, &sm, 0, &mod_));
   VkComputePipelineCreateInfo pc = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = mod_, .pName = "main"}, .layout = lay}; VkPipeline pip; CK(vkCreateComputePipelines(dev, 0, 1, &pc, 0, &pip));
   VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}}; VkDescriptorPoolCreateInfo dp = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = ps}; VkDescriptorPool dpool; CK(vkCreateDescriptorPool(dev, &dp, 0, &dpool));
   VkDescriptorSetAllocateInfo dsa = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, dpool, 1, &sl}; VkDescriptorSet ds; CK(vkAllocateDescriptorSets(dev, &dsa, &ds));
   VkDescriptorImageInfo di = {smp, view, VK_IMAGE_LAYOUT_GENERAL}; VkDescriptorBufferInfo db = {buf, 0, VK_WHOLE_SIZE};
   VkWriteDescriptorSet wr[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &di}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, ds, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0, &db}}; vkUpdateDescriptorSets(dev, 2, wr, 0, 0);
   int bad = 0; double t = 0;
   for (int r = 0; r < 3; r++) {
      memset(p, 0x33 * r, size);
      for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) p[off[0] + y * st[0] + x] = 40 + (x / 4 * 3 + y / 4 * 5 + r * 60) % 180;
      for (uint32_t y = 0; y < ch; y++) for (uint32_t x = 0; x < cw; x++) { uint8_t u = 90 + x * 60 / cw + r * 20, v = 100 + y * 80 / ch - r * 20; if (yv12) p[off[1] + y * s1 + x] = u, p[off[2] + y * s1 + x] = v; else p[off[1] + y * s1 + 2 * x] = u, p[off[1] + y * s1 + 2 * x + 1] = v; }
      memset(out, 0, w * h * 4); double t0 = now(); VkCommandBuffer cb; VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, 0, 1}; CK(vkAllocateCommandBuffers(dev, &ca, &cb)); VkCommandBufferBeginInfo bg = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; CK(vkBeginCommandBuffer(cb, &bg));
      VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = 0, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_GENERAL, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT, .dstQueueFamilyIndex = 0, .image = img, .subresourceRange = {1, 0, 1, 0, 1}};
      vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b); vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pip); vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, lay, 0, 1, &ds, 0, 0);
      uint32_t k[2] = {w, h}; vkCmdPushConstants(cb, lay, VK_SHADER_STAGE_COMPUTE_BIT, 0, 8, k); vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1);
      b.srcAccessMask = 0; b.srcQueueFamilyIndex = 0; b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT; vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b);
      uint8_t *copy = malloc(size); memcpy(copy, p, size);
      CK(vkEndCommandBuffer(cb)); VkSubmitInfo su = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb}; CK(vkQueueSubmit(q, 1, &su, 0)); CK(vkQueueWaitIdle(q)); t = now() - t0; vkFreeCommandBuffers(dev, pool, 1, &cb);
      if (memcmp(copy, p, size)) { size_t i = 0; while (copy[i] == p[i]) i++; printf("  round %d: the buffer changed at byte %zu\n", r, i); bad = 1; } free(copy);
      double sum = 0, worst = 0; for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) { double Y = 1.164 * (p[off[0] + y * st[0] + x] - 16), U = (yv12 ? p[off[1] + y / 2 * s1 + x / 2] : p[off[1] + y / 2 * s1 + x / 2 * 2]) - 128., V = (yv12 ? p[off[2] + y / 2 * s1 + x / 2] : p[off[1] + y / 2 * s1 + x / 2 * 2 + 1]) - 128., c[3] = {Y + 1.596 * V, Y - .392 * U - .813 * V, Y + 2.017 * U};
         for (int j = 0; j < 3; j++) { double e = c[j] < 0 ? 0 : c[j] > 255 ? 255 : c[j]; e -= out[(y * w + x) * 4 + j]; if (e < 0) e = -e; sum += e; if (e > worst) worst = e; } }
      sum /= 3. * w * h; if (sum > 1 || worst > 4) { printf("  round %d: average error %.2f, worst %.0f\n", r, sum, worst); bad = 1; }
   }
   *ms = t; vkDestroyPipeline(dev, pip, 0); vkDestroyShaderModule(dev, mod_, 0); vkDestroyPipelineLayout(dev, lay, 0); vkDestroyDescriptorPool(dev, dpool, 0); vkDestroyDescriptorSetLayout(dev, sl, 0); vkDestroyImageView(dev, view, 0); vkDestroySampler(dev, smp, 0); vkDestroySamplerYcbcrConversion(dev, conv, 0);
   vkDestroyBuffer(dev, buf, 0); vkFreeMemory(dev, bm, 0); vkDestroyImage(dev, img, 0); vkFreeMemory(dev, mem, 0); munmap(p, size); close(mfd); close(ufd); return bad;
}

int main(void) {
   setvbuf(stdout, 0, _IONBF, 0); VkApplicationInfo ai = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1}; VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai}; VkInstance in; CK(vkCreateInstance(&ic, 0, &in));
   uint32_t n = 1; if (vkEnumeratePhysicalDevices(in, &n, &pd) < 0 || !n) { printf("no device\n"); return 1; } VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(pd, &pr); printf("%s\n", pr.deviceName);
   float one = 1; VkDeviceQueueCreateInfo qc = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &one}; const char *ex[] = {"VK_KHR_external_memory_fd", "VK_EXT_external_memory_dma_buf", "VK_EXT_image_drm_format_modifier", "VK_EXT_queue_family_foreign", "VK_KHR_image_format_list"};
   VkPhysicalDeviceSamplerYcbcrConversionFeatures yf = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES, 0, 1}; VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &yf, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc, .enabledExtensionCount = 5, .ppEnabledExtensionNames = ex}; CK(vkCreateDevice(pd, &dc, 0, &dev)); vkGetDeviceQueue(dev, 0, 0, &q);
   VkCommandPoolCreateInfo pc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; CK(vkCreateCommandPool(dev, &pc, 0, &pool));
   static const uint32_t c[][4] = {{640, 368, 1, 0}, {854, 480, 32, 0}, {1920, 1080, 1, 0}, {1920, 1080, 64, 4096}, {176, 144, 32, 0}, {322, 242, 32, 64}, {3840, 2160, 1, 0}};
   int bad = 0; for (int y = 0; y < 2; y++) for (unsigned i = 0; i < sizeof c / sizeof *c; i++) { double ms = 0; int b = test(y, c[i][0], c[i][1], c[i][2], c[i][3], &ms); printf("%s %s %ux%u, align %u, pad %u: %.1f ms\n", b ? "FAIL" : "ok  ", y ? "YV12" : "NV12", c[i][0], c[i][1], c[i][2], c[i][3], ms); bad += b; }
   printf("%d of 14 failed\n", bad); return bad != 0;
}
