#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace aui {

/// Cross-platform child process wrapper (POSIX + Win32) with stdio pipes.
/// Used by ACP agent links, isolated services (crons/backends), and MCP bridges.
class ChildProcess {
public:
    ChildProcess() = default;
    ~ChildProcess();

    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;

    bool Start(const std::filesystem::path& program,
               const std::vector<std::string>& args,
               const std::filesystem::path& cwd = {});
    bool IsRunning() const;
    bool SendLine(const std::string& line);
    std::vector<std::string> ReadLines();
    void Stop();
    int ExitCode() const { return m_exitCode; }

private:
#if defined(_WIN32)
    void* m_process = nullptr;
    void* m_stdinWrite = nullptr;
    void* m_stdoutRead = nullptr;
#else
    int m_pid = -1;
    int m_stdinFd = -1;
    int m_stdoutFd = -1;
#endif
    std::string m_pendingRead;
    mutable int m_exitCode = 0;
};

} // namespace aui
