#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>
#include "vert.h"
#include "frag.h"
#define CK(x) do { VkResult r_ = (x); if (r_) { printf("FAIL line %d: %s = %d\n", __LINE__, #x, r_); return 1; } } while (0)
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static VkPhysicalDevice pd; static VkDevice dev;
static uint32_t mt(uint32_t bits, VkMemoryPropertyFlags want) { VkPhysicalDeviceMemoryProperties m; vkGetPhysicalDeviceMemoryProperties(pd, &m);
   for (uint32_t i = 0; i < m.memoryTypeCount; i++) if ((bits >> i & 1) && (m.memoryTypes[i].propertyFlags & want) == want) return i; return ~0u; }
int main(int c, char **v) {
   int draws = c > 1 ? atoi(v[1]) : 100, frames = c > 2 ? atoi(v[2]) : 20; uint32_t W = 2560, H = 1600;
   setvbuf(stdout, 0, _IONBF, 0);
   VkApplicationInfo ai = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
   VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai}; VkInstance in; CK(vkCreateInstance(&ic, 0, &in));
   uint32_t n = 1; VkResult er = vkEnumeratePhysicalDevices(in, &n, &pd); if (er < 0 || !n) { printf("no device (%d)\n", er); return 1; }
   VkPhysicalDeviceProperties pr; vkGetPhysicalDeviceProperties(pd, &pr); printf("device %s, api %u.%u.%u, type %d\n", pr.deviceName, pr.apiVersion >> 22, pr.apiVersion >> 12 & 1023, pr.apiVersion & 4095, pr.deviceType);
   uint32_t ne = 0; vkEnumerateDeviceExtensionProperties(pd, 0, &ne, 0); VkExtensionProperties *e = calloc(ne, sizeof *e); vkEnumerateDeviceExtensionProperties(pd, 0, &ne, e); printf("%u extensions\n", ne);
   const char *need[] = {"VK_KHR_external_memory_fd", "VK_EXT_external_memory_dma_buf", "VK_EXT_image_drm_format_modifier", "VK_EXT_queue_family_foreign", "VK_KHR_external_semaphore_fd", "VK_KHR_external_fence_fd", "VK_KHR_timeline_semaphore", "VK_KHR_dynamic_rendering", "VK_EXT_transform_feedback", "VK_EXT_custom_border_color", "VK_EXT_provoking_vertex", "VK_EXT_line_rasterization", "VK_KHR_swapchain"};
   for (unsigned k = 0; k < sizeof need / sizeof *need; k++) { int h = 0; for (uint32_t i = 0; i < ne; i++) h |= !strcmp(e[i].extensionName, need[k]); printf("  %s %s\n", h ? "yes" : "NO ", need[k]); }
   if (getenv("ALLEXT")) for (uint32_t i = 0; i < ne; i++) printf("   %s\n", e[i].extensionName);
   VkPhysicalDeviceFeatures f; vkGetPhysicalDeviceFeatures(pd, &f); printf("  etc2 %d astc %d bc %d geometry %d independentBlend %d\n", f.textureCompressionETC2, f.textureCompressionASTC_LDR, f.textureCompressionBC, f.geometryShader, f.independentBlend);
   if (draws == 0) return 0;
   float pq = 1; VkDeviceQueueCreateInfo qc = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &pq}; VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc};
   CK(vkCreateDevice(pd, &dc, 0, &dev)); VkQueue q; vkGetDeviceQueue(dev, 0, 0, &q); printf("device created\n");
   VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {W, H, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = 1, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
   VkImage img; CK(vkCreateImage(dev, &ii, 0, &img)); VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, img, &mr);
   VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)}; VkDeviceMemory im; CK(vkAllocateMemory(dev, &ma, 0, &im)); CK(vkBindImageMemory(dev, img, im, 0));
   VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = W * H * 4, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT}; VkBuffer buf; CK(vkCreateBuffer(dev, &bi, 0, &buf)); vkGetBufferMemoryRequirements(dev, buf, &mr);
   ma.allocationSize = mr.size; ma.memoryTypeIndex = mt(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT); VkDeviceMemory bm; CK(vkAllocateMemory(dev, &ma, 0, &bm)); CK(vkBindBufferMemory(dev, buf, bm, 0));
   uint32_t *px; CK(vkMapMemory(dev, bm, 0, VK_WHOLE_SIZE, 0, (void **)&px)); memset(px, 0x55, W * H * 4); printf("memory mapped\n");
   VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = ii.format, .subresourceRange = {1, 0, 1, 0, 1}}; VkImageView iv; CK(vkCreateImageView(dev, &vi, 0, &iv));
   VkAttachmentDescription ad = {0, ii.format, 1, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, 2, 1, 0, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL}; VkAttachmentReference ar = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}; VkSubpassDescription sd = {.colorAttachmentCount = 1, .pColorAttachments = &ar};
   VkSubpassDependency dep = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT};
   VkRenderPassCreateInfo rc = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ad, .subpassCount = 1, .pSubpasses = &sd, .dependencyCount = 1, .pDependencies = &dep}; VkRenderPass rp; CK(vkCreateRenderPass(dev, &rc, 0, &rp));
   VkFramebufferCreateInfo fi = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1, .pAttachments = &iv, .width = W, .height = H, .layers = 1}; VkFramebuffer fb; CK(vkCreateFramebuffer(dev, &fi, 0, &fb));
   VkShaderModuleCreateInfo sv = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof vert, .pCode = vert}, sf = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof frag, .pCode = frag}; VkShaderModule mv, mf; CK(vkCreateShaderModule(dev, &sv, 0, &mv)); CK(vkCreateShaderModule(dev, &sf, 0, &mf));
   VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = mv, .pName = "main"}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = mf, .pName = "main"}};
   VkPipelineVertexInputStateCreateInfo vs = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO}; VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
   VkViewport vp = {0, 0, W, H, 0, 1}; VkRect2D sc = {{0, 0}, {W, H}}; VkPipelineViewportStateCreateInfo vps = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, 0, 0, 1, &vp, 1, &sc}; VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
   VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1};
   /* blending keeps the driver from skipping hidden layers */
   VkPipelineColorBlendAttachmentState ba = {1, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, 0, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, 0, 15}; VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba};
   VkPipelineLayoutCreateInfo lc = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; VkPipelineLayout pl; CK(vkCreatePipelineLayout(dev, &lc, 0, &pl));
   VkGraphicsPipelineCreateInfo gp = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vs, .pInputAssemblyState = &ia, .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = pl, .renderPass = rp}; VkPipeline pip; CK(vkCreateGraphicsPipelines(dev, 0, 1, &gp, 0, &pip)); printf("pipeline built\n");
   VkCommandPoolCreateInfo pc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; VkCommandPool pool; CK(vkCreateCommandPool(dev, &pc, 0, &pool)); VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 1}; VkCommandBuffer cmd; CK(vkAllocateCommandBuffers(dev, &ca, &cmd));
   VkCommandBufferBeginInfo bg = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; CK(vkBeginCommandBuffer(cmd, &bg)); VkClearValue cl = {{{0, 0, 0, 1}}}; VkRenderPassBeginInfo rb = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, 0, rp, fb, sc, 1, &cl};
   vkCmdBeginRenderPass(cmd, &rb, 0); vkCmdBindPipeline(cmd, 0, pip); for (int i = 0; i < draws; i++) vkCmdDraw(cmd, 3, 1, 0, 0); vkCmdEndRenderPass(cmd);
   VkBufferImageCopy cp = {.imageSubresource = {1, 0, 0, 1}, .imageExtent = {W, H, 1}}; vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &cp); CK(vkEndCommandBuffer(cmd));
   VkFenceCreateInfo fc = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; VkFence fe; CK(vkCreateFence(dev, &fc, 0, &fe)); VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
   double t0 = 0; for (int i = 0; i <= frames; i++) { if (i == 1) t0 = now(); CK(vkQueueSubmit(q, 1, &si, fe)); CK(vkWaitForFences(dev, 1, &fe, 1, 10000000000ull)); CK(vkResetFences(dev, 1, &fe)); }
   double t = now() - t0; size_t bad = 0; for (size_t i = 0; i < (size_t)W * H; i++) bad += px[i] != 0xffcc6633;
   printf("%s: %zu of %u pixels wrong, first %08x\n", bad ? "PICTURE BAD" : "PICTURE OK", bad, W * H, px[0]);
   if (frames) printf("%dx%d, %d layers: %.2f ms per frame\n", W, H, draws, t * 1000 / frames); return bad != 0; }
