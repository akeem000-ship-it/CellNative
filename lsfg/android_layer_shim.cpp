// CellNative: the entry points Android's Vulkan loader needs to find a layer that an app
// ships in its own native-library folder (libVkLayer*.so). They describe Lossless Scaling's
// frame-generation layer and forward to lsfg-vk (liblsfg-vk.so, MIT), which does the work.
// Copyright (c) 2026 CellNative contributors. MIT License.
#include <vulkan/vulkan.h>
#include <cstring>

extern "C" PFN_vkVoidFunction layer_vkGetInstanceProcAddr(VkInstance, const char*);
extern "C" PFN_vkVoidFunction layer_vkGetDeviceProcAddr(VkDevice, const char*);

#define EXPORT extern "C" __attribute__((visibility("default")))

static const char kName[] = "VK_LAYER_LS_frame_generation";

static VkResult props(uint32_t* count, VkLayerProperties* out)
{
    if (!out) { *count = 1; return VK_SUCCESS; }
    if (*count < 1) return VK_INCOMPLETE;
    VkLayerProperties p{};
    std::strncpy(p.layerName, kName, sizeof p.layerName - 1);
    p.specVersion = VK_MAKE_API_VERSION(0, 1, 3, 0);
    p.implementationVersion = 1;
    std::strncpy(p.description, "Lossless Scaling frame generation (lsfg-vk)", sizeof p.description - 1);
    out[0] = p;
    *count = 1;
    return VK_SUCCESS;
}

static VkResult no_exts(const char* layer, uint32_t* count, VkExtensionProperties*)
{
    if (!layer || std::strcmp(layer, kName) != 0) return VK_ERROR_LAYER_NOT_PRESENT;
    *count = 0;
    return VK_SUCCESS;
}

EXPORT VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(uint32_t* c, VkLayerProperties* p) { return props(c, p); }
EXPORT VkResult VKAPI_CALL vkEnumerateDeviceLayerProperties(VkPhysicalDevice, uint32_t* c, VkLayerProperties* p)
{ return props(c, p); }
EXPORT VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(const char* l, uint32_t* c, VkExtensionProperties* p)
{ return no_exts(l, c, p); }
EXPORT VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice, const char* l, uint32_t* c,
                                                                VkExtensionProperties* p)
{ return no_exts(l, c, p); }

EXPORT PFN_vkVoidFunction VKAPI_CALL VK_LAYER_LS_frame_generationGetInstanceProcAddr(VkInstance i, const char* n)
{ return layer_vkGetInstanceProcAddr(i, n); }
EXPORT PFN_vkVoidFunction VKAPI_CALL VK_LAYER_LS_frame_generationGetDeviceProcAddr(VkDevice d, const char* n)
{ return layer_vkGetDeviceProcAddr(d, n); }
EXPORT PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance i, const char* n)
{ return layer_vkGetInstanceProcAddr(i, n); }
EXPORT PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice d, const char* n)
{ return layer_vkGetDeviceProcAddr(d, n); }
