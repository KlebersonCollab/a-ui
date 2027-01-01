#pragma once
#include <json.hpp>
#include <string>
#include <vector>

namespace aui {

using Json = nlohmann::json;

enum class AgentProtocol {
    Acp,    // Antigravity (agy acp --stdio), OpenCode, Kimi, Gemini
    Claude, // Claude Code stream-json
    Http,   // 9Router / OpenAI-compatible HTTP endpoints
};

struct ProviderConfig {
    std::string id;
    std::string name;
    AgentProtocol protocol = AgentProtocol::Acp;
    std::string command;
    std::vector<std::string> args;
    std::string endpoint; // for Http providers like 9Router
};

struct MediaAttachment {
    std::string kind = "image"; // "image", "audio", "video", "file"
    std::string mimeType = "image/png";
    std::string label;
    std::string path; // optional file path (used for video/resource_link)
    std::string base64Data;
    size_t byteSize = 0;
};

/// Neutral timeline event produced by any AgentLink implementation.
struct TimelineEvent {
    std::string kind; // "text", "thought", "tool_call", "tool_result", "permission", "status", "error", "done"
    std::string text;
    Json payload = Json::object();
};

/// Agnostic interface implemented by ACP, Claude, and HTTP agent adapters.
/// Phase 2 implements AcpLink (starting with Antigravity).
class AgentLink {
public:
    virtual ~AgentLink() = default;

    virtual AgentProtocol Protocol() const = 0;
    virtual bool Start(const ProviderConfig& config, std::string& error) = 0;
    virtual bool IsRunning() const = 0;
    virtual void SendPrompt(const std::string& text) = 0;
    virtual void Cancel() = 0;
    virtual void AnswerPermission(const std::string& requestId, bool allow, const std::string& optionId = {}) = 0;
    virtual std::vector<TimelineEvent> Poll() = 0;
    virtual void Stop() = 0;
};

} // namespace aui
