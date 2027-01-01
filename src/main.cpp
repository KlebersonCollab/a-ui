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

namespace {

int RegisterCli(const char* argv0) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path exePath = fs::weakly_canonical(fs::path(argv0), ec);
    if (ec || exePath.empty()) {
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
        }
    }

    std::error_code ec;
    const std::filesystem::path exePath = std::filesystem::weakly_canonical(std::filesystem::path(argv[0]), ec);
    if (!ec && !exePath.empty()) {
        options.exePath = exePath;
        options.appDir = exePath.parent_path();
    }

    aui::App app(options);

    if (printOperations) {
        std::cout << app.Registry().DescribeAll().dump(2) << "\n";
        return 0;
    }

    app.StartRuntimeServices();

    if (headless) {
        std::cout << "A-UI headless host running (IPC: " << app.SocketPath() << "). Press Ctrl+C to stop.\n";
        for (;;) {
            app.Tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    aui::GpuWindow* window = aui::CreateGpuWindow();
    std::string error;
    if (!window->Open({"A-UI", 1280, 780}, error)) {
        std::cerr << error << "\n";
        return 1;
    }

    aui::ApplyTheme(app.Theme());

    while (window->PollEvents() && !app.IsRestartRequested()) {
        window->BeginFrame();
        app.Draw(window->BackendName());
        const auto& bg = app.Theme().bg;
        window->EndFrame({bg[0], bg[1], bg[2], bg[3]});
    }

    window->Close();
    return 0;
}
