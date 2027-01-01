#pragma once
#include <cstdint>
#include <functional>
#include <json.hpp>
#include <string>

namespace aui {

using Json = nlohmann::json;

/// Non-blocking local IPC server (Unix domain socket on POSIX).
/// Allows `python/aui_mcp.py`, CLI scripts, and external agents to invoke
/// any operation in OperationRegistry using newline-delimited JSON.
class RemoteChannel {
public:
    using Handler = std::function<Json(const std::string& method, const Json& params)>;

    RemoteChannel() = default;
    ~RemoteChannel();

    RemoteChannel(const RemoteChannel&) = delete;
    RemoteChannel& operator=(const RemoteChannel&) = delete;

    bool Start(const std::string& socketPath, std::string& error);
    void Poll(const Handler& handler);
    void Stop();

    const std::string& SocketPath() const { return m_socketPath; }
    bool IsOpen() const { return m_listenFd >= 0; }

private:
    std::string m_socketPath;
    intptr_t m_listenFd = -1;
};

} // namespace aui
