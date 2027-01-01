#pragma once
#include "agent/agent_link.h"
#include "platform/process.h"
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace aui {

/// Generic Agent Client Protocol (ACP, JSON-RPC 2.0 over stdio) client.
/// Connects to Antigravity (`agy acp --stdio`), OpenCode (`opencode acp`),
/// Kimi (`kimi acp`), Gemini (`gemini --acp`), and any other ACP-compatible CLI.
class AcpLink final : public AgentLink {
public:
    AgentProtocol Protocol() const override { return AgentProtocol::Acp; }

    bool Start(const ProviderConfig& config, std::string& error) override;
    bool IsRunning() const override { return m_process.IsRunning(); }
    bool IsReady() const { return m_ready; }
    bool IsTurnActive() const { return m_turnActive; }
    const std::string& SessionId() const { return m_sessionId; }
    const std::string& StatusText() const { return m_status; }

    void SendPrompt(const std::string& text) override;
    void SendPromptWithMedia(const std::string& text, const std::vector<MediaAttachment>& media);
    void Cancel() override;
    void AnswerPermission(const std::string& requestId, bool allow, const std::string& optionId = {}) override;
    std::vector<TimelineEvent> Poll() override;
    void Stop() override;

    void SetWorkingDirectory(const std::filesystem::path& cwd) { m_cwd = cwd; }
    void SetMcpBridge(const std::filesystem::path& scriptPath, const std::string& socketPath) {
        m_mcpScript = scriptPath;
        m_ipcSocket = socketPath;
    }

private:
    struct PendingPermission {
        Json rpcId;
        std::string allowOnce;
        std::string rejectOnce;
    };

public:
    struct ModeInfo {
        std::string id;
        std::string name;
        std::string description;
    };

    struct ModelInfo {
        std::string id;
        std::string name;
    };

    const std::vector<ModeInfo>& AvailableModes() const { return m_modes; }
    const std::string& CurrentMode() const { return m_currentMode; }
    const std::vector<ModelInfo>& AvailableModels() const { return m_models; }
    const std::string& CurrentModel() const { return m_currentModel; }
    const std::string& UsageSummary() const { return m_usageSummary; }
    bool BypassPermissions() const { return m_bypassPermissions; }
    void SetBypassPermissions(bool bypass);
    void SetMode(const std::string& modeId);
    void SetModel(const std::string& modelId);
    void SetResumeSessionId(const std::string& sessionId) { m_resumeSessionId = sessionId; }
    void SetSkipHistoryReplay(bool skip) { m_skipHistoryReplay = skip; }

private:

    void SendRpc(const std::string& method, Json params, std::function<void(const Json&)> onReply = {});
    void SendNotification(const std::string& method, Json params);
    void OpenSession(std::vector<TimelineEvent>& out);
    void FlushQueued();
    void HandleMessage(const Json& msg, std::vector<TimelineEvent>& out);
    void HandleSessionUpdate(const Json& update, std::vector<TimelineEvent>& out);
    void HandlePermissionRequest(const Json& msg, std::vector<TimelineEvent>& out);

    ChildProcess m_process;
    std::filesystem::path m_cwd = std::filesystem::current_path();
    std::filesystem::path m_mcpScript;
    std::string m_ipcSocket;
    std::map<int, std::function<void(const Json&)>> m_callbacks;
    std::map<std::string, PendingPermission> m_permissions;
    std::vector<ModeInfo> m_modes;
    std::vector<ModelInfo> m_models;
    std::string m_currentMode;
    std::string m_currentModel;
    std::string m_pendingMode;
    std::string m_pendingModel;
    std::string m_modeConfigId;
    std::string m_modelConfigId;
    std::string m_resumeSessionId;
    std::string m_usageSummary;
    bool m_bypassPermissions = false;
    bool m_skipHistoryReplay = false;
    bool m_isLoadingHistory = false;
    struct QueuedPrompt {
        std::string text;
        std::vector<MediaAttachment> media;
    };

    std::vector<QueuedPrompt> m_queuedPrompts;
    std::vector<TimelineEvent> m_pendingEvents;
    std::string m_sessionId;
    std::string m_status = "disconnected";
    int m_nextId = 1;
    int m_activePromptId = -1;
    bool m_ready = false;
    bool m_turnActive = false;
};

} // namespace aui
