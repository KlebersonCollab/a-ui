#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>

#if !defined(_WIN32)
#include <csignal>
#include <unistd.h>
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace {

bool IsPidAlive(long pid) {
    if (pid <= 0) return false;
#if !defined(_WIN32)
    return kill(static_cast<pid_t>(pid), 0) == 0;
#else
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (!h) return false;
    const DWORD res = WaitForSingleObject(h, 0);
    CloseHandle(h);
    return res == WAIT_TIMEOUT;
#endif
}

void CopyDirIfExists(const fs::path& src, const fs::path& dst) {
    std::error_code ec;
    if (!fs::is_directory(src, ec)) return;
    fs::create_directories(dst, ec);
    fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
}

bool ReplaceFileWithRetry(const fs::path& src, const fs::path& dst, std::error_code& ec) {
    for (int attempt = 0; attempt < 20; ++attempt) {
#if defined(_WIN32)
        if (MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            ec.clear();
            return true;
        }
        ec = std::error_code(static_cast<int>(GetLastError()), std::system_category());
#else
        fs::rename(src, dst, ec);
        if (!ec) return true;
#endif
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }
    return false;
}

bool SamePath(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::exists(a, ec) && fs::exists(b, ec)) {
        if (fs::equivalent(a, b, ec) && !ec) return true;
    }
    return fs::weakly_canonical(a, ec) == fs::weakly_canonical(b, ec);
}

void CopyFileWithRetry(const fs::path& src, const fs::path& dst) {
    std::error_code ec;
    if (!fs::is_regular_file(src, ec)) return;
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec)) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }
}

void SpawnApp(const fs::path& exe, const std::string& workspace) {
#if !defined(_WIN32)
    const pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (workspace.empty()) {
            execl(exe.c_str(), exe.c_str(), nullptr);
        } else {
            execl(exe.c_str(), exe.c_str(), workspace.c_str(), nullptr);
        }
        _exit(127);
    }
#else
    std::string cmd = "\"" + exe.string() + "\"";
    if (!workspace.empty()) cmd += " \"" + workspace + "\"";
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
#endif
}

} // namespace

/// Companion updater for A-UI (similar to NextEditor's nextupdate).
/// Usage: aui-update <pid> <source_exe> <target_exe> [workspace]
int main(int argc, char** argv) {
    if (argc < 4) {
        std::cerr << "Usage: aui-update <pid> <source_exe> <target_exe> [workspace]\n";
        return 1;
    }

    const long pid = std::strtol(argv[1], nullptr, 10);
    const fs::path sourceExe = argv[2];
    const fs::path targetExe = argv[3];
    const std::string workspace = argc >= 5 ? argv[4] : "";

    // Wait up to 10s for the running A-UI instance to exit cleanly.
    for (int i = 0; i < 100 && IsPidAlive(pid); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::error_code ec;
    fs::create_directories(targetExe.parent_path(), ec);
    const fs::path srcDir = sourceExe.parent_path();
    const fs::path dstDir = targetExe.parent_path();

    if (!SamePath(sourceExe, targetExe)) {
        const fs::path backupExe = fs::path(targetExe.string() + ".prev");
        if (fs::is_regular_file(targetExe, ec)) {
            CopyFileWithRetry(targetExe, backupExe);
        }

        const fs::path tmpExe = fs::path(targetExe.string() + ".new");
        if (!fs::copy_file(sourceExe, tmpExe, fs::copy_options::overwrite_existing, ec)) {
            std::cerr << "Failed to copy new build: " << ec.message() << "\n";
            SpawnApp(targetExe, workspace);
            return 1;
        }
#if !defined(_WIN32)
        fs::permissions(tmpExe, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read | fs::perms::others_exec, ec);
#endif
        if (!ReplaceFileWithRetry(tmpExe, targetExe, ec)) {
            CopyFileWithRetry(sourceExe, targetExe);
            fs::remove(tmpExe, ec);
        }

        // Keep python/, assets/, marketplace/, and SDL3.dll (Windows) in sync beside the executable.
        if (!SamePath(srcDir, dstDir)) {
            CopyDirIfExists(srcDir / "python", dstDir / "python");
            CopyDirIfExists(srcDir / "assets", dstDir / "assets");
            CopyDirIfExists(srcDir / "marketplace", dstDir / "marketplace");
#if defined(_WIN32)
            CopyFileWithRetry(srcDir / "SDL3.dll", dstDir / "SDL3.dll");
#endif
        }
    }

    SpawnApp(targetExe, workspace);
    return 0;
}
