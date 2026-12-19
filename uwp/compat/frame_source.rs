{
    // Instrument the same recycling interval as Granite's optional timeline trace.
    let path = "parallel-rdp/parallel-rdp-standalone/vulkan/device.cpp";
    let mut source = std::fs::read_to_string(path).expect("read Granite device.cpp").replace("\r\n", "\n");
    for (anchor, addition) in [
        ("#include \"device.hpp\"", "#include \"video_timing.h\""),
        ("VkResult Device::queue_submit(VkQueue queue, uint32_t count, const VkSubmitInfo2 *submits, VkFence fence)\n{",
         "G64Video::StageInterval submit_timer(G64Video::current.cmd_submit, G64Video::Commands);\nif (G64Video::stage == G64Video::Commands) ++G64Video::current.cmd_submissions;"),
        ("void Device::next_frame_context()\n{", "G64Video::BeginInterval context_timer(G64Video::current.context);"),
        ("wait(UINT64_MAX);", "G64Video::BeginInterval recycle_timer(G64Video::current.recycle), pools_timer(G64Video::current.pools);"),
        ("wait_fence_ts = std::move(end_ts);\n\t}", "G64Video::BeginInterval command_timer(G64Video::current.command_pools);"),
        ("\n\t\t\tpool.begin();", "command_timer.finish(); G64Video::BeginInterval query_timer(G64Video::current.query_pools);"),
        ("query_pool_rtas.begin();", "query_timer.finish(); pools_timer.finish();"),
        ("\n\tstaging_blocks.clear();", "G64Video::BeginInterval views_timer(G64Video::current.views);"),
        ("managers.descriptor_buffer.free_buffer_view(view);", "views_timer.finish(); G64Video::BeginInterval images_timer(G64Video::current.images_freed);"),
        ("for (auto &image : destroyed_images)\n\t\ttable.vkDestroyImage(vkdevice, image, nullptr);", "images_timer.finish();"),
        ("VK_ASSERT(consumed_semaphores.empty());", "G64Video::BeginInterval memory_timer(G64Video::current.memory);"),
        ("alloc.free_immediate(managers.memory);\n\t}", "memory_timer.finish();"),
        ("breadcrumbs.clear();", "recycle_timer.finish();"),
    ] {
        assert_eq!(source.matches(anchor).count(), 1, "review Granite frame timing: {anchor}");
        source = source.replacen(anchor, &format!("{anchor}\n{addition}"), 1);
    }
    let out = std::path::PathBuf::from(std::env::var_os("OUT_DIR").unwrap()).join("device_uwp.cpp");
    std::fs::write(&out, source).expect("write Granite timing translation unit");
    out
}
