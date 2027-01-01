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

        const SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_BORDERLESS;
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
        SDL_SetWindowHitTest(m_window, HitTestCallback, this);

        // Set OS window icon using executable-relative path (works from any cwd)
        {
            std::vector<std::filesystem::path> candidates = {"assets/icon.png", "assets/icon.jpg"};
            if (const char* base = SDL_GetBasePath()) {
                const std::filesystem::path baseDir(base);
                candidates.insert(candidates.begin(), baseDir / "assets/icon.jpg");
                candidates.insert(candidates.begin(), baseDir / "assets/icon.png");
            }
            if (!config.iconPath.empty()) {
                candidates.insert(candidates.begin(), std::filesystem::path(config.iconPath));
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
        m_iniPath = config.iniPath.empty() ? "workspace/layout.ini" : config.iniPath;
        io.IniFilename = m_iniPath.c_str();

        ImGuiStyle& style = ImGui::GetStyle();
        style.ScaleAllSizes(m_scale);
        std::filesystem::path baseDir;
        if (const char* base = SDL_GetBasePath()) baseDir = base;
        LoadUiFonts(m_scale, baseDir);

        ImGui_ImplSDL3_InitForOpenGL(m_window, m_glContext);
        ImGui_ImplOpenGL3_Init(glslVersion);
        m_open = true;
        return true;
    }

    bool PollEvents() override {
        if (m_quitRequested) return false;
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT) return false;
            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(m_window)) {
                return false;
            }
        }
        return !m_quitRequested;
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

    void Minimize() override {
        if (m_window) SDL_MinimizeWindow(m_window);
    }
    void ToggleMaximize() override {
        if (!m_window) return;
        if (IsMaximized()) SDL_RestoreWindow(m_window);
        else SDL_MaximizeWindow(m_window);
    }
    void RequestClose() override {
        m_quitRequested = true;
    }
    bool IsMaximized() const override {
        if (!m_window) return false;
        return (SDL_GetWindowFlags(m_window) & SDL_WINDOW_MAXIMIZED) != 0;
    }
    void SetTitleBarDrag(float height, float leftKeepOut, float rightKeepOut, float centerX0, float centerX1) override {
        m_dragHeight = height;
        m_dragLeftKeepOut = leftKeepOut;
        m_dragRightKeepOut = rightKeepOut;
        m_dragCenterX0 = centerX0;
        m_dragCenterX1 = centerX1;
    }

private:
    static SDL_HitTestResult SDLCALL HitTestCallback(SDL_Window* win, const SDL_Point* pt, void* data) {
        auto* self = static_cast<SdlOpenGlWindow*>(data);
        int w = 0, h = 0;
        SDL_GetWindowSize(win, &w, &h);
        const bool maximized = (SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED) != 0;
        if (!maximized) {
            constexpr int b = 6;
            const bool left = pt->x < b;
            const bool right = pt->x >= w - b;
            const bool top = pt->y < b;
            const bool bottom = pt->y >= h - b;
            if (top && left) return SDL_HITTEST_RESIZE_TOPLEFT;
            if (top && right) return SDL_HITTEST_RESIZE_TOPRIGHT;
            if (bottom && left) return SDL_HITTEST_RESIZE_BOTTOMLEFT;
            if (bottom && right) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
            if (left) return SDL_HITTEST_RESIZE_LEFT;
            if (right) return SDL_HITTEST_RESIZE_RIGHT;
            if (top) return SDL_HITTEST_RESIZE_TOP;
            if (bottom) return SDL_HITTEST_RESIZE_BOTTOM;
        }
        const float px = static_cast<float>(pt->x);
        const float py = static_cast<float>(pt->y);
        if (self->m_dragHeight > 0.0f && py >= 0.0f && py < self->m_dragHeight) {
            const bool inLeft = (px < self->m_dragLeftKeepOut);
            const bool inRight = (px > static_cast<float>(w) - self->m_dragRightKeepOut);
            const bool inCenter = (self->m_dragCenterX1 > self->m_dragCenterX0 && px >= self->m_dragCenterX0 && px <= self->m_dragCenterX1);
            if (!inLeft && !inRight && !inCenter) {
                return SDL_HITTEST_DRAGGABLE;
            }
        }
        return SDL_HITTEST_NORMAL;
    }

    SDL_Window* m_window = nullptr;
    SDL_GLContext m_glContext = nullptr;
    std::string m_iniPath;
    float m_scale = 1.0f;
    float m_dragHeight = 0.0f;
    float m_dragLeftKeepOut = 0.0f;
    float m_dragRightKeepOut = 0.0f;
    float m_dragCenterX0 = 0.0f;
    float m_dragCenterX1 = 0.0f;
    bool m_open = false;
    bool m_quitRequested = false;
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

namespace {

// Minimal GL 3.0 FBO/shader function pointers loaded via SDL_GL_GetProcAddress
// (zero external loader dependency; works identically on Linux, Windows, macOS).
struct Gl3Procs {
    bool tried = false;
    bool ok = false;
    PFNGLGENFRAMEBUFFERSPROC GenFramebuffers = nullptr;
    PFNGLDELETEFRAMEBUFFERSPROC DeleteFramebuffers = nullptr;
    PFNGLBINDFRAMEBUFFERPROC BindFramebuffer = nullptr;
    PFNGLFRAMEBUFFERTEXTURE2DPROC FramebufferTexture2D = nullptr;
    PFNGLGENRENDERBUFFERSPROC GenRenderbuffers = nullptr;
    PFNGLDELETERENDERBUFFERSPROC DeleteRenderbuffers = nullptr;
    PFNGLBINDRENDERBUFFERPROC BindRenderbuffer = nullptr;
    PFNGLRENDERBUFFERSTORAGEPROC RenderbufferStorage = nullptr;
    PFNGLFRAMEBUFFERRENDERBUFFERPROC FramebufferRenderbuffer = nullptr;
    PFNGLCHECKFRAMEBUFFERSTATUSPROC CheckFramebufferStatus = nullptr;
    PFNGLCREATESHADERPROC CreateShader = nullptr;
    PFNGLSHADERSOURCEPROC ShaderSource = nullptr;
    PFNGLCOMPILESHADERPROC CompileShader = nullptr;
    PFNGLGETSHADERIVPROC GetShaderiv = nullptr;
    PFNGLDELETESHADERPROC DeleteShader = nullptr;
    PFNGLCREATEPROGRAMPROC CreateProgram = nullptr;
    PFNGLATTACHSHADERPROC AttachShader = nullptr;
    PFNGLLINKPROGRAMPROC LinkProgram = nullptr;
    PFNGLGETPROGRAMIVPROC GetProgramiv = nullptr;
    PFNGLUSEPROGRAMPROC UseProgram = nullptr;
    PFNGLGETUNIFORMLOCATIONPROC GetUniformLocation = nullptr;
    PFNGLUNIFORMMATRIX4FVPROC UniformMatrix4fv = nullptr;
    PFNGLUNIFORM3FPROC Uniform3f = nullptr;
    PFNGLGENVERTEXARRAYSPROC GenVertexArrays = nullptr;
    PFNGLBINDVERTEXARRAYPROC BindVertexArray = nullptr;
    PFNGLGENBUFFERSPROC GenBuffers = nullptr;
    PFNGLBINDBUFFERPROC BindBuffer = nullptr;
    PFNGLBUFFERDATAPROC BufferData = nullptr;
    PFNGLENABLEVERTEXATTRIBARRAYPROC EnableVertexAttribArray = nullptr;
    PFNGLVERTEXATTRIBPOINTERPROC VertexAttribPointer = nullptr;
};

Gl3Procs g_gl3;
GLuint g_program3D = 0;
GLint g_locMvp = -1;
GLint g_locLight = -1;

struct FboTarget {
    GLuint fbo = 0;
    GLuint colorTex = 0;
    GLuint depthRbo = 0;
    GLuint vao = 0;
    GLuint vbo = 0;
    int w = 0;
    int h = 0;
};

std::map<std::string, FboTarget> g_fboTargets;

bool EnsureGl3AndShader() {
    if (g_gl3.tried) return g_gl3.ok;
    g_gl3.tried = true;
    auto load = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(SDL_GL_GetProcAddress(name));
        return fn != nullptr;
    };
    const bool loaded =
        load(g_gl3.GenFramebuffers, "glGenFramebuffers") &&
        load(g_gl3.DeleteFramebuffers, "glDeleteFramebuffers") &&
        load(g_gl3.BindFramebuffer, "glBindFramebuffer") &&
        load(g_gl3.FramebufferTexture2D, "glFramebufferTexture2D") &&
        load(g_gl3.GenRenderbuffers, "glGenRenderbuffers") &&
        load(g_gl3.DeleteRenderbuffers, "glDeleteRenderbuffers") &&
        load(g_gl3.BindRenderbuffer, "glBindRenderbuffer") &&
        load(g_gl3.RenderbufferStorage, "glRenderbufferStorage") &&
        load(g_gl3.FramebufferRenderbuffer, "glFramebufferRenderbuffer") &&
        load(g_gl3.CheckFramebufferStatus, "glCheckFramebufferStatus") &&
        load(g_gl3.CreateShader, "glCreateShader") &&
        load(g_gl3.ShaderSource, "glShaderSource") &&
        load(g_gl3.CompileShader, "glCompileShader") &&
        load(g_gl3.GetShaderiv, "glGetShaderiv") &&
        load(g_gl3.DeleteShader, "glDeleteShader") &&
        load(g_gl3.CreateProgram, "glCreateProgram") &&
        load(g_gl3.AttachShader, "glAttachShader") &&
        load(g_gl3.LinkProgram, "glLinkProgram") &&
        load(g_gl3.GetProgramiv, "glGetProgramiv") &&
        load(g_gl3.UseProgram, "glUseProgram") &&
        load(g_gl3.GetUniformLocation, "glGetUniformLocation") &&
        load(g_gl3.UniformMatrix4fv, "glUniformMatrix4fv") &&
        load(g_gl3.Uniform3f, "glUniform3f") &&
        load(g_gl3.GenVertexArrays, "glGenVertexArrays") &&
        load(g_gl3.BindVertexArray, "glBindVertexArray") &&
        load(g_gl3.GenBuffers, "glGenBuffers") &&
        load(g_gl3.BindBuffer, "glBindBuffer") &&
        load(g_gl3.BufferData, "glBufferData") &&
        load(g_gl3.EnableVertexAttribArray, "glEnableVertexAttribArray") &&
        load(g_gl3.VertexAttribPointer, "glVertexAttribPointer");
    if (!loaded) return false;

#if defined(__APPLE__)
    const char* vsSrc =
        "#version 150\n"
        "layout(location=0) in vec3 aPos;\n"
        "layout(location=1) in vec3 aNormal;\n"
        "layout(location=2) in vec4 aColor;\n"
        "uniform mat4 uMvp;\n"
        "out vec3 vNormal;\n"
        "out vec4 vColor;\n"
        "void main() {\n"
        "  gl_Position = uMvp * vec4(aPos, 1.0);\n"
        "  vNormal = aNormal;\n"
        "  vColor = aColor;\n"
        "}\n";
    const char* fsSrc =
        "#version 150\n"
        "in vec3 vNormal;\n"
        "in vec4 vColor;\n"
        "uniform vec3 uLightDir;\n"
        "out vec4 FragColor;\n"
        "void main() {\n"
        "  float ndl = abs(dot(normalize(vNormal), normalize(uLightDir)));\n"
        "  float shade = 0.36 + 0.72 * ndl;\n"
        "  FragColor = vec4(vColor.rgb * shade, vColor.a);\n"
        "}\n";
#else
    const char* vsSrc =
        "#version 130\n"
        "in vec3 aPos;\n"
        "in vec3 aNormal;\n"
        "in vec4 aColor;\n"
        "uniform mat4 uMvp;\n"
        "out vec3 vNormal;\n"
        "out vec4 vColor;\n"
        "void main() {\n"
        "  gl_Position = uMvp * vec4(aPos, 1.0);\n"
        "  vNormal = aNormal;\n"
        "  vColor = aColor;\n"
        "}\n";
    const char* fsSrc =
        "#version 130\n"
        "in vec3 vNormal;\n"
        "in vec4 vColor;\n"
        "uniform vec3 uLightDir;\n"
        "out vec4 FragColor;\n"
        "void main() {\n"
        "  float ndl = abs(dot(normalize(vNormal), normalize(uLightDir)));\n"
        "  float shade = 0.36 + 0.72 * ndl;\n"
        "  FragColor = vec4(vColor.rgb * shade, vColor.a);\n"
        "}\n";
#endif

    auto compile = [&](GLenum type, const char* src) -> GLuint {
        GLuint sh = g_gl3.CreateShader(type);
        g_gl3.ShaderSource(sh, 1, &src, nullptr);
        g_gl3.CompileShader(sh);
        GLint ok = 0;
        g_gl3.GetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            g_gl3.DeleteShader(sh);
            return 0;
        }
        return sh;
    };

    const GLuint vs = compile(GL_VERTEX_SHADER, vsSrc);
    const GLuint fs = compile(GL_FRAGMENT_SHADER, fsSrc);
    if (!vs || !fs) {
        if (vs) g_gl3.DeleteShader(vs);
        if (fs) g_gl3.DeleteShader(fs);
        return false;
    }

    g_program3D = g_gl3.CreateProgram();
    g_gl3.AttachShader(g_program3D, vs);
    g_gl3.AttachShader(g_program3D, fs);
    g_gl3.LinkProgram(g_program3D);
    g_gl3.DeleteShader(vs);
    g_gl3.DeleteShader(fs);

    GLint linkOk = 0;
    g_gl3.GetProgramiv(g_program3D, GL_LINK_STATUS, &linkOk);
    if (!linkOk) return false;

    g_locMvp = g_gl3.GetUniformLocation(g_program3D, "uMvp");
    g_locLight = g_gl3.GetUniformLocation(g_program3D, "uLightDir");
    g_gl3.ok = true;
    return true;
}

} // namespace

uintptr_t RenderViewport3DFbo(const std::string& id,
                              int width,
                              int height,
                              const float mvp[16],
                              const float lightDir[3],
                              const float bg[4],
                              const std::vector<GpuVertex3D>& vertices,
                              bool wireframe) {
    if (width <= 0 || height <= 0 || !EnsureGl3AndShader()) return 0;

    FboTarget& t = g_fboTargets[id];
    if (t.fbo == 0 || t.w != width || t.h != height) {
        if (t.fbo) g_gl3.DeleteFramebuffers(1, &t.fbo);
        if (t.colorTex) glDeleteTextures(1, &t.colorTex);
        if (t.depthRbo) g_gl3.DeleteRenderbuffers(1, &t.depthRbo);

        t.w = width;
        t.h = height;
        g_gl3.GenFramebuffers(1, &t.fbo);
        g_gl3.BindFramebuffer(GL_FRAMEBUFFER, t.fbo);

        glGenTextures(1, &t.colorTex);
        glBindTexture(GL_TEXTURE_2D, t.colorTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        g_gl3.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.colorTex, 0);

        g_gl3.GenRenderbuffers(1, &t.depthRbo);
        g_gl3.BindRenderbuffer(GL_RENDERBUFFER, t.depthRbo);
        g_gl3.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
        g_gl3.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.depthRbo);

        if (g_gl3.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            g_gl3.BindFramebuffer(GL_FRAMEBUFFER, 0);
            return 0;
        }
        if (t.vao == 0) {
            g_gl3.GenVertexArrays(1, &t.vao);
            g_gl3.GenBuffers(1, &t.vbo);
        }
    }

    GLint prevFbo = 0;
    GLint prevViewport[4] = {};
    GLint prevProg = 0;
    GLboolean prevDepth = glIsEnabled(GL_DEPTH_TEST);
    GLboolean prevBlend = glIsEnabled(GL_BLEND);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv(GL_VIEWPORT, prevViewport);
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);

    g_gl3.BindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glViewport(0, 0, width, height);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glClearColor(bg[0], bg[1], bg[2], bg[3]);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    if (!vertices.empty()) {
        g_gl3.UseProgram(g_program3D);
        g_gl3.UniformMatrix4fv(g_locMvp, 1, GL_FALSE, mvp);
        g_gl3.Uniform3f(g_locLight, lightDir[0], lightDir[1], lightDir[2]);

        g_gl3.BindVertexArray(t.vao);
        g_gl3.BindBuffer(GL_ARRAY_BUFFER, t.vbo);
        g_gl3.BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(GpuVertex3D)), vertices.data(), GL_DYNAMIC_DRAW);

        g_gl3.EnableVertexAttribArray(0);
        g_gl3.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(GpuVertex3D), reinterpret_cast<const void*>(offsetof(GpuVertex3D, px)));
        g_gl3.EnableVertexAttribArray(1);
        g_gl3.VertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(GpuVertex3D), reinterpret_cast<const void*>(offsetof(GpuVertex3D, nx)));
        g_gl3.EnableVertexAttribArray(2);
        g_gl3.VertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(GpuVertex3D), reinterpret_cast<const void*>(offsetof(GpuVertex3D, r)));

        if (wireframe) glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(vertices.size()));
        if (wireframe) glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);

        g_gl3.BindVertexArray(0);
    }

    if (!prevDepth) glDisable(GL_DEPTH_TEST);
    if (!prevBlend) glDisable(GL_BLEND);
    g_gl3.UseProgram(static_cast<GLuint>(prevProg));
    g_gl3.BindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);

    return static_cast<uintptr_t>(t.colorTex);
}

} // namespace aui
