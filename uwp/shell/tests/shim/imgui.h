#pragma once
// Minimal host-test stub for Dear ImGui types used by uwp/shell/soft_raster.h.
#include <cstdint>
#include <vector>

struct ImVec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct ImVec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

using ImU32 = uint32_t;
using ImDrawIdx = uint16_t;
using ImTextureID = uint64_t;
constexpr ImTextureID ImTextureID_Invalid = 0;

struct ImDrawVert {
    ImVec2 pos;
    ImVec2 uv;
    ImU32 col = 0;
};

struct ImDrawCmd {
    ImVec4 ClipRect;
    ImTextureID TexId = 0;
    unsigned VtxOffset = 0;
    unsigned IdxOffset = 0;
    unsigned ElemCount = 0;
    void* UserCallback = nullptr;
    ImTextureID GetTexID() const { return TexId; }
};

struct ImDrawList {
    std::vector<ImDrawCmd> CmdBuffer;
    std::vector<ImDrawIdx> IdxBuffer;
    std::vector<ImDrawVert> VtxBuffer;
};

struct ImDrawData {
    std::vector<ImDrawList*> CmdLists;
};

enum ImTextureStatus {
    ImTextureStatus_OK = 0,
    ImTextureStatus_Destroyed,
    ImTextureStatus_WantCreate,
    ImTextureStatus_WantUpdates,
    ImTextureStatus_WantDestroy,
};

struct ImTextureData {
    int Width = 0;
    int Height = 0;
    int UnusedFrames = 0;
    ImTextureStatus Status = ImTextureStatus_OK;
    ImTextureID TexID = ImTextureID_Invalid;
    std::vector<uint32_t> Pixels;

    ImTextureID GetTexID() const { return TexID; }
    void SetTexID(ImTextureID id) { TexID = id; }
    void SetStatus(ImTextureStatus s) { Status = s; }
    const void* GetPixels() const { return Pixels.data(); }
};

struct ImGuiPlatformIO {
    std::vector<ImTextureData*> Textures;
};

namespace ImGui {
inline ImGuiPlatformIO& GetPlatformIO() {
    static ImGuiPlatformIO io;
    return io;
}
} // namespace ImGui
