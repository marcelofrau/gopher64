{
    // Keep the submodule pristine and fail on source drift instead of wrapping unrelated images.
    let path = "parallel-rdp/parallel-rdp-standalone/parallel-rdp/video_interface.cpp";
    let mut source = std::fs::read_to_string(path).expect("read paraLLEl-RDP video_interface.cpp");
    for (pass, name) in [("AA", "aa_image"), ("Divot", "divot_image"), ("Fetch", "vram_image")] {
        let site = format!("{name} = device->create_image(rt_info);");
        assert_eq!(source.matches(&site).count(), 1, "review {pass} VI allocation after sync");
        source = source.replacen(
            &site,
            &format!("{name} = G64Video::target(*device, rt_info, G64Video::{pass});"),
            1,
        );
    }
    let site = "\tscale_image = device->create_image(rt_info);";
    assert_eq!(source.matches(site).count(), 1, "review scale target lifetime after sync");
    source = source.replacen(site, "\tscale_image = G64Video::scale_target(*device, rt_info, prev_scanout_image, final_pass && !options.export_scanout && scaling_factor == 1);", 1);
    let out = std::path::PathBuf::from(std::env::var_os("OUT_DIR").unwrap()).join("video_interface_uwp.cpp");
    std::fs::write(&out, format!("#include \"vi_cache.h\"\n{source}")).expect("write UWP VI translation unit");
    out
}
