#include "agent/http_link.h"

namespace aui {

bool HttpLink::Start(const ProviderConfig& config, std::string& error) {
    Stop();
    if (m_script.empty() || !std::filesystem::is_regular_file(m_script)) {
        error = "HTTP bridge script not found: " + m_script.string();
        m_status = "error";
        return false;
    }
    m_endpoint = config.endpoint;
    if (!m_process.Start("python3", {m_script.string()})) {
        error = "Failed to start python3 HTTP bridge";
        m_status = "error";
        return false;
    }
    const Json initMsg = {
        {"type", "init"},
        {"endpoint", m_endpoint},
        {"apiKey", m_apiKey},
        {"model", m_model},
    };
    m_process.SendLine(initMsg.dump());
    m_status = "ready";
    return true;
}

void HttpLink::SendPrompt(const std::string& text) {
    if (!m_process.IsRunning()) {
        m_pendingEvents.push_back({"error", "HTTP bridge is not running."});
        return;
    }
    m_turnActive = true;
    m_status = "thinking";
    const Json msg = {{"type", "prompt"}, {"text", text}};
    m_process.SendLine(msg.dump());
}

void HttpLink::SetModel(const std::string& model) {
    m_model = model;
    if (m_process.IsRunning()) {
        m_process.SendLine(Json({{"type", "model"}, {"model", model}}).dump());
    }
}

void HttpLink::Cancel() {
    m_turnActive = false;
    m_status = "ready";
}

std::vector<TimelineEvent> HttpLink::Poll() {
    std::vector<TimelineEvent> out;
    out.swap(m_pendingEvents);
    for (const std::string& line : m_process.ReadLines()) {
        if (line.empty()) continue;
        try {
            const Json msg = Json::parse(line);
            const std::string kind = msg.value("kind", "");
            const std::string text = msg.value("text", "");
            if (kind == "done" || kind == "error") {
                m_turnActive = false;
                m_status = "ready";
            }
            if (!kind.empty()) out.push_back({kind, text});
        } catch (...) {
            continue;
        }
    }
    return out;
}

void HttpLink::Stop() {
    m_process.Stop();
    m_pendingEvents.clear();
    m_turnActive = false;
    m_status = "disconnected";
}

} // namespace aui
