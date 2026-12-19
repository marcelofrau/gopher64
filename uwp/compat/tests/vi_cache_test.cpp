// Offscreen VI parity test against the UWP libraries and the packaged Dozen ICD.
#include "../vi_cache.h"
#include "../dozen_timing.h"
#include "../rdp_environment.h"
#include "rdp_device.hpp"
#include "thread_id.hpp"
#include <chrono>
#include <cstdio>
#include <vector>

// local_size_x=1; outData[gl_WorkGroupID.x] = gl_NumWorkGroups.x.
// A dispatch-only signature cannot supply the latter system value.
static bool check_group_count(Vulkan::Device &dev) {
    constexpr uint32_t code[] = {
        0x07230203,0x10000,0,21,0, 0x20011,1, 0x3000e,0,1,
        0x7000f,5,12,0x6e69616d,0,6,7, 0x60010,12,17,1,1,1,
        0x40047,6,11,26, 0x40047,7,11,24, 0x40047,8,6,4,
        0x30047,9,3, 0x50048,9,0,35,0, 0x40047,11,34,0, 0x40047,11,33,0,
        0x20013,1, 0x30021,2,1, 0x40015,3,32,0, 0x40017,4,3,3,
        0x40020,5,1,4, 0x4003b,5,6,1, 0x4003b,5,7,1, 0x3001d,8,3,
        0x3001e,9,8, 0x40020,10,2,9, 0x4003b,10,11,2, 0x40020,13,2,3,
        0x4002b,3,14,0, 0x50036,1,12,0,2, 0x200f8,15,
        0x4003d,4,16,6, 0x50051,3,17,16,0, 0x60041,13,18,11,14,17,
        0x4003d,4,19,7, 0x50051,3,20,19,0, 0x3003e,18,20, 0x100fd,0x10038
    };
    Vulkan::ResourceLayout layout{};
    layout.sets[0].storage_buffer_mask = 1;
    auto *program = dev.request_program(code, sizeof(code), &layout);
    Vulkan::BufferCreateInfo info{};
    info.domain = Vulkan::BufferDomain::CachedCoherentHostPreferCached;
    info.usage = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    uint32_t args[] = {0, 3, 1, 1};
    info.size = sizeof(args);
    auto indirect = dev.create_buffer(info, args);
    info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    uint32_t zeros[4]{};
    auto output = dev.create_buffer(info, zeros);
    if (!program || !indirect || !output) return false;
    auto cmd = dev.request_command_buffer();
    cmd->set_program(program);
    cmd->set_storage_buffer(0, 0, *output);
    cmd->dispatch_indirect(*indirect, sizeof(uint32_t));
    cmd->barrier(VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                 VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    Vulkan::Fence fence;
    dev.submit(cmd, &fence);
    if (!fence || !fence->wait_timeout(5000000000ull)) return false;
    auto *data = static_cast<const uint32_t *>(dev.map_host_buffer(*output, Vulkan::MEMORY_ACCESS_READ_BIT));
    if (!data) return false;
    std::printf("NumWorkGroups: %u %u %u guard=%u\n", data[0], data[1], data[2], data[3]);
    bool ok = data[0] == 3 && data[1] == 3 && data[2] == 3 && data[3] == 0;
    dev.unmap_host_buffer(*output, Vulkan::MEMORY_ACCESS_READ_BIT);
    return ok;
}

static int check_rdp(Vulkan::Device &dev, RDP::CommandProcessor &proc, std::vector<uint32_t> &ram);
static int check_vi(Vulkan::Device &dev, RDP::CommandProcessor &proc, std::vector<uint32_t> &ram);

static int run(Vulkan::Context &ctx, std::vector<uint8_t> &cache);

int wmain(int argc, wchar_t **argv) {
    if (argc != 3 || !AddDllDirectory(argv[2])) return 1;
    SetEnvironmentVariableA("DZN_DEBUG", "no16bit,nobindless");
    SetEnvironmentVariableA("dzn_enable_8bit_loads_stores", "true");
    SetEnvironmentVariableA("G64_UBERSHADER", "0");
    g64_uwp_disable_subgroup = true;
    auto dll = LoadLibraryExW(argv[1], nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                              LOAD_LIBRARY_SEARCH_USER_DIRS | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) { std::fprintf(stderr, "LoadLibraryExW: %lu\n", GetLastError()); return 2; }
    auto negotiate = reinterpret_cast<VkResult(VKAPI_PTR *)(uint32_t*)>(GetProcAddress(dll, "vk_icdNegotiateLoaderICDInterfaceVersion"));
    G64Video::instance_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(dll, "vk_icdGetInstanceProcAddr"));
    uint32_t version = 5;
    if (!negotiate || negotiate(&version) != VK_SUCCESS || version < 5 || !G64Video::instance_proc) return 3;
    if (!Vulkan::Context::init_loader(G64Video::get_instance)) return 4;
    Vulkan::Context ctx;
    ctx.set_num_thread_indices(2);
    if (!ctx.init_instance_and_device(nullptr, 0, nullptr, 0)) return 5;
    Util::register_thread_index(1);
    std::vector<uint8_t> cache;
    if (int result = run(ctx, cache)) return result;
    return run(ctx, cache);
}

static int run(Vulkan::Context &ctx, std::vector<uint8_t> &cache) {
    Vulkan::Device dev;
    dev.set_context(ctx);
    dev.init_frame_contexts(3);
    if (!dev.init_pipeline_cache(cache.data(), cache.size()) || !check_group_count(dev)) return 26;
    std::printf("Adapter: %s\n", dev.get_gpu_properties().deviceName);
    const auto &queues = ctx.get_queue_info();
    std::printf("Separate compute and graphics queues: %d\n",
                queues.queues[Vulkan::QUEUE_INDEX_GRAPHICS] != queues.queues[Vulkan::QUEUE_INDEX_COMPUTE]);
    std::vector<uint32_t> ram(8 * 1024 * 1024 / 4);
    constexpr auto flags = RDP::COMMAND_PROCESSOR_FLAG_HOST_VISIBLE_HIDDEN_RDRAM_BIT |
                           RDP::COMMAND_PROCESSOR_FLAG_HOST_VISIBLE_TMEM_BIT;
    const auto filter = [](uint32_t, uint32_t) { return true; };
    {
        // Probe the contract on an isolated processor before any guest commands or RDRAM writes.
        SetEnvironmentVariableA("PARALLEL_RDP_SINGLE_THREADED_COMMAND", "0");
        RDP::CommandProcessor async(dev, ram.data(), 0, ram.size() * 4, ram.size() * 2, flags);
        if (!async.device_is_supported() || async.set_texture_load_snapshot_filter(filter)) return 11;
        std::puts("Command ring rejected texture snapshots as expected.");
    }
    SetEnvironmentVariableA("PARALLEL_RDP_SINGLE_THREADED_COMMAND", "1");
    RDP::CommandProcessor proc(dev, ram.data(), 0, ram.size() * 4, ram.size() * 2, flags);
    if (!proc.device_is_supported()) return 6;
    if (!proc.set_texture_load_snapshot_filter(filter)) return 12;
    {
        G64Video::Scope commands(G64Video::Commands);
        Vulkan::Fence fence;
        dev.submit_empty(Vulkan::CommandBuffer::Type::AsyncCompute, &fence);
        if (!fence || !G64Video::current.cmd_submissions || !G64Video::current.cmd_submit) return 20;
        fence->wait();
    }
    struct Cleanup { ~Cleanup() { G64Video::vi_cache = {}; } } cleanup;
    if (cache.empty()) {
        if (int result = check_vi(dev, proc, ram)) return result;
    }
    if (int result = check_rdp(dev, proc, ram)) return result;
    if (cache.empty()) {
        cache.resize(dev.get_pipeline_cache_size());
        if (cache.empty() || !dev.get_pipeline_cache_data(cache.data(), cache.size())) return 27;
        std::printf("Replaying RDP with %zu bytes of pipeline cache.\n", cache.size());
    }
    return 0;
}

static int check_vi(Vulkan::Device &dev, RDP::CommandProcessor &proc, std::vector<uint32_t> &ram) {
    using Reg = RDP::VIRegister;
    proc.set_vi_register(Reg::Width, 320);
    proc.set_vi_register(Reg::VSync, 525);
    proc.set_vi_register(Reg::HStart, RDP::make_default_h_start());
    proc.set_vi_register(Reg::VStart, RDP::make_default_v_start());
    proc.set_vi_register(Reg::YScale, 1024);
    proc.set_vi_register(Reg::XScale, 512);
    proc.set_vi_register(Reg::Control, 0x12);
    for (unsigned i = 0; i < ram.size(); ++i) ram[i] = (i * 0x1234567u) | 0x00010001;
    std::vector<RDP::RGBA> reference[6], pixels;
    for (bool reuse : {false, true, true, false, false, true, true, false}) {
        uint64_t created = 0, hits = 0;
        double ms = 0;
        for (unsigned i = 0; i < 66; ++i) {
            dev.next_frame_context();
            G64Video::current = {};
            G64Video::vi_cache.used = reuse ? 0 : (1u << G64Video::PassCount) - 1;
            G64Video::Scope scope(G64Video::Scanout);
            proc.set_vi_register(Reg::Origin, 0x10000 + (i % 6) * 0x40000);
            unsigned w = 0, h = 0;
            const auto start = std::chrono::steady_clock::now();
            proc.scanout_sync(pixels, w, h);
            const auto elapsed = std::chrono::steady_clock::now() - start;
            if (!w || !h || pixels.size() != size_t(w) * h) return 7;
            auto &ref = reference[i % 6];
            if (ref.empty()) ref = pixels;
            if (ref.size() != pixels.size() || std::memcmp(ref.data(), pixels.data(), pixels.size() * sizeof(RDP::RGBA))) {
                std::fprintf(stderr, "VI mismatch at frame %u, reuse=%d\n", i, reuse);
                return 8;
            }
            if (i >= 6) {
                ms += std::chrono::duration<double, std::milli>(elapsed).count();
                created += G64Video::current.images;
                hits += G64Video::current.reused;
            }
        }
        std::printf("reuse=%d images=%llu hits=%llu ms/frame=%.4f\n", reuse, created, hits, ms / 60);
        if (hits != (reuse ? 240u : 0u)) return 9;
    }
    if (reference[0].size() != reference[1].size() ||
        !std::memcmp(reference[0].data(), reference[1].data(), reference[0].size() * sizeof(RDP::RGBA))) return 10;
    // Queue three readbacks before consuming the oldest, matching the host's frame context count.
    RDP::VIScanoutBuffer pending[3];
    auto compare = [&](unsigned i) {
        auto &buf = pending[i % 3];
        auto &ref = reference[i % 6];
        if (!buf.fence || ref.size() != size_t(buf.width) * buf.height) return false;
        buf.fence->wait();
        auto *data = dev.map_host_buffer(*buf.buffer, Vulkan::MEMORY_ACCESS_READ_BIT);
        bool equal = data && !std::memcmp(data, ref.data(), ref.size() * sizeof(RDP::RGBA));
        dev.unmap_host_buffer(*buf.buffer, Vulkan::MEMORY_ACCESS_READ_BIT);
        return equal;
    };
    for (unsigned i = 0; i < 96; i++) {
        dev.next_frame_context();
        if (i >= 3 && !compare(i - 3)) return 13;
        G64Video::vi_cache.used = 0;
        G64Video::Scope scope(G64Video::Scanout);
        proc.set_vi_register(Reg::Origin, 0x10000 + (i % 6) * 0x40000);
        proc.scanout_async_buffer(pending[i % 3]);
    }
    for (unsigned i = 93; i < 96; ++i) if (!compare(i)) return 14;
    std::puts("Matched 96 pipelined frames.");
    for (unsigned i = 0; i < 24; ++i) {
        dev.next_frame_context();
        G64Video::vi_cache.used = 0;
        G64Video::current = {};
        G64Video::Scope scope(G64Video::Scanout);
        proc.set_vi_register(Reg::XScale, i & 1 ? 384 : 512);
        proc.set_vi_register(Reg::YScale, i & 2 ? 768 : 1024);
        RDP::ScanoutOptions options;
        options.vi.divot_filter = (i & 4) != 0;
        unsigned w, h, w2, h2;
        proc.scanout_sync(pixels, w, h, options);
        const auto hits = G64Video::current.reused;
        // A second scanout in the same context must allocate fresh targets.
        proc.scanout_sync(reference[0], w2, h2, options);
        if (hits != G64Video::current.reused || !w || !h || w != w2 || h != h2 ||
            std::memcmp(reference[0].data(), pixels.data(), pixels.size() * sizeof(RDP::RGBA))) return 15;
    }
    std::puts("Matched 24 repeated scanouts with varying dimensions, layers and Divot.");
    // Exercise the host's default VI path without synchronous readbacks or a desktop window.
    RDP::ScanoutOptions host;
    host.persist_frame_on_invalid_input = true;
    host.blend_previous_frame = true;
    host.upscale_deinterlacing = false;
    proc.set_vi_register(Reg::XScale, 512);
    proc.set_vi_register(Reg::YScale, 1024);
    // A persisted output remains live across a full rotation of frame contexts.
    for (unsigned i = 0; i < 18; ++i) {
        dev.next_frame_context();
        G64Video::vi_cache.used = 0;
        G64Video::Scope scope(G64Video::Scanout);
        proc.set_vi_register(Reg::HStart, i % 3 ? 0 : RDP::make_default_h_start());
        proc.set_vi_register(Reg::Origin, 0x10000 + (i / 3) * 0x40000);
        unsigned w, h;
        proc.scanout_sync(pixels, w, h, host);
        if (i % 3 == 0) reference[0] = pixels;
        if (!w || !h || pixels.size() != reference[0].size() ||
            std::memcmp(pixels.data(), reference[0].data(), pixels.size() * sizeof(RDP::RGBA))) return 19;
    }
    proc.set_vi_register(Reg::HStart, RDP::make_default_h_start());
    // Reference and cached runs start with the same previous frame. Alternate fields so
    // blending samples real history while the scale target is recycled.
    std::vector<RDP::RGBA> history[12];
    for (bool reuse : {false, true}) {
        for (unsigned i = 0; i < 18; ++i) {
            dev.next_frame_context();
            G64Video::vi_cache.used = reuse ? 0 : 1u << G64Video::Scale;
            G64Video::Scope scope(G64Video::Scanout);
            proc.set_vi_register(Reg::Control, 0x52);
            proc.set_vi_register(Reg::VCurrentLine, i & 1);
            proc.set_vi_register(Reg::Origin, 0x10000 + (i % 6) * 0x40000);
            unsigned w, h;
            proc.scanout_sync(pixels, w, h, host);
            if (!w || !h) return 21;
            if (i < 6) continue;
            auto &ref = history[i - 6];
            if (!reuse) ref = pixels;
            else if (pixels.size() != ref.size() ||
                     std::memcmp(pixels.data(), ref.data(), pixels.size() * sizeof(RDP::RGBA))) return 22;
        }
    }
    std::puts("Matched persisted output and alternating fields with frame blending.");
    proc.set_vi_register(Reg::Control, 0x12);
    proc.set_vi_register(Reg::VCurrentLine, 0);
    for (bool reuse : {false, true, true, false, false, true, true, false}) {
        std::chrono::steady_clock::time_point start;
        uint64_t hits = 0, created = 0;
        uint64_t context = 0, recycle = 0, pools = 0, views = 0, images = 0, memory = 0;
        for (unsigned i = 0; i < 132; ++i) {
            if (i == 12) {
                dev.wait_idle();
                start = std::chrono::steady_clock::now();
            }
            G64Video::current = {};
            {
                G64Video::Scope begin(G64Video::Begin);
                dev.next_frame_context();
            }
            // Isolate the final scale target over the previous three cached passes.
            G64Video::vi_cache.used = reuse ? 0 : 1u << G64Video::Scale;
            proc.set_vi_register(Reg::Origin, 0x10000 + (i % 6) * 0x40000);
            {
                G64Video::Scope scope(G64Video::Scanout);
                if (!proc.scanout(host)) return 16;
            }
            dev.end_frame_context();
            if (i >= 12) {
                hits += G64Video::current.reused;
                created += G64Video::current.images;
                context += G64Video::current.context;
                recycle += G64Video::current.recycle;
                pools += G64Video::current.pools;
                views += G64Video::current.views;
                images += G64Video::current.images_freed;
                memory += G64Video::current.memory;
            }
        }
        dev.wait_idle();
        const auto elapsed = std::chrono::steady_clock::now() - start;
        std::printf("offscreen scale=%d images=%llu hits=%llu ms/frame=%.4f\n", reuse, created, hits,
                    std::chrono::duration<double, std::milli>(elapsed).count() / 120);
        if (hits != (reuse ? 480u : 360u)) return 17;
        if (!recycle || recycle > context || pools + views + images + memory > recycle) return 18;
        LARGE_INTEGER freq{};
        QueryPerformanceFrequency(&freq);
        const double ms = 1000.0 / (120 * freq.QuadPart);
        std::printf("context=%.4fms recycle=%.4fms\n", context * ms, recycle * ms);
        std::printf("pools=%.4f views=%.4f images=%.4f memory=%.4f\n", pools * ms, views * ms, images * ms, memory * ms);
    }
    return 0;
}

static int check_rdp(Vulkan::Device &dev, RDP::CommandProcessor &proc, std::vector<uint32_t> &ram) {
    // Alternate render targets to force independent raster passes through DispatchIndirect.
    auto send = [&](uint32_t a, uint32_t b) {
        uint32_t words[] = {a, b};
        proc.enqueue_command(2, words);
    };
    uint64_t resets = 0, queries = 0, dispatches = 0;
    auto start = std::chrono::steady_clock::now();
    for (unsigned i = 0; i < 108; ++i) {
        if (i == 12) start = std::chrono::steady_clock::now();
        G64Video::current = {};
        {
            G64Video::Scope begin(G64Video::Begin);
            dev.next_frame_context();
        }
        G64Video::Scope commands(G64Video::Commands);
        send(0x2d000000, (64u << 12) | 64u); // 16 x 16 scissor
        send(0x2f300000, 0); // fill cycle
        for (unsigned j = 0; j < 16; ++j) {
            send(0x3f10000f, 0x400000 + j * 4096);
            send(0x37000000, 0xf801f801u ^ ((i + j) << 17));
            send(0x36000000 | (60u << 12) | 60u, 0);
        }
        send(0x29000000, 0);
        proc.wait_for_timeline(proc.signal_timeline());
        dev.end_frame_context();
        for (unsigned j = 0; j < 16; ++j) {
            for (unsigned k = 0; k < 128; ++k) {
                auto value = ram[0x100000 + j * 1024 + k];
                if (value != (0xf801f801u ^ ((i + j) << 17))) {
                    std::fprintf(stderr, "RDP mismatch frame=%u pass=%u word=%u got=%08x expected=%08x indirect=%llu\n",
                                 i, j, k, value, 0xf801f801u ^ ((i + j) << 17), G64Video::current.indirect);
                    return 23;
                }
            }
        }
        const auto &s = G64Video::current;
        if (s.command_pools + s.query_pools > s.pools) return 24;
        if (i >= 12) {
            resets += s.command_pools;
            queries += s.query_pools;
            dispatches += s.indirect;
        }
    }
    dev.wait_idle();
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    const double scale = 1000.0 / (96 * frequency.QuadPart);
    std::printf("RDP indirect=%llu ms/frame=%.4f command=%.4f query=%.4f\n", dispatches,
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 96,
                resets * scale, queries * scale);
    if (!resets || dispatches != 96 * 16) return 25;
    return 0;
}
