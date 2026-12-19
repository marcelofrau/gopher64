#pragma once
#include "device.hpp"
#include "video_timing.h"

namespace G64Video {
enum Pass { AA, Divot, Fetch, Scale, PassCount };

// Only the emulator thread renders VI. Keep Granite handles until rdp_close, before WSI teardown.
struct ViCache {
    struct Slot {
        Vulkan::ImageHandle image;
        unsigned width = 0, height = 0, layers = 0;
    } slots[3][PassCount];
    unsigned used = 0;
};
inline ViCache vi_cache;

inline Vulkan::ImageHandle scale_target(Vulkan::Device &device, const Vulkan::ImageCreateInfo &info,
                                        const Vulkan::ImageHandle &previous, bool eligible) {
    const auto context = device.get_current_frame_context();
    if (!eligible || stage != Scanout || device.get_num_frame_contexts() != 3 || context >= 3 ||
        (vi_cache.used & (1u << Scale))) return device.create_image(info);
    vi_cache.used |= 1u << Scale;
    auto &slot = vi_cache.slots[context][Scale];
    const auto compatible = [&](const Vulkan::ImageCreateInfo &desc) {
        return desc.width == info.width && desc.height == info.height && desc.width <= 640 && desc.height <= 576 &&
               desc.format == VK_FORMAT_R8G8B8A8_UNORM && desc.misc == Vulkan::IMAGE_MISC_MUTABLE_SRGB_BIT &&
               desc.usage == (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) &&
               desc.layers == 1 && desc.levels == 1 && desc.samples == VK_SAMPLE_COUNT_1_BIT &&
               desc.type == VK_IMAGE_TYPE_2D && desc.depth == 1 && desc.domain == Vulkan::ImageDomain::Physical &&
               desc.initial_layout == VK_IMAGE_LAYOUT_UNDEFINED && desc.layout == Vulkan::ImageLayout::Optimal &&
               !(desc.flags & ~VkImageCreateFlags(VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT)) && !desc.pnext &&
               !desc.memory_aliases && !desc.ycbcr_conversion && !desc.swizzle.r && !desc.swizzle.g &&
               !desc.swizzle.b && !desc.swizzle.a;
    };
    // Retire the previous output with its last reader (this frame), never with its producer.
    auto retired = std::move(slot.image);
    if (!compatible(info)) return device.create_image(info);
    if (previous && compatible(previous->get_create_info())) slot.image = previous;
    if (retired && retired.get() != previous.get() && compatible(retired->get_create_info())) {
        ++current.reused;
        return retired;
    }
    return device.create_image(info);
}

inline Vulkan::ImageHandle target(Vulkan::Device &device, const Vulkan::ImageCreateInfo &info, Pass pass) {
    const auto context = device.get_current_frame_context();
    const unsigned bit = 1u << pass;
    if (stage != Scanout || device.get_num_frame_contexts() != 3 || context >= 3 || (vi_cache.used & bit))
        return device.create_image(info);
    vi_cache.used |= bit;
    auto &slot = vi_cache.slots[context][pass];
    // Fetch is written by compute and sampled by graphics. Frame retirement covers both queues.
    const bool fetch = pass == Fetch;
    const Vulkan::ImageMiscFlags misc = fetch ? (Vulkan::IMAGE_MISC_CONCURRENT_QUEUE_GRAPHICS_BIT |
                                                 Vulkan::IMAGE_MISC_CONCURRENT_QUEUE_ASYNC_COMPUTE_BIT)
                                              : Vulkan::IMAGE_MISC_FORCE_ARRAY_BIT;
    const VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT |
                                    (fetch ? VK_IMAGE_USAGE_STORAGE_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    // Three contexts, up to five RGBA8 layers per context, at most 45 MiB of pixel data.
    if (info.format != VK_FORMAT_R8G8B8A8_UINT || info.width > 1024 || info.height > 768 ||
        !info.layers || info.layers > (fetch ? 1u : 2u) || info.misc != misc || info.usage != usage ||
        info.initial_layout != VK_IMAGE_LAYOUT_UNDEFINED || info.flags || info.pnext ||
        info.domain != Vulkan::ImageDomain::Physical ||
        info.layout != (fetch ? Vulkan::ImageLayout::General : Vulkan::ImageLayout::Optimal) ||
        info.samples != VK_SAMPLE_COUNT_1_BIT || info.levels != 1 || info.type != VK_IMAGE_TYPE_2D ||
        info.depth != 1 || info.memory_aliases || info.num_memory_aliases || info.ycbcr_conversion ||
        info.swizzle.r || info.swizzle.g || info.swizzle.b || info.swizzle.a) {
        slot = {};
        return device.create_image(info);
    }
    if (slot.image && slot.width == info.width && slot.height == info.height && slot.layers == info.layers) {
        ++current.reused;
        return slot.image;
    }
    slot = {device.create_image(info), info.width, info.height, info.layers};
    return slot.image;
}
} // namespace G64Video
