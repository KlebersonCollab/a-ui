#pragma once
#include "agent/agent_link.h"
#include "platform/process.h"
#include <filesystem>
#include <string>
#include <vector>

namespace aui {

/// OpenAI-compatible HTTP agent adapter (9Router, Ollama, OpenRouter, vLLM).
/// Uses `python/http_agent.py` as an isolated stdlib-only worker process.
class HttpLink final : public AgentLink {
public:
    AgentProtocol Protocol() const override { return AgentProtocol::Http; }

    bool Start(const ProviderConfig& config, std::string& error) override;
    bool IsRunning() const override { return m_process.IsRunning(); }
    void SendPrompt(const std::string& text) override;
    void Cancel() override;
    void AnswerPermission(const std::string&, bool, const std::string& = {}) override {}
    std::vector<TimelineEvent> Poll() override;
    void Stop() override;

    void SetBridgeScript(const std::filesystem::path& path) { m_script = path; }
    void SetModel(const std::string& model);
    void SetApiKey(const std::string& key) { m_apiKey = key; }

    const std::string& CurrentModel() const { return m_model; }
    const std::string& StatusText() const { return m_status; }
    bool IsTurnActive() const { return m_turnActive; }

private:
    ChildProcess m_process;
    std::filesystem::path m_script;
    std::string m_endpoint;
    std::string m_apiKey;
    std::string m_model;
    std::string m_status = "disconnected";
    std::vector<TimelineEvent> m_pendingEvents;
    bool m_turnActive = false;
};

} // namespace aui
