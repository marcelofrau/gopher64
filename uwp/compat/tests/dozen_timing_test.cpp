#include <volk.h>
#include "../dozen_timing.h"
#include <cassert>
#include <thread>

#ifdef NDEBUG
#error This test requires assertions.
#endif

static void delay() {
    const auto start = G64Video::ticks();
    while (G64Video::ticks() == start) {}
}

static VkResult VKAPI_CALL wait_mock(VkDevice, uint32_t count, const VkFence *, VkBool32 all, uint64_t timeout) {
    assert(count == 2 && all && (timeout == 0 || timeout == 17));
    delay();
    return VK_TIMEOUT;
}

static VkResult VKAPI_CALL present_mock(VkQueue, const VkPresentInfoKHR *) {
    delay();
    return VK_ERROR_OUT_OF_DATE_KHR;
}

static VkResult VKAPI_CALL semaphore_mock(VkDevice, const VkSemaphoreWaitInfo *, uint64_t timeout) {
    assert(timeout == UINT64_MAX);
    delay();
    return VK_SUCCESS;
}

static VkResult VKAPI_CALL acquire_mock(VkDevice, VkSwapchainKHR, uint64_t, VkSemaphore, VkFence, uint32_t *idx) {
    delay();
    *idx = 2;
    return VK_SUBOPTIMAL_KHR;
}

static VkResult VKAPI_CALL image_mock(VkDevice, const VkImageCreateInfo *, const VkAllocationCallbacks *, VkImage *) {
    delay();
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}

static VkResult VKAPI_CALL swap_mock(VkDevice, const VkSwapchainCreateInfoKHR *, const VkAllocationCallbacks *, VkSwapchainKHR *) {
    return VK_SUCCESS;
}

static PFN_vkVoidFunction VKAPI_CALL device_mock(VkDevice, const char *name) {
    if (!strcmp(name, "vkWaitForFences")) return reinterpret_cast<PFN_vkVoidFunction>(wait_mock);
    if (!strcmp(name, "vkWaitSemaphores")) return reinterpret_cast<PFN_vkVoidFunction>(semaphore_mock);
    if (!strcmp(name, "vkAcquireNextImageKHR")) return reinterpret_cast<PFN_vkVoidFunction>(acquire_mock);
    if (!strcmp(name, "vkQueuePresentKHR")) return reinterpret_cast<PFN_vkVoidFunction>(present_mock);
    if (!strcmp(name, "vkCreateImage")) return reinterpret_cast<PFN_vkVoidFunction>(image_mock);
    if (!strcmp(name, "vkCreateSwapchainKHR")) return reinterpret_cast<PFN_vkVoidFunction>(swap_mock);
    return nullptr;
}

static PFN_vkVoidFunction VKAPI_CALL instance_mock(VkInstance, const char *name) {
    return !strcmp(name, "vkGetDeviceProcAddr") ? reinterpret_cast<PFN_vkVoidFunction>(device_mock) : nullptr;
}

int main() {
    G64Video::Cadence cadence;
    for (unsigned i = 0; i < 8; ++i) cadence.add(i % 2 ? 9 : 24, (i / 2) % 2);
    assert(cadence.long_short == 4 && cadence.changes == 3 && cadence.max_change_ms == 33);
    cadence.add(33, 1);
    cadence.add(17, 0);
    assert(cadence.max_change_ms == 59 && cadence.long_short == 4);
    using namespace G64Video;
    instance_proc = instance_mock;
    volkInitializeCustom(get_instance);
    volkLoadInstance(VK_NULL_HANDLE);
    VolkDeviceTable table{};
    volkLoadDeviceTable(&table, VK_NULL_HANDLE);
    assert(table.vkBindImageMemory == nullptr);
    VkSwapchainCreateInfoKHR info{};
    info.presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
    assert(table.vkCreateSwapchainKHR(nullptr, &info, nullptr, nullptr) == VK_SUCCESS);
    assert(present_mode == 1);
    {
        Scope cmd(Commands);
        assert(table.vkWaitForFences(nullptr, 2, nullptr, true, 0) == VK_TIMEOUT);
        assert(current.waits[Commands] == 0);
        assert(table.vkWaitForFences(nullptr, 2, nullptr, true, 17) == VK_TIMEOUT);
        assert(current.waits[Commands] > 0);
        Scope vi(Scanout);
        assert(table.vkWaitSemaphores(nullptr, nullptr, UINT64_MAX) == VK_SUCCESS);
        assert(current.waits[Scanout] > 0);
        assert(table.vkCreateImage(nullptr, nullptr, nullptr, nullptr) == VK_ERROR_OUT_OF_DEVICE_MEMORY);
        assert(current.images == 1 && current.image_ticks > 0);
    }
    assert(stage == Other);
    { BeginInterval timer(current.input); delay(); }
    assert(current.input == 0);
    {
        Scope begin(Begin);
        BeginInterval timer(current.input);
        delay();
        timer.finish();
        const auto first = current.input;
        timer.finish();
        assert(first > 0 && current.input == first);
    }
    std::thread worker([&] {
        assert(table.vkWaitForFences(nullptr, 2, nullptr, true, 17) == VK_TIMEOUT);
        assert(current.waits[Commands] == 0 && current.images == 0);
    });
    worker.join();
    uint32_t index = 0;
    assert(table.vkAcquireNextImageKHR(nullptr, nullptr, 0, nullptr, nullptr, &index) == VK_SUBOPTIMAL_KHR);
    assert(index == 2 && current.acquire > 0);
    assert(table.vkQueuePresentKHR(nullptr, nullptr) == VK_ERROR_OUT_OF_DATE_KHR && current.present > 0);
}
