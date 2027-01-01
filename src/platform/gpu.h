#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace aui {

struct WindowConfig {
    std::string title = "A-UI";
    int width = 1280;
    int height = 780;
    std::string iniPath = "workspace/layout.ini";
    std::string iconPath;
};

struct ClearColor {
    float r = 0.07f;
    float g = 0.08f;
    float b = 0.10f;
    float a = 1.0f;
};

/// Thin GPU window & Dear ImGui backend abstraction.
/// Phase 1 uses SDL3 + OpenGL 3 (works identically on Linux, Windows, and macOS).
/// Future backends (Direct3D 11 on Windows, Metal on macOS, Vulkan on Linux) slot behind this interface.
class GpuWindow {
public:
    virtual ~GpuWindow() = default;

    virtual bool Open(const WindowConfig& config, std::string& error) = 0;
    virtual bool PollEvents() = 0; // returns false when the user requests close
    virtual void BeginFrame() = 0;
    virtual void EndFrame(const ClearColor& clear) = 0;
    virtual void Close() = 0;
    virtual const char* BackendName() const = 0;
    virtual float DisplayScale() const = 0;
    virtual void Minimize() {}
    virtual void ToggleMaximize() {}
    virtual void RequestClose() {}
    virtual bool IsMaximized() const { return false; }
    virtual void SetTitleBarDrag(float height, float leftKeepOut, float rightKeepOut, float centerX0, float centerX1) {
        (void)height; (void)leftKeepOut; (void)rightKeepOut; (void)centerX0; (void)centerX1;
    }
};

struct ClipboardMedia {
    std::string kind;     // "image", "audio", "video", "file"
    std::string mimeType;
    std::string path;     // set when pasted from a copied file URI
    std::vector<uint8_t> bytes;
};

GpuWindow* CreateGpuWindow();
/// Reads image, audio, video, or copied file URIs from the OS clipboard via SDL3 (Linux, Windows, macOS).
std::vector<ClipboardMedia> ReadClipboardMedia();
/// Captures the current GPU OpenGL framebuffer to a PNG file (so agents can visually inspect A-UI).
bool CaptureScreenshotPng(const std::filesystem::path& outputPath, int& outW, int& outH);
/// Loads (and caches) an image file as a GPU OpenGL texture ID for ImGui::Image / Python ui.image().
uintptr_t LoadGpuTexture(const std::filesystem::path& imagePath, int& outW, int& outH);
/// Loads (and caches) encoded image bytes as a GPU OpenGL texture ID (for chat thumbnails).
uintptr_t LoadGpuTextureFromMemory(const std::string& key, const std::vector<uint8_t>& bytes, int& outW, int& outH);

struct GpuVertex3D {
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    float nx = 0.0f, ny = 1.0f, nz = 0.0f;
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
};

/// Renders 3D triangle vertices into an offscreen OpenGL 3 FBO with a 24-bit Z-buffer
/// and GLSL directional lighting. Returns the texture ID (0 if unavailable).
uintptr_t RenderViewport3DFbo(const std::string& id,
                              int width,
                              int height,
                              const float mvp[16],
                              const float lightDir[3],
                              const float bg[4],
                              const std::vector<GpuVertex3D>& vertices,
                              bool wireframe);

} // namespace aui
