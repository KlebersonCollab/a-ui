#include "platform/gpu.h"
#include "ui/theme.h"
#include "imgui.h"
#include "backends/imgui_impl_opengl3.h"
#include "backends/imgui_impl_sdl3.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>

namespace aui {
namespace {

class SdlOpenGlWindow final : public GpuWindow {
public:
    ~SdlOpenGlWindow() override { Close(); }

    bool Open(const WindowConfig& config, std::string& error) override {
#if defined(__linux__)
        // Ubuntu/GNOME Wayland provides no server-side title bar without libdecor;
        // prefer X11 (XWayland) when the user hasn't forced SDL_VIDEODRIVER.
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11,wayland");
        SDL_SetHint(SDL_HINT_APP_ID, "aui");
#endif
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            error = std::string("SDL_Init failed: ") + SDL_GetError();
            return false;
        }

#if defined(__APPLE__)
        const char* glslVersion = "#version 150";
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
#else
        const char* glslVersion = "#version 130";
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#endif
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
        SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

        m_scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
        if (m_scale <= 0.0f) m_scale = 1.0f;

        const SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
        m_window = SDL_CreateWindow(
            config.title.c_str(),
            static_cast<int>(static_cast<float>(config.width) * m_scale),
            static_cast<int>(static_cast<float>(config.height) * m_scale),
            flags);
        if (!m_window) {
            error = std::string("SDL_CreateWindow failed: ") + SDL_GetError();
            SDL_Quit();
            return false;
        }

        // Set OS window icon using executable-relative path (works from any cwd)
        {
            std::vector<std::filesystem::path> candidates = {"assets/icon.png", "assets/icon.jpg"};
            if (const char* base = SDL_GetBasePath()) {
                const std::filesystem::path baseDir(base);
                candidates.insert(candidates.begin(), baseDir / "assets/icon.jpg");
                candidates.insert(candidates.begin(), baseDir / "assets/icon.png");
            }
            for (const auto& iconPath : candidates) {
                std::error_code ec;
                if (!std::filesystem::is_regular_file(iconPath, ec)) continue;
                int w = 0, h = 0, ch = 0;
                unsigned char* pixels = stbi_load(iconPath.string().c_str(), &w, &h, &ch, 4);
                if (pixels) {
                    SDL_Surface* surf = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, pixels, w * 4);
                    if (surf) {
                        SDL_SetWindowIcon(m_window, surf);
                        SDL_DestroySurface(surf);
                    }
                    stbi_image_free(pixels);
                    break;
                }
            }
        }

        m_glContext = SDL_GL_CreateContext(m_window);
        if (!m_glContext) {
            error = std::string("SDL_GL_CreateContext failed: ") + SDL_GetError();
            Close();
            return false;
        }

        SDL_GL_MakeCurrent(m_window, m_glContext);
        SDL_GL_SetSwapInterval(1); // vsync

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        io.IniFilename = "workspace/layout.ini";

        ImGuiStyle& style = ImGui::GetStyle();
        style.ScaleAllSizes(m_scale);
        LoadUiFonts(m_scale);

        ImGui_ImplSDL3_InitForOpenGL(m_window, m_glContext);
        ImGui_ImplOpenGL3_Init(glslVersion);
        m_open = true;
        return true;
    }

    bool PollEvents() override {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT) return false;
            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(m_window)) {
                return false;
            }
        }
        return true;
    }

    void BeginFrame() override {
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
    }

    void EndFrame(const ClearColor& clear) override {
        ImGui::Render();
        const ImGuiIO& io = ImGui::GetIO();
        glViewport(0, 0, static_cast<int>(io.DisplaySize.x * io.DisplayFramebufferScale.x),
                   static_cast<int>(io.DisplaySize.y * io.DisplayFramebufferScale.y));
        glClearColor(clear.r, clear.g, clear.b, clear.a);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(m_window);
    }

    void Close() override {
        if (m_open) {
            ImGui_ImplOpenGL3_Shutdown();
            ImGui_ImplSDL3_Shutdown();
            ImGui::DestroyContext();
            m_open = false;
        }
        if (m_glContext) {
            SDL_GL_DestroyContext(m_glContext);
            m_glContext = nullptr;
        }
        if (m_window) {
            SDL_DestroyWindow(m_window);
            m_window = nullptr;
        }
        SDL_Quit();
    }

    const char* BackendName() const override { return "SDL3 + OpenGL 3 (GPU)"; }
    float DisplayScale() const override { return m_scale; }

private:
    SDL_Window* m_window = nullptr;
    SDL_GLContext m_glContext = nullptr;
    float m_scale = 1.0f;
    bool m_open = false;
};

} // namespace

GpuWindow* CreateGpuWindow() {
    static std::unique_ptr<SdlOpenGlWindow> instance;
    instance = std::make_unique<SdlOpenGlWindow>();
    return instance.get();
}

namespace {

std::pair<std::string, std::string> ClassifyExtension(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".png") return {"image", "image/png"};
    if (ext == ".jpg" || ext == ".jpeg") return {"image", "image/jpeg"};
    if (ext == ".webp") return {"image", "image/webp"};
    if (ext == ".gif") return {"image", "image/gif"};
    if (ext == ".bmp") return {"image", "image/bmp"};
    if (ext == ".wav") return {"audio", "audio/wav"};
    if (ext == ".mp3") return {"audio", "audio/mpeg"};
    if (ext == ".ogg" || ext == ".opus") return {"audio", "audio/ogg"};
    if (ext == ".flac") return {"audio", "audio/flac"};
    if (ext == ".m4a" || ext == ".aac") return {"audio", "audio/mp4"};
    if (ext == ".mp4") return {"video", "video/mp4"};
    if (ext == ".webm") return {"video", "video/webm"};
    if (ext == ".mov") return {"video", "video/quicktime"};
    if (ext == ".mkv") return {"video", "video/x-matroska"};
    return {"file", "application/octet-stream"};
}

} // namespace

std::vector<ClipboardMedia> ReadClipboardMedia() {
    std::vector<ClipboardMedia> out;

    // 1. Direct binary media MIME types (screenshots, copied audio/video buffers)
    struct MimeProbe {
        const char* kind;
        const char* mime;
    };
    static constexpr MimeProbe kProbes[] = {
        {"image", "image/png"},
        {"image", "image/jpeg"},
        {"image", "image/webp"},
        {"image", "image/gif"},
        {"image", "image/bmp"},
        {"audio", "audio/wav"},
        {"audio", "audio/mpeg"},
        {"audio", "audio/ogg"},
        {"audio", "audio/flac"},
        {"video", "video/mp4"},
        {"video", "video/webm"},
    };
    for (const MimeProbe& probe : kProbes) {
        if (!SDL_HasClipboardData(probe.mime)) continue;
        size_t size = 0;
        void* data = SDL_GetClipboardData(probe.mime, &size);
        if (data && size > 0) {
            ClipboardMedia item;
            item.kind = probe.kind;
            item.mimeType = probe.mime;
            const auto* raw = static_cast<const uint8_t*>(data);
            item.bytes.assign(raw, raw + size);
            SDL_free(data);
            out.push_back(std::move(item));
            return out;
        }
        if (data) SDL_free(data);
    }

    // 2. Copied files (file:// URIs from Nautilus / Explorer / Finder)
    if (SDL_HasClipboardData("text/uri-list")) {
        size_t size = 0;
        void* data = SDL_GetClipboardData("text/uri-list", &size);
        if (data && size > 0) {
            std::string list(static_cast<const char*>(data), size);
            SDL_free(data);
            size_t start = 0;
            while (start < list.size()) {
                size_t end = list.find('\n', start);
                if (end == std::string::npos) end = list.size();
                std::string line = list.substr(start, end - start);
                start = end + 1;
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (!line.starts_with("file://")) continue;
                std::string path = line.substr(7);
                std::error_code ec;
                if (!std::filesystem::is_regular_file(path, ec)) continue;
                const auto [kind, mime] = ClassifyExtension(path);
                ClipboardMedia item;
                item.kind = kind;
                item.mimeType = mime;
                item.path = path;
                item.bytes.resize(static_cast<size_t>(std::filesystem::file_size(path, ec)));
                if (kind == "image" || kind == "audio") {
                    std::ifstream in(path, std::ios::binary);
                    if (in) {
                        in.read(reinterpret_cast<char*>(item.bytes.data()), static_cast<std::streamsize>(item.bytes.size()));
                    }
                }
                out.push_back(std::move(item));
            }
        } else if (data) {
            SDL_free(data);
        }
    }

    return out;
}

namespace {

struct CachedTex {
    GLuint id = 0;
    int w = 0;
    int h = 0;
};

std::map<std::string, CachedTex> g_texCache;

uintptr_t UploadRgbaTexture(const std::string& key, unsigned char* pixels, int w, int h, int& outW, int& outH) {
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glBindTexture(GL_TEXTURE_2D, 0);
    g_texCache[key] = {tex, w, h};
    outW = w;
    outH = h;
    return static_cast<uintptr_t>(tex);
}

} // namespace

bool CaptureScreenshotPng(const std::filesystem::path& outputPath, int& outW, int& outH) {
    GLint vp[4] = {};
    glGetIntegerv(GL_VIEWPORT, vp);
    const int w = vp[2];
    const int h = vp[3];
    if (w <= 0 || h <= 0) return false;

    std::vector<unsigned char> raw(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(vp[0], vp[1], w, h, GL_RGBA, GL_UNSIGNED_BYTE, raw.data());

    // OpenGL origin is bottom-left; flip rows to top-left for PNG.
    std::vector<unsigned char> flipped(raw.size());
    const size_t stride = static_cast<size_t>(w) * 4;
    for (int y = 0; y < h; ++y) {
        std::copy_n(raw.data() + static_cast<size_t>(h - 1 - y) * stride, stride,
                    flipped.data() + static_cast<size_t>(y) * stride);
    }

    std::error_code ec;
    if (outputPath.has_parent_path()) std::filesystem::create_directories(outputPath.parent_path(), ec);
    outW = w;
    outH = h;
    return stbi_write_png(outputPath.string().c_str(), w, h, 4, flipped.data(), static_cast<int>(stride)) != 0;
}

uintptr_t LoadGpuTexture(const std::filesystem::path& imagePath, int& outW, int& outH) {
    const std::string key = imagePath.string();
    if (const auto it = g_texCache.find(key); it != g_texCache.end()) {
        outW = it->second.w;
        outH = it->second.h;
        return static_cast<uintptr_t>(it->second.id);
    }
    int w = 0, h = 0, ch = 0;
    unsigned char* pixels = stbi_load(key.c_str(), &w, &h, &ch, 4);
    if (!pixels) return 0;
    const uintptr_t id = UploadRgbaTexture(key, pixels, w, h, outW, outH);
    stbi_image_free(pixels);
    return id;
}

uintptr_t LoadGpuTextureFromMemory(const std::string& key, const std::vector<uint8_t>& bytes, int& outW, int& outH) {
    if (const auto it = g_texCache.find(key); it != g_texCache.end()) {
        outW = it->second.w;
        outH = it->second.h;
        return static_cast<uintptr_t>(it->second.id);
    }
    if (bytes.empty()) return 0;
    int w = 0, h = 0, ch = 0;
    unsigned char* pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &ch, 4);
    if (!pixels) return 0;
    const uintptr_t id = UploadRgbaTexture(key, pixels, w, h, outW, outH);
    stbi_image_free(pixels);
    return id;
}

} // namespace aui
