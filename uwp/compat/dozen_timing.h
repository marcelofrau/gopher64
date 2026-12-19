#pragma once
#include "video_timing.h"
#include <windows.h>
#include <vulkan/vulkan.h>
#include <cstring>

namespace G64Video {
// Volk loads one device table per context. Bind only stable entry points from the packaged ICD.
inline PFN_vkGetInstanceProcAddr instance_proc;
inline PFN_vkGetDeviceProcAddr device_proc;
inline PFN_vkWaitForFences fences;
inline PFN_vkWaitSemaphores semaphores;
inline PFN_vkAcquireNextImageKHR acquire;
inline PFN_vkQueuePresentKHR present;
inline PFN_vkCreateSwapchainKHR swapchain;
inline PFN_vkCreateImage create_image;
inline PFN_vkBindImageMemory bind_image;
inline PFN_vkBindImageMemory2 bind_images;
inline PFN_vkCmdDispatchIndirect dispatch_indirect;

inline void VKAPI_CALL indirect(VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset) {
    ++current.indirect;
    dispatch_indirect(cmd, buffer, offset);
}

template<class F, class... Args>
inline VkResult timed(uint64_t &total, F call, Args... args) {
    const auto start = ticks();
    const auto result = call(args...);
    total += ticks() - start;
    return result;
}

inline VkResult VKAPI_CALL wait_fences(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t timeout) {
    if (!timeout || stage == Other) return fences(d, n, f, all, timeout);
    return timed(current.waits[stage], fences, d, n, f, all, timeout);
}
inline VkResult VKAPI_CALL wait_semaphores(VkDevice d, const VkSemaphoreWaitInfo *info, uint64_t timeout) {
    if (!timeout || stage == Other) return semaphores(d, info, timeout);
    return timed(current.waits[stage], semaphores, d, info, timeout);
}
inline VkResult VKAPI_CALL acquire_next(VkDevice d, VkSwapchainKHR s, uint64_t timeout, VkSemaphore sem,
                                        VkFence fence, uint32_t *index) {
    return timed(current.acquire, acquire, d, s, timeout, sem, fence, index);
}
inline VkResult VKAPI_CALL queue_present(VkQueue q, const VkPresentInfoKHR *info) {
    return timed(current.present, present, q, info);
}
inline VkResult VKAPI_CALL create_swapchain(VkDevice d, const VkSwapchainCreateInfoKHR *info,
                                            const VkAllocationCallbacks *alloc, VkSwapchainKHR *out) {
    const auto result = swapchain(d, info, alloc, out);
    if (result == VK_SUCCESS) present_mode = int(info->presentMode);
    return result;
}
inline VkResult VKAPI_CALL create(VkDevice d, const VkImageCreateInfo *info, const VkAllocationCallbacks *a, VkImage *out) {
    if (stage != Scanout) return create_image(d, info, a, out);
    ++current.images;
    return timed(current.image_ticks, create_image, d, info, a, out);
}
inline VkResult VKAPI_CALL bind(VkDevice d, VkImage image, VkDeviceMemory memory, VkDeviceSize offset) {
    if (stage != Scanout) return bind_image(d, image, memory, offset);
    return timed(current.image_ticks, bind_image, d, image, memory, offset);
}
inline VkResult VKAPI_CALL bind_many(VkDevice d, uint32_t n, const VkBindImageMemoryInfo *info) {
    if (stage != Scanout) return bind_images(d, n, info);
    return timed(current.image_ticks, bind_images, d, n, info);
}

template<class F>
inline PFN_vkVoidFunction wrap(PFN_vkVoidFunction proc, F &original, F replacement) {
    if (!proc) return nullptr;
    if (!original) original = reinterpret_cast<F>(proc);
    return reinterpret_cast<F>(proc) == original ? reinterpret_cast<PFN_vkVoidFunction>(replacement) : proc;
}

inline PFN_vkVoidFunction VKAPI_CALL get_device(VkDevice device, const char *name) {
    auto proc = device_proc(device, name);
    if (!std::strcmp(name, "vkCmdDispatchIndirect")) return wrap(proc, dispatch_indirect, indirect);
    if (!std::strcmp(name, "vkWaitForFences")) return wrap(proc, fences, wait_fences);
    if (!std::strcmp(name, "vkWaitSemaphores")) return wrap(proc, semaphores, wait_semaphores);
    if (!std::strcmp(name, "vkAcquireNextImageKHR")) return wrap(proc, acquire, acquire_next);
    if (!std::strcmp(name, "vkQueuePresentKHR")) return wrap(proc, present, queue_present);
    if (!std::strcmp(name, "vkCreateSwapchainKHR")) return wrap(proc, swapchain, create_swapchain);
    if (!std::strcmp(name, "vkCreateImage")) return wrap(proc, create_image, create);
    if (!std::strcmp(name, "vkBindImageMemory")) return wrap(proc, bind_image, bind);
    if (!std::strcmp(name, "vkBindImageMemory2")) return wrap(proc, bind_images, bind_many);
    return proc;
}

inline PFN_vkVoidFunction VKAPI_CALL get_instance(VkInstance instance, const char *name) {
    auto proc = instance_proc(instance, name);
    return !std::strcmp(name, "vkGetDeviceProcAddr") ? wrap(proc, device_proc, get_device) : proc;
}
} // namespace G64Video
