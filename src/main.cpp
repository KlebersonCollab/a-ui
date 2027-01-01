#include "app/app.h"
#include "platform/gpu.h"
#include "ui/theme.h"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace {

std::filesystem::path ResolveExePath(const char* argv0) {
    namespace fs = std::filesystem;
    std::error_code ec;
#if defined(_WIN32)
    std::vector<wchar_t> buf(MAX_PATH);
    while (true) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) break;
        if (len < buf.size() - 1) {
            return fs::weakly_canonical(fs::path(std::wstring(buf.data(), len)), ec);
        }
        buf.resize(buf.size() * 2);
    }
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size > 0) {
        std::string buf(size, '\0');
        if (_NSGetExecutablePath(buf.data(), &size) == 0) {
            return fs::weakly_canonical(fs::path(buf.c_str()), ec);
        }
    }
#else
    const fs::path selfExe = fs::read_symlink("/proc/self/exe", ec);
    if (!ec && !selfExe.empty()) {
        return fs::weakly_canonical(selfExe, ec);
    }
    ec.clear();
#endif
    return fs::weakly_canonical(fs::path(argv0), ec);
}

int RegisterCli(const char* argv0) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path exePath = ResolveExePath(argv0);
    if (exePath.empty()) {
        std::cerr << "Could not resolve executable path.\n";
        return 1;
    }

#if defined(_WIN32)
    std::cout << "Add this folder to your PATH to run `aui` anywhere:\n  "
              << exePath.parent_path().string() << "\n";
    return 0;
#else
    const char* home = std::getenv("HOME");
    if (!home) {
        std::cerr << "HOME is not set.\n";
        return 1;
    }
    const fs::path binDir = fs::path(home) / ".local" / "bin";
    fs::create_directories(binDir, ec);
    const fs::path linkPath = binDir / "aui";
    fs::remove(linkPath, ec);
    fs::create_symlink(exePath, linkPath, ec);
    if (ec) {
        std::cerr << "Failed to create symlink " << linkPath << ": " << ec.message() << "\n";
        return 1;
    }

    // Install GNOME/KDE desktop entry so the launcher, dock, and Alt+Tab show A-UI's icon.
    const fs::path appsDir = fs::path(home) / ".local" / "share" / "applications";
    fs::create_directories(appsDir, ec);
    const fs::path iconPng = exePath.parent_path() / "assets" / "icon.png";
    const fs::path iconJpg = exePath.parent_path() / "assets" / "icon.jpg";
    const fs::path iconPath = fs::is_regular_file(iconPng, ec) ? iconPng : iconJpg;
    const fs::path desktopFile = appsDir / "aui.desktop";
    std::ofstream out(desktopFile, std::ios::trunc);
    if (out) {
        out << "[Desktop Entry]\n"
            << "Name=A-UI\n"
            << "Comment=Malleable GPU-rendered agent workbench\n"
            << "Exec=" << exePath.string() << "\n"
            << "Icon=" << iconPath.string() << "\n"
            << "Terminal=false\n"
            << "Type=Application\n"
            << "Categories=Development;Utility;\n"
            << "StartupWMClass=aui\n";
    }

    std::cout << "Registered: " << linkPath.string() << " -> " << exePath.string() << "\n";
    std::cout << "Desktop entry: " << desktopFile.string() << "\n";
    return 0;
#endif
}

void PrintHelp() {
    std::cout << "A-UI - Malleable GPU-rendered agent workbench\n\n"
              << "Usage: aui [workspace] [options]\n\n"
              << "Options:\n"
              << "  --operations   Print the exposed operation registry as JSON\n"
              << "  --register     Install `aui` command into your user bin directory\n"
              << "  --safe         Start kernel without loading mods or services\n"
              << "  --headless     Run background host (IPC + services + ACP) without a GPU window\n"
              << "  --help         Show this help\n";
}

} // namespace

int main(int argc, char** argv) {
    aui::RuntimeOptions options;
    bool printOperations = false;
    bool headless = false;
    bool explicitWorkspace = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            PrintHelp();
            return 0;
        }
        if (arg == "--register") {
            return RegisterCli(argv[0]);
        }
        if (arg == "--operations") {
            printOperations = true;
        } else if (arg == "--safe") {
            options.safeMode = true;
        } else if (arg == "--headless") {
            headless = true;
        } else if (!arg.starts_with("-")) {
            options.workspace = arg;
            explicitWorkspace = true;
        }
    }

    const std::filesystem::path exePath = ResolveExePath(argv[0]);
    if (!exePath.empty()) {
        options.exePath = exePath;
        options.appDir = exePath.parent_path();
    }

    options.manifest = aui::LoadAppManifest(options.appDir);
    if (options.manifest.loaded && !explicitWorkspace && !options.manifest.workspace.empty()) {
        const std::filesystem::path ws(options.manifest.workspace);
        options.workspace = ws.is_absolute() ? ws : (options.appDir / ws);
    }
    {
        std::error_code wsEc;
        const std::filesystem::path absWs = std::filesystem::weakly_canonical(options.workspace, wsEc);
        if (!wsEc && !absWs.empty()) {
            options.workspace = absWs;
        }
    }

    aui::App app(options);

    if (printOperations) {
        std::cout << app.Registry().DescribeAll().dump(2) << "\n";
        return 0;
    }

    app.StartRuntimeServices();

    if (headless) {
        std::cout << "A-UI headless host running (IPC: " << app.SocketPath() << "). Press Ctrl+C to stop." << std::endl;
        for (;;) {
            app.Tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    aui::GpuWindow* window = aui::CreateGpuWindow();
    std::string error;
    std::string iconPath;
    if (!options.manifest.icon.empty()) {
        const std::filesystem::path ip(options.manifest.icon);
        iconPath = (ip.is_absolute() ? ip : (options.appDir / ip)).string();
    }
    const std::string iniPath = (options.workspace / "layout.ini").string();
    if (!window->Open({options.manifest.name, options.manifest.width, options.manifest.height, iniPath, iconPath}, error)) {
        std::cerr << error << "\n";
        return 1;
    }

    aui::ApplyTheme(app.Theme());
    app.SetWindowControls({
        [window]() { window->Minimize(); },
        [window]() { window->ToggleMaximize(); },
        [window]() { window->RequestClose(); },
        [window]() { return window->IsMaximized(); },
        [window](float h, float l, float r, float c0, float c1) { window->SetTitleBarDrag(h, l, r, c0, c1); },
    });

    while (window->PollEvents() && !app.IsRestartRequested()) {
        window->BeginFrame();
        app.Draw(window->BackendName());
        const auto& bg = app.Theme().bg;
        window->EndFrame({bg[0], bg[1], bg[2], bg[3]});
    }

    window->Close();
    return 0;
}
