#include "platform/process.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <csignal>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace aui {

ChildProcess::~ChildProcess() { Stop(); }

#if !defined(_WIN32)

bool ChildProcess::Start(const std::filesystem::path& program,
                         const std::vector<std::string>& args,
                         const std::filesystem::path& cwd) {
    Stop();

    int stdinPipe[2] = {-1, -1};
    int stdoutPipe[2] = {-1, -1};
    if (pipe(stdinPipe) != 0) return false;
    if (pipe(stdoutPipe) != 0) {
        close(stdinPipe[0]);
        close(stdinPipe[1]);
        return false;
    }

    const pid_t pid = fork();
    if (pid < 0) {
        close(stdinPipe[0]);
        close(stdinPipe[1]);
        close(stdoutPipe[0]);
        close(stdoutPipe[1]);
        return false;
    }

    if (pid == 0) {
        dup2(stdinPipe[0], STDIN_FILENO);
        dup2(stdoutPipe[1], STDOUT_FILENO);
        close(stdinPipe[0]);
        close(stdinPipe[1]);
        close(stdoutPipe[0]);
        close(stdoutPipe[1]);

        if (!cwd.empty()) {
            if (chdir(cwd.c_str()) != 0) _exit(126);
        }

        std::vector<char*> argv;
        argv.reserve(args.size() + 2);
        std::string progStr = program.string();
        argv.push_back(progStr.data());
        std::vector<std::string> copy = args;
        for (std::string& arg : copy) argv.push_back(arg.data());
        argv.push_back(nullptr);

        execvp(progStr.c_str(), argv.data());
        _exit(127);
    }

    close(stdinPipe[0]);
    close(stdoutPipe[1]);
    m_pid = static_cast<int>(pid);
    m_stdinFd = stdinPipe[1];
    m_stdoutFd = stdoutPipe[0];
    const int flags = fcntl(m_stdoutFd, F_GETFL, 0);
    if (flags >= 0) fcntl(m_stdoutFd, F_SETFL, flags | O_NONBLOCK);
    m_pendingRead.clear();
    m_exitCode = 0;
    return true;
}

bool ChildProcess::IsRunning() const {
    if (m_pid <= 0) return false;
    int status = 0;
    const pid_t result = waitpid(static_cast<pid_t>(m_pid), &status, WNOHANG);
    if (result == 0) return true;
    if (result == m_pid) {
        if (WIFEXITED(status)) m_exitCode = WEXITSTATUS(status);
        else if (WIFSIGNALED(status)) m_exitCode = 128 + WTERMSIG(status);
    }
    return false;
}

bool ChildProcess::SendLine(const std::string& line) {
    if (m_stdinFd < 0) return false;
    std::string payload = line;
    payload.push_back('\n');
    size_t written = 0;
    while (written < payload.size()) {
        const ssize_t n = write(m_stdinFd, payload.data() + written, payload.size() - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        written += static_cast<size_t>(n);
    }
    return true;
}

std::vector<std::string> ChildProcess::ReadLines() {
    std::vector<std::string> lines;
    if (m_stdoutFd < 0) return lines;
    char buffer[4096];
    for (;;) {
        const ssize_t n = read(m_stdoutFd, buffer, sizeof(buffer));
        if (n > 0) {
            m_pendingRead.append(buffer, static_cast<size_t>(n));
        } else {
            break;
        }
    }
    size_t pos = 0;
    while ((pos = m_pendingRead.find('\n')) != std::string::npos) {
        std::string line = m_pendingRead.substr(0, pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        m_pendingRead.erase(0, pos + 1);
    }
    return lines;
}

void ChildProcess::Stop() {
    if (m_stdinFd >= 0) {
        close(m_stdinFd);
        m_stdinFd = -1;
    }
    if (m_stdoutFd >= 0) {
        close(m_stdoutFd);
        m_stdoutFd = -1;
    }
    if (m_pid > 0) {
        kill(static_cast<pid_t>(m_pid), SIGTERM);
        int status = 0;
        waitpid(static_cast<pid_t>(m_pid), &status, 0);
        m_pid = -1;
    }
    m_pendingRead.clear();
}

#else

bool ChildProcess::Start(const std::filesystem::path& program,
                         const std::vector<std::string>& args,
                         const std::filesystem::path& cwd) {
    Stop();
    SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE stdinRead = nullptr, stdinWrite = nullptr;
    HANDLE stdoutRead = nullptr, stdoutWrite = nullptr;
    if (!CreatePipe(&stdinRead, &stdinWrite, &sa, 0)) return false;
    if (!CreatePipe(&stdoutRead, &stdoutWrite, &sa, 0)) {
        CloseHandle(stdinRead);
        CloseHandle(stdinWrite);
        return false;
    }
    SetHandleInformation(stdinWrite, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(stdoutRead, HANDLE_FLAG_INHERIT, 0);

    std::string cmd = "\"" + program.string() + "\"";
    for (const std::string& arg : args) {
        cmd += " \"" + arg + "\"";
    }

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = stdinRead;
    si.hStdOutput = stdoutWrite;
    si.hStdError = stdoutWrite;

    PROCESS_INFORMATION pi{};
    const std::string cwdStr = cwd.empty() ? std::string() : cwd.string();
    const BOOL ok = CreateProcessA(
        nullptr, cmd.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, cwdStr.empty() ? nullptr : cwdStr.c_str(), &si, &pi);

    CloseHandle(stdinRead);
    CloseHandle(stdoutWrite);
    if (!ok) {
        CloseHandle(stdinWrite);
        CloseHandle(stdoutRead);
        return false;
    }
    CloseHandle(pi.hThread);
    m_process = pi.hProcess;
    m_stdinWrite = stdinWrite;
    m_stdoutRead = stdoutRead;
    m_pendingRead.clear();
    m_exitCode = 0;
    return true;
}

bool ChildProcess::IsRunning() const {
    if (!m_process) return false;
    DWORD code = 0;
    if (!GetExitCodeProcess(static_cast<HANDLE>(m_process), &code)) return false;
    if (code == STILL_ACTIVE) return true;
    m_exitCode = static_cast<int>(code);
    return false;
}

bool ChildProcess::SendLine(const std::string& line) {
    if (!m_stdinWrite) return false;
    const std::string payload = line + "\n";
    DWORD written = 0;
    return WriteFile(static_cast<HANDLE>(m_stdinWrite), payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr) != 0;
}

std::vector<std::string> ChildProcess::ReadLines() {
    std::vector<std::string> lines;
    if (!m_stdoutRead) return lines;
    DWORD available = 0;
    while (PeekNamedPipe(static_cast<HANDLE>(m_stdoutRead), nullptr, 0, nullptr, &available, nullptr) && available > 0) {
        char buf[4096];
        DWORD readBytes = 0;
        if (!ReadFile(static_cast<HANDLE>(m_stdoutRead), buf, sizeof(buf), &readBytes, nullptr) || readBytes == 0) break;
        m_pendingRead.append(buf, readBytes);
    }
    size_t pos = 0;
    while ((pos = m_pendingRead.find('\n')) != std::string::npos) {
        std::string line = m_pendingRead.substr(0, pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        m_pendingRead.erase(0, pos + 1);
    }
    return lines;
}

void ChildProcess::Stop() {
    if (m_stdinWrite) {
        CloseHandle(static_cast<HANDLE>(m_stdinWrite));
        m_stdinWrite = nullptr;
    }
    if (m_stdoutRead) {
        CloseHandle(static_cast<HANDLE>(m_stdoutRead));
        m_stdoutRead = nullptr;
    }
    if (m_process) {
        TerminateProcess(static_cast<HANDLE>(m_process), 0);
        CloseHandle(static_cast<HANDLE>(m_process));
        m_process = nullptr;
    }
    m_pendingRead.clear();
}

#endif

} // namespace aui
