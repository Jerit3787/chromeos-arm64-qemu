// lazy-msaa.c: the multisampled pictures behind ANGLE's EXT_multisampled_render_to_texture, which WebGL in Android's web view uses.
// If there is any lazily allocated memory type, ANGLE insists on it for them (initImplicitMultisampledRenderToTexture in vk_helpers.cpp), and
// fails if the picture can't use it. MoltenVK has such a type, but not for pictures with INPUT_ATTACHMENT. Ads then stayed blank.
#include <stdio.h>
#include <vulkan/vulkan.h>
#define CHECK(x) do { VkResult r = (x); if (r) { printf("FAIL %s: %d\n", #x, r); return 1; } } while (0)

int main(void) {
    VkInstance inst; VkPhysicalDevice pd; VkDevice dev; uint32_t n = 1; int bad = 0;
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
    CHECK(vkCreateInstance(&(VkInstanceCreateInfo){VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app}, 0, &inst));
    VkResult r = vkEnumeratePhysicalDevices(inst, &n, &pd); if (r < 0 || !n) { printf("FAIL no device: %d\n", r); return 1; }
    float prio = 1; VkDeviceQueueCreateInfo q = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio};
    CHECK(vkCreateDevice(pd, &(VkDeviceCreateInfo){VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &q}, 0, &dev));
    VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pd, &p); VkPhysicalDeviceMemoryProperties m; vkGetPhysicalDeviceMemoryProperties(pd, &m);
    VkMemoryPropertyFlags lazy = 0; printf("%s, memory types:", p.deviceName);
    for (uint32_t i = 0; i < m.memoryTypeCount; i++) { printf(" 0x%x", m.memoryTypes[i].propertyFlags); lazy |= m.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT; }
    puts("");

    const VkImageUsageFlags color = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, ds = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, in = VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    const struct { const char *name; VkFormat f; VkImageUsageFlags u; } t[] = {
        {"color", VK_FORMAT_R8G8B8A8_UNORM, color | in}, {"color, not read", VK_FORMAT_R8G8B8A8_UNORM, color},
        {"depth", VK_FORMAT_D32_SFLOAT_S8_UINT, ds}, {"depth, read", VK_FORMAT_D32_SFLOAT_S8_UINT, ds | in}};
    for (unsigned i = 0; i < sizeof t / sizeof *t; i++) {
        VkImage img; VkDeviceMemory mem; VkMemoryRequirements req; uint32_t k;
        VkImageCreateInfo c = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = t[i].f, .extent = {592, 1024, 1}, .mipLevels = 1,
            .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_4_BIT, .usage = t[i].u | (lazy ? VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT : 0)};
        CHECK(vkCreateImage(dev, &c, 0, &img)); vkGetImageMemoryRequirements(dev, img, &req);
        VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | lazy;
        for (k = 0; k < m.memoryTypeCount; k++) if (req.memoryTypeBits >> k & 1 && (m.memoryTypes[k].propertyFlags & want) == want) break;
        if (req.memoryTypeBits >> m.memoryTypeCount) { printf("FAIL %s: names memory types that don't exist (0x%x)\n", t[i].name, req.memoryTypeBits); bad = 1; }
        if (k == m.memoryTypeCount) { printf("FAIL %s: no memory type with 0x%x, it takes 0x%x\n", t[i].name, want, req.memoryTypeBits); bad = 1; }
        else {
            r = vkAllocateMemory(dev, &(VkMemoryAllocateInfo){VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = k}, 0, &mem);
            if (!r) { r = vkBindImageMemory(dev, img, mem, 0); vkDeviceWaitIdle(dev); }
            printf("%s %s: type %u, %llu bytes, result %d\n", r ? "FAIL" : "ok  ", t[i].name, k, (unsigned long long)req.size, r); bad |= !!r;
            vkDestroyImage(dev, img, 0); if (!r) vkFreeMemory(dev, mem, 0);
        }
    }
    vkDestroyDevice(dev, 0); vkDestroyInstance(inst, 0); return bad;
}
