#include "remote/channel.h"

#if !defined(_WIN32)
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace aui {

RemoteChannel::~RemoteChannel() { Stop(); }

#if !defined(_WIN32)

bool RemoteChannel::Start(const std::string& socketPath, std::string& error) {
    Stop();
    m_socketPath = socketPath;

    m_listenFd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (m_listenFd < 0) {
        error = std::string("socket() failed: ") + std::strerror(errno);
        return false;
    }

    const int flags = fcntl(m_listenFd, F_GETFL, 0);
    if (flags >= 0) fcntl(m_listenFd, F_SETFL, flags | O_NONBLOCK);

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (socketPath.size() >= sizeof(addr.sun_path)) {
        error = "Socket path too long: " + socketPath;
        Stop();
        return false;
    }
    std::strncpy(addr.sun_path, socketPath.c_str(), sizeof(addr.sun_path) - 1);
    unlink(socketPath.c_str());

    if (bind(m_listenFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        error = std::string("bind() failed: ") + std::strerror(errno);
        Stop();
        return false;
    }

    if (listen(m_listenFd, 8) != 0) {
        error = std::string("listen() failed: ") + std::strerror(errno);
        Stop();
        return false;
    }
    return true;
}

void RemoteChannel::Poll(const Handler& handler) {
    if (m_listenFd < 0) return;

    for (int i = 0; i < 8; ++i) {
        const int clientFd = accept(m_listenFd, nullptr, nullptr);
        if (clientFd < 0) break;

        // Read one newline-delimited JSON request with a short wait.
        std::string line;
        char buf[4096];
        for (int tries = 0; tries < 50; ++tries) {
            const ssize_t n = recv(clientFd, buf, sizeof(buf), MSG_DONTWAIT);
            if (n > 0) {
                line.append(buf, static_cast<size_t>(n));
                if (line.find('\n') != std::string::npos) break;
            } else if (n == 0) {
                break;
            } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
                break;
            } else {
                usleep(1000);
            }
        }

        if (const size_t nl = line.find('\n'); nl != std::string::npos) line.resize(nl);
        Json reply;
        if (line.empty()) {
            reply = {{"ok", false}, {"error", "Empty request"}};
        } else {
            try {
                const Json req = Json::parse(line);
                const std::string method = req.value("method", "");
                const Json params = req.contains("params") && req["params"].is_object()
                    ? req["params"]
                    : Json::object();
                const Json result = handler(method, params);
                reply = {{"ok", true}, {"result", result}};
            } catch (const std::exception& e) {
                reply = {{"ok", false}, {"error", e.what()}};
            }
        }

        const std::string payload = reply.dump() + "\n";
        size_t sent = 0;
        while (sent < payload.size()) {
            const ssize_t n = send(clientFd, payload.data() + sent, payload.size() - sent, MSG_NOSIGNAL);
            if (n <= 0) break;
            sent += static_cast<size_t>(n);
        }
        close(clientFd);
    }
}

void RemoteChannel::Stop() {
    if (m_listenFd >= 0) {
        close(m_listenFd);
        m_listenFd = -1;
    }
    if (!m_socketPath.empty()) {
        unlink(m_socketPath.c_str());
        m_socketPath.clear();
    }
}

#else
#include <windows.h>

bool RemoteChannel::Start(const std::string& socketPath, std::string& error) {
    Stop();
    m_socketPath = socketPath.starts_with("\\\\.\\pipe\\") ? socketPath : ("\\\\.\\pipe\\" + socketPath);
    HANDLE pipe = CreateNamedPipeA(
        m_socketPath.c_str(),
        PIPE_ACCESS_DUPLEX,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_NOWAIT,
        1, 65536, 65536, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
        error = "CreateNamedPipeA failed";
        return false;
    }
    m_listenFd = static_cast<int>(reinterpret_cast<intptr_t>(pipe));
    return true;
}

void RemoteChannel::Poll(const Handler& handler) {
    if (m_listenFd < 0) return;
    HANDLE pipe = reinterpret_cast<HANDLE>(static_cast<intptr_t>(m_listenFd));
    DWORD avail = 0;
    if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) return;
    std::string line;
    char buf[4096];
    DWORD readBytes = 0;
    while (ReadFile(pipe, buf, sizeof(buf), &readBytes, nullptr) && readBytes > 0) {
        line.append(buf, readBytes);
        if (line.find('\n') != std::string::npos) break;
    }
    if (const size_t nl = line.find('\n'); nl != std::string::npos) line.resize(nl);
    Json reply;
    try {
        const Json req = Json::parse(line);
        const Json params = req.contains("params") && req["params"].is_object() ? req["params"] : Json::object();
        reply = {{"ok", true}, {"result", handler(req.value("method", ""), params)}};
    } catch (const std::exception& e) {
        reply = {{"ok", false}, {"error", e.what()}};
    }
    const std::string payload = reply.dump() + "\n";
    DWORD written = 0;
    WriteFile(pipe, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
    FlushFileBuffers(pipe);
    DisconnectNamedPipe(pipe);
    ConnectNamedPipe(pipe, nullptr);
}

void RemoteChannel::Stop() {
    if (m_listenFd >= 0) {
        CloseHandle(reinterpret_cast<HANDLE>(static_cast<intptr_t>(m_listenFd)));
        m_listenFd = -1;
    }
    m_socketPath.clear();
}

#endif

} // namespace aui
