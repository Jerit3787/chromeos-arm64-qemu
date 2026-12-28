/* A thread that uses the driver, destroys the last instance and ends, as the render server's ring threads do for
 * Android's apps. The Vulkan loader unloads the driver with the instance; the thread's cleanup must not need it.
 * Needs only libvulkan.so.1: cc -o thread-exit thread-exit.c -ldl -lpthread */
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>
#define CHECK(x) do { int r = (x); if (r) { printf("FAIL line %d: %d\n", __LINE__, r); exit(1); } } while (0)
static PFN_vkGetInstanceProcAddr gip;
#define I(i, n) PFN_##n n = (PFN_##n)gip(i, #n)
static int loaded(void) { char l[512]; int n = 0; FILE *f = fopen("/proc/self/maps", "r"); while (fgets(l, sizeof l, f)) n += !!strstr(l, "vulkan_virtio"); fclose(f); return n > 0; }
static void *ring(void *arg) {
   VkInstance in; VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; I(0, vkCreateInstance); CHECK(vkCreateInstance(&ic, 0, &in));
   I(in, vkEnumeratePhysicalDevices); I(in, vkGetPhysicalDeviceProperties); I(in, vkDestroyInstance);
   uint32_t n = 1; VkPhysicalDevice pd; CHECK(vkEnumeratePhysicalDevices(in, &n, &pd) < 0 || !n); VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(pd, &p);
   float pr = 1; VkDeviceQueueCreateInfo qc = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &pr}; VkDevice dev; I(in, vkCreateDevice);
   VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc}; CHECK(vkCreateDevice(pd, &dc, 0, &dev));
   I(in, vkCreateCommandPool); I(in, vkDestroyCommandPool); I(in, vkDestroyDevice); /* the command pool makes the driver's per-thread data */
   VkCommandPool cp; VkCommandPoolCreateInfo pc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; CHECK(vkCreateCommandPool(dev, &pc, 0, &cp)); vkDestroyCommandPool(dev, cp, 0); vkDestroyDevice(dev, 0);
   int before = loaded(); vkDestroyInstance(in, 0); if (!arg) { printf("%s; driver loaded: %d, after vkDestroyInstance: %d\n", p.deviceName, before, loaded()); fflush(stdout); } return 0;
}
int main(void) {
   void *l = dlopen("libvulkan.so.1", RTLD_NOW); if (!l) { puts(dlerror()); return 1; } gip = (PFN_vkGetInstanceProcAddr)dlsym(l, "vkGetInstanceProcAddr");
   for (long i = 0; i < 5; i++) { pthread_t t; pthread_create(&t, 0, ring, (void *)i); pthread_join(t, 0); }
   puts("ok: 5 threads ended"); return 0;
}
