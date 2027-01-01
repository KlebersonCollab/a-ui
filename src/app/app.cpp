#include "app/app.h"
#include "platform/gpu.h"
#include "ui/markdown.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "misc/cpp/imgui_stdlib.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>

#if !defined(_WIN32)
#include <unistd.h>
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef StartService
#undef StartService
#endif
#endif

namespace aui {
namespace {

std::filesystem::path GlobalConfigDir() {
#if defined(_WIN32)
    if (const char* appData = std::getenv("APPDATA")) return std::filesystem::path(appData) / "A-UI";
#else
    if (const char* home = std::getenv("HOME")) return std::filesystem::path(home) / ".config" / "a-ui";
#endif
    return {};
}

std::filesystem::path GlobalConfigPath() {
    const std::filesystem::path dir = GlobalConfigDir();
    return dir.empty() ? std::filesystem::path{} : (dir / "config.json");
}

const char* UpdaterBinaryName() {
#if defined(_WIN32)
    return "aui-update.exe";
#else
    return "aui-update";
#endif
}

bool SpawnUpdaterProcess(const std::filesystem::path& updater,
                         const std::filesystem::path& sourceExe,
                         const std::filesystem::path& targetExe,
                         const std::filesystem::path& workspace,
                         std::string& error) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(updater, ec)) {
        error = "Updater binary not found: " + updater.string();
        return false;
    }
    if (!std::filesystem::is_regular_file(sourceExe, ec)) {
        error = "New binary not found: " + sourceExe.string();
        return false;
    }
    const std::string srcStr = sourceExe.string();
    const std::string dstStr = targetExe.string();
    const std::filesystem::path absWs = std::filesystem::absolute(workspace, ec);
    const std::string wsStr = (ec || absWs.empty()) ? workspace.string() : absWs.string();

#if !defined(_WIN32)
    const std::string pidStr = std::to_string(getpid());
    const pid_t pid = fork();
    if (pid < 0) {
        error = "Failed to fork updater process.";
        return false;
    }
    if (pid == 0) {
        setsid();
        execl(updater.c_str(), updater.c_str(), pidStr.c_str(), srcStr.c_str(), dstStr.c_str(), wsStr.c_str(), nullptr);
        _exit(127);
    }
    return true;
#else
    const std::string pidStr = std::to_string(GetCurrentProcessId());
    std::string cmd = "\"" + updater.string() + "\" " + pidStr + " \"" + srcStr + "\" \"" + dstStr + "\" \"" + wsStr + "\"";
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const DWORD flags = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP;
    if (!CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, flags, nullptr, nullptr, &si, &pi)) {
        error = "Failed to launch updater process (Win32 error " + std::to_string(GetLastError()) + ").";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
#endif
}

#if defined(_WIN32)
bool RunHiddenProcessWindows(std::string cmd, std::string* capturedOut, DWORD& exitCode) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;
    if (capturedOut) {
        if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) return false;
        SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
    }

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    if (capturedOut) {
        si.dwFlags |= STARTF_USESTDHANDLES;
        si.hStdOutput = writePipe;
        si.hStdError = nullptr;
        si.hStdInput = nullptr;
    }

    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, capturedOut ? TRUE : FALSE,
                                   CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    if (writePipe) CloseHandle(writePipe);
    if (!ok) {
        if (readPipe) CloseHandle(readPipe);
        return false;
    }

    if (capturedOut && readPipe) {
        char buf[1024];
        DWORD readBytes = 0;
        while (ReadFile(readPipe, buf, sizeof(buf), &readBytes, nullptr) && readBytes > 0) {
            capturedOut->append(buf, readBytes);
        }
        CloseHandle(readPipe);
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

std::string EscapePowerShellSingleQuoted(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\'') out += "''";
        else out.push_back(c);
    }
    return out;
}
#endif

std::string TruncateUtf8(const std::string& s, size_t maxBytes) {
    if (s.size() <= maxBytes) return s;
    size_t n = maxBytes;
    // Stop before any multi-byte character cut by maxBytes so UTF-8 stays valid.
    if ((static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) {
        while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    }
    return s.substr(0, n);
}

std::string Base64Encode(const std::vector<uint8_t>& data) {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    for (size_t i = 0; i < data.size(); i += 3) {
        const uint32_t b0 = data[i];
        const uint32_t b1 = (i + 1 < data.size()) ? data[i + 1] : 0;
        const uint32_t b2 = (i + 2 < data.size()) ? data[i + 2] : 0;
        const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kTable[(triple >> 18) & 0x3F]);
        out.push_back(kTable[(triple >> 12) & 0x3F]);
        out.push_back((i + 1 < data.size()) ? kTable[(triple >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < data.size()) ? kTable[triple & 0x3F] : '=');
    }
    return out;
}

} // namespace

AppManifest LoadAppManifest(const std::filesystem::path& appDir) {
    AppManifest m;
    const std::filesystem::path path = appDir / "app.json";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return m;
    std::ifstream in(path);
    if (!in) return m;
    try {
        const Json j = Json::parse(in);
        if (!j.is_object()) return m;
        m.loaded = true;
        m.offerRegister = false; // Standalone packaged apps shouldn't prompt to register A-UI globally.
        if (j.contains("name") && j["name"].is_string() && !j["name"].get<std::string>().empty()) {
            m.name = j["name"].get<std::string>();
        }
        if (j.contains("icon") && j["icon"].is_string()) m.icon = j["icon"].get<std::string>();
        if (j.contains("workspace") && j["workspace"].is_string()) m.workspace = j["workspace"].get<std::string>();
        if (j.contains("accent") && j["accent"].is_string()) m.accent = j["accent"].get<std::string>();
        if (j.contains("githubRepo") && j["githubRepo"].is_string()) m.githubRepo = j["githubRepo"].get<std::string>();
        if (j.contains("width") && j["width"].is_number_integer()) m.width = std::max(320, j["width"].get<int>());
        if (j.contains("height") && j["height"].is_number_integer()) m.height = std::max(240, j["height"].get<int>());
        if (j.contains("showChat") && j["showChat"].is_boolean()) m.showChat = j["showChat"].get<bool>();
        if (j.contains("showWorkbench") && j["showWorkbench"].is_boolean()) m.showWorkbench = j["showWorkbench"].get<bool>();
        if (j.contains("showMenuBar") && j["showMenuBar"].is_boolean()) m.showMenuBar = j["showMenuBar"].get<bool>();
        if (j.contains("showSidebar") && j["showSidebar"].is_boolean()) m.showSidebar = j["showSidebar"].get<bool>();
        else if (!m.showWorkbench) m.showSidebar = false;
        if (j.contains("includeGlobals") && j["includeGlobals"].is_boolean()) m.includeGlobals = j["includeGlobals"].get<bool>();
        else if (!m.showWorkbench) m.includeGlobals = false;
        if (j.contains("enableAgent") && j["enableAgent"].is_boolean()) m.enableAgent = j["enableAgent"].get<bool>();
        if (j.contains("offerRegister") && j["offerRegister"].is_boolean()) m.offerRegister = j["offerRegister"].get<bool>();
    } catch (...) {
        // Ignore malformed app.json and run with default workbench settings.
    }
    return m;
}

App::App(RuntimeOptions options) : m_options(std::move(options)) {
    std::error_code ec;
    std::filesystem::create_directories(m_options.workspace / "mods", ec);
    std::filesystem::create_directories(m_options.workspace / "services", ec);

    if (!m_options.manifest.accent.empty()) {
        ParseHexColor(m_options.manifest.accent, m_theme.accent);
    }
    if (!m_options.manifest.githubRepo.empty()) {
        m_githubRepo = m_options.manifest.githubRepo;
    }
    if (!m_options.manifest.showWorkbench) {
        m_showRegistry = false;
        m_showServices = false;
        m_showMods = false;
    }

    m_messages.push_back({
        "system",
        m_options.safeMode
            ? "A-UI started in safe mode (agent, MCP, mods, and services paused). Core kernel intact."
            : "A-UI ready (GPU-rendered + MCP + Python 3.14 mods + Services). Commands: /ops, /theme #RRGGBB, /reconnect, /reload",
    });

    RegisterCoreOperations();
    LoadState();
    LoadCustomProviders();
    if (m_options.manifest.offerRegister && !m_dismissedRegisterForever && !IsRegisteredOnSystem()) {
        m_showRegisterOffer = true;
    }
    if (!m_options.exePath.empty()) {
        std::error_code tec;
        m_startedExeTime = std::filesystem::last_write_time(m_options.exePath, tec);
    }
    if (!m_activeChatId.empty() && std::filesystem::is_regular_file(m_options.workspace / "chats" / (m_activeChatId + ".json"))) {
        std::ifstream in(m_options.workspace / "chats" / (m_activeChatId + ".json"));
        if (in) {
            try {
                const Json j = Json::parse(in);
                m_messages.clear();
                if (j.contains("messages") && j["messages"].is_array()) {
                    for (const Json& m : j["messages"]) {
                        std::vector<std::string> imgKeys;
                        if (m.contains("imagePaths") && m["imagePaths"].is_array()) {
                            for (const Json& kp : m["imagePaths"]) {
                                if (kp.is_string()) imgKeys.push_back(kp.get<std::string>());
                            }
                        }
                        m_messages.push_back({m.value("role", "system"), m.value("text", ""), std::move(imgKeys)});
                    }
                }
                m_activeChatTitle = j.value("title", "");
                m_activeProvider = j.value("provider", m_activeProvider);
                m_scrollToBottom = true;
            } catch (...) {
                // Keep default welcome message on parse error.
            }
        }
    } else {
        m_activeChatId = "chat-" + std::to_string(std::time(nullptr));
    }
}

App::~App() {
    SaveActiveChat();
    SaveState();
    if (m_terminal) m_terminal->Stop();
    if (m_agent) m_agent->Stop();
    m_services.StopAll();
    m_mods.Stop();
    m_channel.Stop();
}

void App::StartTerminalShell() {
    if (!m_terminal) m_terminal = std::make_unique<ChildProcess>();
    m_terminal->Stop();
    if (m_terminalShell.empty()) {
#if defined(_WIN32)
        m_terminalShell = "powershell.exe";
#else
        const char* envShell = std::getenv("SHELL");
        m_terminalShell = (envShell && *envShell) ? envShell : "/bin/bash";
#endif
    }
#if defined(_WIN32)
    const std::vector<std::string> args = {"-NoLogo"};
#else
    const std::vector<std::string> args = {"-i"};
#endif
    if (m_terminal->Start(m_terminalShell, args, m_options.workspace)) {
        m_terminalLines.push_back("[terminal] started " + m_terminalShell);
    } else {
        m_terminalLines.push_back("[terminal] failed to start " + m_terminalShell);
    }
    m_terminalScroll = true;
}

void App::SendTerminalCommand(const std::string& cmd) {
    if (!m_terminal || !m_terminal->IsRunning()) {
        StartTerminalShell();
    }
    m_terminalLines.push_back("$ " + cmd);
    if (m_terminal) m_terminal->SendLine(cmd);
    m_terminalScroll = true;
}

void App::LoadCustomProviders() {
    m_customProviders.clear();
    const std::filesystem::path cfgPath = m_options.workspace / "providers.json";
    std::ifstream in(cfgPath);
    if (!in) return;
    try {
        const Json list = Json::parse(in);
        if (!list.is_array()) return;
        for (const Json& p : list) {
            ProviderConfig cfg;
            cfg.id = p.value("id", "");
            cfg.name = p.value("name", cfg.id);
            cfg.command = p.value("command", "");
            cfg.endpoint = p.value("endpoint", "");
            const std::string proto = p.value("protocol", "acp");
            cfg.protocol = (proto == "http") ? AgentProtocol::Http : AgentProtocol::Acp;
            if (p.contains("args") && p["args"].is_array()) {
                for (const Json& a : p["args"]) {
                    if (a.is_string()) cfg.args.push_back(a.get<std::string>());
                }
            }
            if (!cfg.id.empty() && (!cfg.command.empty() || !cfg.endpoint.empty())) {
                m_customProviders.push_back(std::move(cfg));
            }
        }
    } catch (...) {
        // Ignore malformed providers.json
    }
}

void App::SaveActiveChat() const {
    if (m_activeChatId.empty() || m_messages.empty()) return;
    std::error_code ec;
    const std::filesystem::path dir = m_options.workspace / "chats";
    std::filesystem::create_directories(dir, ec);
    Json msgs = Json::array();
    for (const ChatMessage& m : m_messages) {
        Json jm = {{"role", m.role}, {"text", m.text}};
        if (!m.imageKeys.empty()) jm["imagePaths"] = m.imageKeys;
        msgs.push_back(std::move(jm));
    }
    const Json j = {
        {"id", m_activeChatId},
        {"title", m_activeChatTitle},
        {"provider", m_activeProvider},
        {"sessionId", m_agent ? m_agent->SessionId() : ""},
        {"messages", std::move(msgs)},
    };
    std::ofstream out(dir / (m_activeChatId + ".json"), std::ios::trunc);
    if (out) out << j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << "\n";
    m_chatsDirty = true;
}

std::string App::ChatTitleOf(const std::string& chatId) const {
    const std::filesystem::path path = m_options.workspace / "chats" / (chatId + ".json");
    std::ifstream in(path);
    if (!in) return chatId;
    try {
        const Json j = Json::parse(in);
        const std::string t = j.value("title", "");
        return t.empty() ? chatId : t;
    } catch (...) {
        return chatId;
    }
}

Json App::ListChats() const {
    const auto now = std::chrono::steady_clock::now();
    if (!m_chatsDirty && (now - m_lastChatListRefresh) < std::chrono::seconds(2)) {
        // Keep active flag fresh without touching disk.
        for (Json& item : m_cachedChats) {
            item["active"] = (item.value("id", "") == m_activeChatId);
        }
        return m_cachedChats;
    }
    Json list = Json::array();
    std::error_code ec;
    const std::filesystem::path dir = m_options.workspace / "chats";
    if (std::filesystem::is_directory(dir, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file() || entry.path().extension() != ".json") continue;
            const std::string id = entry.path().stem().string();
            const std::filesystem::path mediaDir = dir / "media" / id;
            const bool hasMedia = std::filesystem::is_directory(mediaDir, ec);
            list.push_back({
                {"id", id},
                {"title", ChatTitleOf(id)},
                {"active", id == m_activeChatId},
                {"hasMedia", hasMedia},
            });
        }
    }
    m_cachedChats = std::move(list);
    m_lastChatListRefresh = now;
    m_chatsDirty = false;
    return m_cachedChats;
}

bool App::DeleteChat(const std::string& chatId, std::string& error) {
    if (chatId.empty() || chatId.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos) {
        error = "Invalid chat id";
        return false;
    }
    std::error_code ec;
    const std::filesystem::path chatsDir = m_options.workspace / "chats";
    const bool removedJson = std::filesystem::remove(chatsDir / (chatId + ".json"), ec);
    std::filesystem::remove_all(chatsDir / "media" / chatId, ec);
    if (!removedJson) {
        error = "Chat not found: " + chatId;
        return false;
    }
    if (chatId == m_activeChatId) {
        m_activeChatId = "chat-" + std::to_string(std::time(nullptr));
        m_activeChatTitle.clear();
        m_messages.clear();
        m_permissions.clear();
        m_messages.push_back({"system", "Deleted previous chat and its media. Started a new chat."});
        SaveState();
        ConnectActiveProvider();
    }
    return true;
}

void App::LoadChat(const std::string& chatId) {
    SaveActiveChat();
    const std::filesystem::path path = m_options.workspace / "chats" / (chatId + ".json");
    std::ifstream in(path);
    if (!in) return;
    try {
        const Json j = Json::parse(in);
        m_activeChatId = j.value("id", chatId);
        m_activeChatTitle = j.value("title", "");
        m_activeProvider = j.value("provider", m_activeProvider);
        m_messages.clear();
        if (j.contains("messages") && j["messages"].is_array()) {
            for (const Json& m : j["messages"]) {
                std::vector<std::string> imgKeys;
                if (m.contains("imagePaths") && m["imagePaths"].is_array()) {
                    for (const Json& kp : m["imagePaths"]) {
                        if (kp.is_string()) imgKeys.push_back(kp.get<std::string>());
                    }
                }
                m_messages.push_back({m.value("role", "system"), m.value("text", ""), std::move(imgKeys)});
            }
        }
        SaveState();
        ConnectActiveProvider();
        m_scrollToBottom = true;
    } catch (...) {
        // Ignore malformed chat file
    }
}

void App::NewChat() {
    SaveActiveChat();
    m_activeChatId = "chat-" + std::to_string(std::time(nullptr));
    m_activeChatTitle.clear();
    m_messages.clear();
    m_permissions.clear();
    m_messages.push_back({"system", "New chat started (" + m_activeChatId + ")."});
    SaveState();
    ConnectActiveProvider();
    m_scrollToBottom = true;
}

void App::LoadState() {
    // 1. Load global preferences first so they persist across workspaces.
    const std::filesystem::path globalPath = GlobalConfigPath();
    if (!globalPath.empty()) {
        std::ifstream gin(globalPath);
        if (gin) {
            try {
                const Json g = Json::parse(gin);
                if (g.contains("githubRepo") && g["githubRepo"].is_string()) {
                    m_githubRepo = g["githubRepo"].get<std::string>();
                }
                if (g.contains("autoCheckUpdates") && g["autoCheckUpdates"].is_boolean()) {
                    m_autoCheckUpdates = g["autoCheckUpdates"].get<bool>();
                }
                if (g.contains("dismissedRegister") && g["dismissedRegister"].is_boolean()) {
                    m_dismissedRegisterForever = g["dismissedRegister"].get<bool>();
                }
            } catch (...) {
                // Ignore malformed global config.
            }
        }
    }

    // 2. Load workspace-specific state.
    const std::filesystem::path statePath = m_options.workspace / "state.json";
    std::ifstream in(statePath);
    if (!in) return;
    try {
        const Json s = Json::parse(in);
        if (s.contains("panels") && s["panels"].is_object()) {
            const Json& p = s["panels"];
            m_showRegistry = p.value("registry", m_showRegistry);
            m_showServices = p.value("services", m_showServices);
            m_showMods = p.value("mods", m_showMods);
            m_showTerminal = p.value("terminal", m_showTerminal);
            m_sidebarOpen = p.value("sidebarOpen", m_sidebarOpen);
            m_sidebarTab = p.value("sidebarTab", m_sidebarTab);
        }
        if (s.contains("modPanels") && s["modPanels"].is_object()) {
            m_mods.SetPanelStates(s["modPanels"]);
        }
        if (s.contains("modSettings") && s["modSettings"].is_object()) {
            m_mods.SetModSettings(s["modSettings"]);
        }
        if (s.contains("accent") && s["accent"].is_string()) {
            ParseHexColor(s["accent"].get<std::string>(), m_theme.accent);
        }
        if (s.contains("provider") && s["provider"].is_string()) {
            m_activeProvider = s["provider"].get<std::string>();
        }
        if (s.contains("mode") && s["mode"].is_string()) {
            m_savedMode = s["mode"].get<std::string>();
        }
        if (s.contains("model") && s["model"].is_string()) {
            m_savedModel = s["model"].get<std::string>();
        }
        if (s.contains("activeChatId") && s["activeChatId"].is_string()) {
            m_activeChatId = s["activeChatId"].get<std::string>();
        }
        if (s.contains("githubRepo") && s["githubRepo"].is_string()) {
            const std::string wsRepo = s["githubRepo"].get<std::string>();
            if (!wsRepo.empty()) m_githubRepo = wsRepo;
        }
        if (m_githubRepo.empty() && s.contains("autoCheckUpdates") && s["autoCheckUpdates"].is_boolean()) {
            m_autoCheckUpdates = s["autoCheckUpdates"].get<bool>();
        }
        if (s.value("dismissedRegister", false)) {
            m_dismissedRegisterForever = true;
        }
        m_savedBypass = s.value("bypassPermissions", false);
    } catch (...) {
        // Ignore malformed state file and fall back to defaults.
    }
}

void App::SaveState() const {
    std::error_code ec;
    std::filesystem::create_directories(m_options.workspace, ec);
    char hex[10] = {};
    std::snprintf(hex, sizeof(hex), "#%02x%02x%02x",
                  static_cast<int>(m_theme.accent[0] * 255.0f + 0.5f),
                  static_cast<int>(m_theme.accent[1] * 255.0f + 0.5f),
                  static_cast<int>(m_theme.accent[2] * 255.0f + 0.5f));
    const std::string modeToSave = m_agent ? m_agent->CurrentMode() : m_savedMode;
    const std::string modelToSave = m_agent ? m_agent->CurrentModel() : m_savedModel;
    const bool bypassToSave = m_agent ? m_agent->BypassPermissions() : m_savedBypass;
    const Json s = {
        {"panels", {
            {"registry", m_showRegistry},
            {"services", m_showServices},
            {"mods", m_showMods},
            {"terminal", m_showTerminal},
            {"sidebarOpen", m_sidebarOpen},
            {"sidebarTab", m_sidebarTab},
        }},
        {"modPanels", m_mods.GetPanelStates()},
        {"modSettings", m_mods.GetModSettings()},
        {"accent", std::string(hex)},
        {"provider", m_activeProvider},
        {"mode", modeToSave},
        {"model", modelToSave},
        {"activeChatId", m_activeChatId},
        {"githubRepo", m_githubRepo},
        {"autoCheckUpdates", m_autoCheckUpdates},
        {"dismissedRegister", m_dismissedRegisterForever},
        {"bypassPermissions", bypassToSave},
    };
    std::ofstream out(m_options.workspace / "state.json", std::ios::trunc);
    if (out) out << s.dump(2) << "\n";

    // Persist global settings across all workspaces.
    const std::filesystem::path globalDir = GlobalConfigDir();
    if (!globalDir.empty()) {
        std::filesystem::create_directories(globalDir, ec);
        const Json g = {
            {"githubRepo", m_githubRepo},
            {"autoCheckUpdates", m_autoCheckUpdates},
            {"dismissedRegister", m_dismissedRegisterForever},
        };
        std::ofstream gout(globalDir / "config.json", std::ios::trunc);
        if (gout) gout << g.dump(2) << "\n";
    }
}

std::filesystem::path App::FindPythonFile(const std::filesystem::path& rel) const {
    const std::filesystem::path besideExe = m_options.appDir / rel;
    if (std::filesystem::exists(besideExe)) return besideExe;
    const std::filesystem::path inCwd = std::filesystem::current_path() / rel;
    if (std::filesystem::exists(inCwd)) return inCwd;
    return besideExe;
}

void App::StartRuntimeServices() {
    if (m_runtimeStarted || m_options.safeMode) return;
    m_runtimeStarted = true;

    // 1. Local IPC channel for MCP server & scripts.
#if !defined(_WIN32)
    const std::string sockPath = "/tmp/aui-" + std::to_string(getpid()) + ".sock";
#else
    const std::string sockPath = "aui-" + std::to_string(GetCurrentProcessId());
#endif
    std::string ipcErr;
    if (!m_channel.Start(sockPath, ipcErr)) {
        m_messages.push_back({"error", "IPC channel failed: " + ipcErr});
    }

    // 2. Embedded Python 3.14 mods host (bundled python/runtime/ first, then system libpython).
    // Supports both global mods (~/.config/a-ui/mods or %APPDATA%/A-UI/mods) and local workspace/mods/.
    std::filesystem::path globalModsDir;
    if (m_options.manifest.includeGlobals) {
#if defined(_WIN32)
        if (const char* appData = std::getenv("APPDATA")) globalModsDir = std::filesystem::path(appData) / "A-UI" / "mods";
#else
        if (const char* home = std::getenv("HOME")) globalModsDir = std::filesystem::path(home) / ".config" / "a-ui" / "mods";
#endif
        if (!globalModsDir.empty()) {
            std::error_code gec;
            std::filesystem::create_directories(globalModsDir, gec);
        }
    }

    m_mods.Configure(
        m_options.workspace / "mods",
        FindPythonFile("python/mods"),
        [this](const std::string& name, const Json& params) { return m_registry.Call(*this, name, params); },
        [this](const std::string& level, const std::string& text) {
            m_messages.push_back({level == "error" ? "error" : "system", "[mod] " + text});
            m_scrollToBottom = true;
        },
        globalModsDir,
        FindPythonFile("python/runtime"));
    std::string modErr;
    if (!m_mods.Start(modErr)) {
        m_messages.push_back({"error", "Python mod host unavailable: " + modErr});
    }

    // 3. Isolated background services supervisor (crons / daemons).
    // Supports both local workspace/services/ and global ~/.config/a-ui/services/.
    const std::filesystem::path globalServicesDir = (!m_options.manifest.includeGlobals || GlobalConfigDir().empty())
        ? std::filesystem::path{}
        : (GlobalConfigDir() / "services");
    m_services.Configure(m_options.workspace / "services", globalServicesDir, FindPythonFile("python/runtime/python.exe"));
    m_services.LoadAll();

    // 4. Connect default ACP agent with auto-injected A-UI MCP server.
    if (m_options.manifest.enableAgent) {
        ConnectActiveProvider();
    }
}

void App::ConnectActiveProvider() {
    m_streamingAssistant = false;
    m_streamingThought = false;
    m_permissions.clear();
    m_agent = std::make_unique<AcpLink>();
    m_agent->SetWorkingDirectory(m_options.workspace);
    m_agent->SetMcpBridge(FindPythonFile("python/aui_mcp.py"), m_channel.SocketPath());
    if (!m_activeChatId.empty()) {
        std::ifstream in(m_options.workspace / "chats" / (m_activeChatId + ".json"));
        if (in) {
            try {
                const Json j = Json::parse(in);
                const std::string sid = j.value("sessionId", "");
                if (!sid.empty()) {
                    m_agent->SetResumeSessionId(sid);
                    m_agent->SetSkipHistoryReplay(!m_messages.empty());
                }
            } catch (...) {
            }
        }
    }
    if (!m_savedModel.empty()) {
        m_agent->SetModel(m_savedModel);
    }
    if (m_savedBypass) {
        m_agent->SetBypassPermissions(true);
    } else if (!m_savedMode.empty()) {
        m_agent->SetMode(m_savedMode);
    }

    ProviderConfig cfg;
    cfg.id = m_activeProvider;
    cfg.protocol = AgentProtocol::Acp;
    if (m_activeProvider == "antigravity") {
        cfg.name = "Antigravity (ACP)";
        cfg.command = "agy";
        cfg.args = {"acp", "--stdio"};
    } else if (m_activeProvider == "kimi") {
        cfg.name = "Kimi (ACP)";
        cfg.command = "kimi";
        cfg.args = {"acp"};
    } else if (m_activeProvider == "opencode") {
        cfg.name = "OpenCode (ACP)";
        cfg.command = "opencode";
        cfg.args = {"acp"};
    } else if (m_activeProvider == "gemini") {
        cfg.name = "Gemini (ACP)";
        cfg.command = "gemini";
        cfg.args = {"--acp"};
    } else {
        bool found = false;
        for (const ProviderConfig& custom : m_customProviders) {
            if (custom.id == m_activeProvider) {
                cfg = custom;
                found = true;
                break;
            }
        }
        if (!found) {
            m_messages.push_back({"system", "Provider '" + m_activeProvider + "' not found. Switched to Antigravity (ACP)."});
            m_activeProvider = "antigravity";
            cfg.name = "Antigravity (ACP)";
            cfg.command = "agy";
            cfg.args = {"acp", "--stdio"};
        }
    }

    if (cfg.protocol == AgentProtocol::Http) {
        m_agent.reset();
        m_httpAgent = std::make_unique<HttpLink>();
        m_httpAgent->SetBridgeScript(FindPythonFile("python/http_agent.py"));
        if (!m_savedModel.empty()) m_httpAgent->SetModel(m_savedModel);
        std::string error;
        if (!m_httpAgent->Start(cfg, error)) {
            m_messages.push_back({"error", error});
            m_scrollToBottom = true;
        }
        return;
    }
    if (m_httpAgent) {
        m_httpAgent->Stop();
        m_httpAgent.reset();
    }

    std::string error;
    if (!m_agent->Start(cfg, error)) {
        m_messages.push_back({"error", error});
        m_scrollToBottom = true;
    }
}

void App::CheckForBuildUpdate() {
    if (m_updateAvailable || m_options.exePath.empty()) return;
    const auto now = std::chrono::steady_clock::now();
    if (now - m_lastUpdateCheck < std::chrono::seconds(5)) return;
    m_lastUpdateCheck = now;

    std::error_code ec;
    if (!std::filesystem::is_regular_file(m_options.exePath, ec)) return;
    const auto currentTime = std::filesystem::last_write_time(m_options.exePath, ec);
    if (!ec && currentTime > m_startedExeTime) {
        m_updateAvailable = true;
        m_messages.push_back({"system", "A new build is ready. Click 'Restart to update' in the top bar to apply it without losing state."});
        m_scrollToBottom = true;
    }
}

void App::InstallRemoteUpdate() {
#if !defined(_WIN32)
    const std::string stageDir = "/tmp/aui-release-update";
    const std::string archive = stageDir + "/release.tar.gz";
    const std::string dlCmd =
        "rm -rf " + stageDir + " && mkdir -p " + stageDir +
        " && python3 - <<'PY'\n"
        "import urllib.request\n"
        "req = urllib.request.Request(" + Json(m_remoteUpdateUrl).dump() + ", headers={'User-Agent': 'a-ui'})\n"
        "open('" + archive + "', 'wb').write(urllib.request.urlopen(req, timeout=60).read())\n"
        "PY\n"
        "tar -xzf " + archive + " -C " + stageDir;
    if (std::system(dlCmd.c_str()) != 0) {
        m_messages.push_back({"error", "Failed to download release " + m_remoteUpdateTag});
        m_scrollToBottom = true;
        return;
    }
    SaveActiveChat();
    SaveState();
    const std::filesystem::path updater = m_options.appDir / UpdaterBinaryName();
    const std::filesystem::path newExe = std::filesystem::path(stageDir) / "aui";
    std::string err;
    if (SpawnUpdaterProcess(updater, newExe, m_options.exePath, m_options.workspace, err)) {
        m_restartRequested = true;
    } else {
        m_messages.push_back({"error", "Update downloaded but restart failed: " + err});
        m_scrollToBottom = true;
    }
#else
    std::error_code ec;
    const std::filesystem::path stageDir = std::filesystem::temp_directory_path(ec) / "aui-release-update";
    std::filesystem::remove_all(stageDir, ec);
    std::filesystem::create_directories(stageDir, ec);
    const std::filesystem::path archive = stageDir / "release.zip";

    DWORD exitCode = 1;
    bool ran = false;
    const std::filesystem::path bundledPy = FindPythonFile("python/runtime/python.exe");
    if (std::filesystem::is_regular_file(bundledPy, ec)) {
        const std::filesystem::path scriptPath = stageDir / "dl_update.py";
        {
            std::ofstream script(scriptPath, std::ios::trunc);
            script << "import urllib.request, zipfile\n"
                   << "req = urllib.request.Request(" << Json(m_remoteUpdateUrl).dump() << ", headers={'User-Agent': 'a-ui'})\n"
                   << "data = urllib.request.urlopen(req, timeout=60).read()\n"
                   << "open(" << Json(archive.string()).dump() << ", 'wb').write(data)\n"
                   << "with zipfile.ZipFile(" << Json(archive.string()).dump() << ", 'r') as zf:\n"
                   << "    zf.extractall(" << Json(stageDir.string()).dump() << ")\n";
        }
        const std::string cmd = "\"" + bundledPy.string() + "\" \"" + scriptPath.string() + "\"";
        ran = RunHiddenProcessWindows(cmd, nullptr, exitCode);
    } else {
        const std::string psCmd =
            "powershell.exe -NoProfile -NonInteractive -Command \""
            "$ProgressPreference='SilentlyContinue'; "
            "Invoke-WebRequest -Uri '" + EscapePowerShellSingleQuoted(m_remoteUpdateUrl) +
            "' -OutFile '" + EscapePowerShellSingleQuoted(archive.string()) + "'; "
            "Expand-Archive -Path '" + EscapePowerShellSingleQuoted(archive.string()) +
            "' -DestinationPath '" + EscapePowerShellSingleQuoted(stageDir.string()) + "' -Force\"";
        ran = RunHiddenProcessWindows(psCmd, nullptr, exitCode);
    }

    if (!ran || exitCode != 0) {
        m_messages.push_back({"error", "Failed to download release " + m_remoteUpdateTag});
        m_scrollToBottom = true;
        return;
    }

    SaveActiveChat();
    SaveState();
    const std::filesystem::path updater = m_options.appDir / UpdaterBinaryName();
    const std::filesystem::path newExe = stageDir / "aui.exe";
    std::string err;
    if (SpawnUpdaterProcess(updater, newExe, m_options.exePath, m_options.workspace, err)) {
        m_restartRequested = true;
    } else {
        m_messages.push_back({"error", "Update downloaded but restart failed: " + err});
        m_scrollToBottom = true;
    }
#endif
}

void App::TriggerRestartToUpdate() {
    SaveActiveChat();
    SaveState();
    const std::filesystem::path updater = m_options.appDir / UpdaterBinaryName();
    std::string err;
    if (SpawnUpdaterProcess(updater, m_options.exePath, m_options.exePath, m_options.workspace, err)) {
        m_restartRequested = true;
    } else {
        m_messages.push_back({"error", "Restart to update failed: " + err});
        m_scrollToBottom = true;
    }
}

namespace {
std::mutex g_remoteCheckMutex;
bool g_remoteCheckDone = false;
bool g_remoteCheckSilent = false;
std::string g_remoteCheckResult;
} // namespace

void App::CheckForRemoteUpdateAsync(bool silentIfUpToDate) {
    if (m_githubRepo.empty()) return;
    const std::string repo = m_githubRepo;
#if defined(_WIN32)
    const std::string assetName = "a-ui-windows-x64.zip";
    const std::filesystem::path bundledPy = FindPythonFile("python/runtime/python.exe");
#elif defined(__APPLE__)
    const std::string assetName = "a-ui-macos-arm64.tar.gz";
#else
    const std::string assetName = "a-ui-linux-x64.tar.gz";
#endif
    std::thread([repo, assetName, silentIfUpToDate
#if defined(_WIN32)
                 , bundledPy
#endif
    ]() {
        std::string out;
#if !defined(_WIN32)
        const std::string cmd =
            "python3 - <<'PY'\n"
            "import urllib.request, urllib.error, json\n"
            "hdr = {'User-Agent': 'a-ui'}\n"
            "repo = " + Json(repo).dump() + "\n"
            "want = " + Json(assetName).dump() + "\n"
            "try:\n"
            "    req = urllib.request.Request('https://github.com/' + repo + '/releases/latest', headers=hdr, method='HEAD')\n"
            "    with urllib.request.urlopen(req, timeout=6) as r:\n"
            "        final_url = r.geturl()\n"
            "    tag = final_url.rstrip('/').split('/tag/')[-1] if '/tag/' in final_url else ''\n"
            "    if tag:\n"
            "        url = 'https://github.com/' + repo + '/releases/download/' + tag + '/' + want\n"
            "        print(json.dumps({'tag': tag, 'url': url}))\n"
            "    else:\n"
            "        d = json.loads(urllib.request.urlopen(urllib.request.Request('https://api.github.com/repos/' + repo + '/releases/latest', headers=hdr), timeout=6).read())\n"
            "        tag = d.get('tag_name', '')\n"
            "        url = next((a.get('browser_download_url','') for a in d.get('assets',[]) if a.get('name') == want), '')\n"
            "        print(json.dumps({'tag': tag, 'url': url}))\n"
            "except urllib.error.HTTPError as e:\n"
            "    print(json.dumps({'error': 'GitHub HTTP ' + str(e.code)}))\n"
            "except Exception as ex:\n"
            "    print(json.dumps({'error': str(ex)}))\n"
            "PY\n";
        FILE* pipe = popen(cmd.c_str(), "r");
        if (pipe) {
            char buf[1024];
            while (fgets(buf, sizeof(buf), pipe)) out += buf;
            pclose(pipe);
        }
#else
        DWORD exitCode = 1;
        std::error_code ec;
        if (std::filesystem::is_regular_file(bundledPy, ec)) {
            const std::filesystem::path scriptPath = std::filesystem::temp_directory_path(ec) / "aui_check_update.py";
            {
                std::ofstream script(scriptPath, std::ios::trunc);
                script << "import urllib.request, urllib.error, json\n"
                       << "hdr = {'User-Agent': 'a-ui'}\n"
                       << "repo = " << Json(repo).dump() << "\n"
                       << "want = " << Json(assetName).dump() << "\n"
                       << "try:\n"
                       << "    req = urllib.request.Request('https://github.com/' + repo + '/releases/latest', headers=hdr, method='HEAD')\n"
                       << "    with urllib.request.urlopen(req, timeout=6) as r:\n"
                       << "        final_url = r.geturl()\n"
                       << "    tag = final_url.rstrip('/').split('/tag/')[-1] if '/tag/' in final_url else ''\n"
                       << "    if tag:\n"
                       << "        url = 'https://github.com/' + repo + '/releases/download/' + tag + '/' + want\n"
                       << "        print(json.dumps({'tag': tag, 'url': url}))\n"
                       << "    else:\n"
                       << "        d = json.loads(urllib.request.urlopen(urllib.request.Request('https://api.github.com/repos/' + repo + '/releases/latest', headers=hdr), timeout=6).read())\n"
                       << "        tag = d.get('tag_name', '')\n"
                       << "        url = next((a.get('browser_download_url','') for a in d.get('assets',[]) if a.get('name') == want), '')\n"
                       << "        print(json.dumps({'tag': tag, 'url': url}))\n"
                       << "except urllib.error.HTTPError as e:\n"
                       << "    print(json.dumps({'error': 'GitHub HTTP ' + str(e.code)}))\n"
                       << "except Exception as ex:\n"
                       << "    print(json.dumps({'error': str(ex)}))\n";
            }
            const std::string cmd = "\"" + bundledPy.string() + "\" \"" + scriptPath.string() + "\"";
            RunHiddenProcessWindows(cmd, &out, exitCode);
        } else {
            const std::string psCmd =
                "powershell.exe -NoProfile -NonInteractive -Command \""
                "$ErrorActionPreference='Stop'; "
                "try { "
                "$d = Invoke-RestMethod -Uri 'https://api.github.com/repos/" + EscapePowerShellSingleQuoted(repo) + "/releases/latest' -Headers @{'User-Agent'='a-ui'} -TimeoutSec 6; "
                "$a = $d.assets | Where-Object { $_.name -eq '" + EscapePowerShellSingleQuoted(assetName) + "' } | Select-Object -First 1; "
                "@{tag=[string]$d.tag_name; url=[string]$a.browser_download_url} | ConvertTo-Json -Compress "
                "} catch { @{error=[string]$_.Exception.Message} | ConvertTo-Json -Compress }\"";
            RunHiddenProcessWindows(psCmd, &out, exitCode);
        }
#endif
        std::lock_guard<std::mutex> lock(g_remoteCheckMutex);
        g_remoteCheckResult = std::move(out);
        g_remoteCheckSilent = silentIfUpToDate;
        g_remoteCheckDone = true;
    }).detach();
}

void App::Tick() {
    CheckForBuildUpdate();
    if (m_autoCheckUpdates && !m_githubRepo.empty()) {
        const auto now = std::chrono::steady_clock::now();
        if (!m_didStartupRemoteCheck && (now - m_appStartTime) >= std::chrono::seconds(5)) {
            m_didStartupRemoteCheck = true;
            m_lastRemoteCheck = now;
            CheckForRemoteUpdateAsync(true);
        } else if (m_didStartupRemoteCheck && (now - m_lastRemoteCheck) >= std::chrono::hours(6)) {
            m_lastRemoteCheck = now;
            CheckForRemoteUpdateAsync(true);
        }
    }
    {
        std::string raw;
        bool silent = false;
        bool hasResult = false;
        {
            std::lock_guard<std::mutex> lock(g_remoteCheckMutex);
            if (g_remoteCheckDone) {
                raw = std::move(g_remoteCheckResult);
                silent = g_remoteCheckSilent;
                g_remoteCheckDone = false;
                hasResult = true;
            }
        }
        if (hasResult) {
            try {
                const Json info = Json::parse(raw);
                if (!info.contains("error")) {
                    const std::string tag = info.value("tag", "");
                    const std::string url = info.value("url", "");
                    if (!tag.empty() && tag != std::string("v") + AUI_VERSION && !url.empty()) {
                        m_remoteUpdateTag = tag;
                        m_remoteUpdateUrl = url;
                        m_messages.push_back({"system", "Update available: " + tag + " (current: v" AUI_VERSION "). Click 'Upgrade to " + tag + "' in the top bar."});
                        m_scrollToBottom = true;
                    } else if (!silent) {
                        m_messages.push_back({"system", "Up to date (current: v" AUI_VERSION ", latest: " + tag + ")."});
                        m_scrollToBottom = true;
                    }
                }
            } catch (...) {}
        }
    }
    m_channel.Poll([this](const std::string& method, const Json& params) {
        return m_registry.Call(*this, method, params);
    });
    m_mods.Tick();
    m_services.Tick();
    if (m_agent) {
        for (const TimelineEvent& ev : m_agent->Poll()) {
            HandleAgentEvent(ev);
        }
    }
    if (m_httpAgent) {
        for (const TimelineEvent& ev : m_httpAgent->Poll()) {
            HandleAgentEvent(ev);
        }
    }
    if (m_terminal) {
        for (const std::string& raw : m_terminal->ReadLines()) {
            // Strip ANSI escape sequences so shell prompts and git output read cleanly.
            std::string clean;
            clean.reserve(raw.size());
            for (size_t i = 0; i < raw.size(); ++i) {
                if (raw[i] == '\x1b' && i + 1 < raw.size() && raw[i + 1] == '[') {
                    i += 2;
                    while (i < raw.size() && !(raw[i] >= '@' && raw[i] <= '~')) ++i;
                    continue;
                }
                if (raw[i] != '\r') clean.push_back(raw[i]);
            }
            m_terminalLines.push_back(std::move(clean));
            if (m_terminalLines.size() > 500) {
                m_terminalLines.erase(m_terminalLines.begin(), m_terminalLines.begin() + static_cast<std::ptrdiff_t>(m_terminalLines.size() - 500));
            }
            m_terminalScroll = true;
        }
    }
}

void App::HandleAgentEvent(const TimelineEvent& ev) {
    if (ev.kind == "text") {
        m_streamingThought = false;
        if (!m_streamingAssistant || m_messages.empty() || m_messages.back().role != "assistant") {
            m_messages.push_back({"assistant", ev.text});
            m_streamingAssistant = true;
        } else {
            m_messages.back().text += ev.text;
        }
        m_scrollToBottom = true;
    } else if (ev.kind == "thought") {
        m_streamingAssistant = false;
        if (!m_streamingThought || m_messages.empty() || m_messages.back().role != "thought") {
            m_messages.push_back({"thought", ev.text});
            m_streamingThought = true;
        } else {
            m_messages.back().text += ev.text;
        }
        m_scrollToBottom = true;
    } else if (ev.kind == "tool_call") {
        m_streamingAssistant = false;
        m_streamingThought = false;
        m_messages.push_back({"tool", "Running: " + ev.text});
        m_scrollToBottom = true;
    } else if (ev.kind == "tool_result") {
        m_streamingAssistant = false;
        m_streamingThought = false;
        if (!ev.text.empty()) {
            const std::string preview = ev.text.size() > 360 ? TruncateUtf8(ev.text, 360) + "..." : ev.text;
            m_messages.push_back({"tool", preview});
            m_scrollToBottom = true;
        }
    } else if (ev.kind == "permission") {
        m_streamingAssistant = false;
        m_streamingThought = false;
        const std::string reqId = ev.payload.value("requestId", "");
        if (!reqId.empty()) {
            m_permissions.push_back({reqId, ev.text, false});
            m_scrollToBottom = true;
        }
    } else if (ev.kind == "status") {
        m_messages.push_back({"system", ev.text});
        m_scrollToBottom = true;
    } else if (ev.kind == "error") {
        m_streamingAssistant = false;
        m_streamingThought = false;
        m_messages.push_back({"error", ev.text});
        m_scrollToBottom = true;
    } else if (ev.kind == "done") {
        m_streamingAssistant = false;
        m_streamingThought = false;
        SaveActiveChat();
        m_scrollToBottom = true;
    }
}

void App::RegisterCoreOperations() {
    m_registry.Register({
        "registry.list",
        "List all operations exposed by A-UI with their JSON schemas.",
        {{"type", "object"}, {"properties", Json::object()}, {"additionalProperties", false}},
        OperationEffect::Reads,
        [](App& app, const Json&) -> Json {
            return {{"operations", app.Registry().DescribeAll()}};
        },
    });

    m_registry.Register({
        "app.status",
        "Return current A-UI kernel status, workspace path, active provider, MCP socket, and counts.",
        {{"type", "object"}, {"properties", Json::object()}, {"additionalProperties", false}},
        OperationEffect::Reads,
        [](App& app, const Json&) -> Json {
            return {
                {"workspace", app.Options().workspace.string()},
                {"safeMode", app.Options().safeMode},
                {"messageCount", app.Messages().size()},
                {"theme", app.Theme().name},
                {"agentStatus", app.m_agent ? app.m_agent->StatusText() : "disconnected"},
                {"mcpSocket", app.SocketPath()},
                {"pythonModsReady", app.Mods().IsReady()},
                {"serviceCount", app.Services().All().size()},
                {"manifest", {
                    {"loaded", app.Options().manifest.loaded},
                    {"name", app.Options().manifest.name},
                    {"showChat", app.Options().manifest.showChat},
                    {"showWorkbench", app.Options().manifest.showWorkbench},
                    {"showMenuBar", app.Options().manifest.showMenuBar},
                    {"showSidebar", app.Options().manifest.showSidebar},
                    {"enableAgent", app.Options().manifest.enableAgent},
                }},
            };
        },
    });

    m_registry.Register({
        "ui.theme.set_accent",
        "Update the live GPU UI accent color using a #RRGGBB hex string.",
        {
            {"type", "object"},
            {"properties", {{"hex", {{"type", "string"}, {"description", "Hex color like #3b82f6"}}}}},
            {"required", Json::array({"hex"})},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            const std::string hex = params.value("hex", "");
            if (!ParseHexColor(hex, app.Theme().accent)) {
                throw std::runtime_error("Invalid hex color. Use #RRGGBB.");
            }
            ApplyTheme(app.Theme());
            return {{"accent", hex}};
        },
    });

    m_registry.Register({
        "chat.append",
        "Append a system or assistant message to the active chat timeline.",
        {
            {"type", "object"},
            {"properties", {
                {"role", {{"type", "string"}, {"enum", Json::array({"system", "assistant"})}}},
                {"text", {{"type", "string"}}},
            }},
            {"required", Json::array({"role", "text"})},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            app.Messages().push_back({params.value("role", "system"), params.value("text", "")});
            return {{"ok", true}, {"messageCount", app.Messages().size()}};
        },
    });

    // ─── Python live mod operations ──────────────────────────────────────────

    m_registry.Register({
        "mod.list",
        "List all Python UI mods in workspace/mods with their state, panels, commands, and errors.",
        {{"type", "object"}, {"properties", Json::object()}, {"additionalProperties", false}},
        OperationEffect::Reads,
        [](App& app, const Json&) -> Json {
            return {{"mods", app.Mods().DescribeMods()}, {"ready", app.Mods().IsReady()}};
        },
    });

    m_registry.Register({
        "mod.write",
        "Create or update a live Python UI mod in workspace/mods/<name>.py and hot-reload it immediately. Use `import aui` and `from aui import ui`.",
        {
            {"type", "object"},
            {"properties", {
                {"name", {{"type", "string"}, {"description", "Mod filename without .py (letters, numbers, _, -)"}}},
                {"code", {{"type", "string"}, {"description", "Python source code using aui.panel(title, draw) and ui.* widgets"}}},
            }},
            {"required", Json::array({"name", "code"})},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            std::string err;
            if (!app.Mods().WriteMod(params.value("name", ""), params.value("code", ""), err)) {
                throw std::runtime_error(err);
            }
            return {{"ok", true}, {"mods", app.Mods().DescribeMods()}};
        },
    });

    m_registry.Register({
        "mod.reload",
        "Reload all mods or a specific named mod.",
        {
            {"type", "object"},
            {"properties", {{"name", {{"type", "string"}}}}},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            const std::string name = params.value("name", "");
            if (name.empty()) {
                app.Mods().ReloadAll();
            } else {
                std::string err;
                if (!app.Mods().ReloadMod(name, err)) throw std::runtime_error(err);
            }
            return {{"ok", true}, {"mods", app.Mods().DescribeMods()}};
        },
    });

    m_registry.Register({
        "mod.remove",
        "Delete a Python UI mod and unload its live panels.",
        {
            {"type", "object"},
            {"properties", {{"name", {{"type", "string"}}}}},
            {"required", Json::array({"name"})},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            std::string err;
            app.Mods().RemoveMod(params.value("name", ""), err);
            return {{"ok", true}};
        },
    });

    // ─── Isolated background services (crons / daemons) ──────────────────────

    m_registry.Register({
        "service.list",
        "List all isolated background services (crons and daemons) managed by A-UI.",
        {{"type", "object"}, {"properties", Json::object()}, {"additionalProperties", false}},
        OperationEffect::Reads,
        [](App& app, const Json&) -> Json {
            return {{"services", app.Services().DescribeAll()}};
        },
    });

    m_registry.Register({
        "service.create",
        "Create a background service or periodic cron job in workspace/services/. Optionally write a script file alongside its manifest.",
        {
            {"type", "object"},
            {"properties", {
                {"name", {{"type", "string"}}},
                {"command", {{"type", "string"}, {"description", "Executable, e.g. python3"}}},
                {"args", {{"type", "array"}, {"items", {{"type", "string"}}}}},
                {"intervalSeconds", {{"type", "number"}, {"description", "0 for continuous daemon, >0 for cron interval"}}},
                {"autoStart", {{"type", "boolean"}}},
                {"scriptName", {{"type", "string"}, {"description", "Optional filename to write in workspace/services/"}}},
                {"scriptContent", {{"type", "string"}, {"description", "Optional script contents"}}},
            }},
            {"required", Json::array({"name", "command"})},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            ServiceSpec spec;
            spec.name = params.value("name", "");
            spec.command = params.value("command", "");
            if (params.contains("args") && params["args"].is_array()) {
                for (const Json& a : params["args"]) {
                    if (a.is_string()) spec.args.push_back(a.get<std::string>());
                }
            }
            spec.intervalSeconds = params.value("intervalSeconds", 0.0);
            spec.autoStart = params.value("autoStart", true);
            std::string err;
            if (!app.Services().Create(spec, params.value("scriptContent", ""), params.value("scriptName", ""), err)) {
                throw std::runtime_error(err);
            }
            return {{"ok", true}, {"services", app.Services().DescribeAll()}};
        },
    });

    m_registry.Register({
        "service.start",
        "Start a managed background service or cron job.",
        {
            {"type", "object"},
            {"properties", {{"name", {{"type", "string"}}}}},
            {"required", Json::array({"name"})},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            std::string err;
            if (!app.Services().StartService(params.value("name", ""), err)) throw std::runtime_error(err);
            return {{"ok", true}};
        },
    });

    m_registry.Register({
        "service.stop",
        "Stop a managed background service or cron job.",
        {
            {"type", "object"},
            {"properties", {{"name", {{"type", "string"}}}}},
            {"required", Json::array({"name"})},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            std::string err;
            if (!app.Services().StopService(params.value("name", ""), err)) throw std::runtime_error(err);
            return {{"ok", true}};
        },
    });

    m_registry.Register({
        "service.logs",
        "Return recent stdout log lines from a managed background service.",
        {
            {"type", "object"},
            {"properties", {{"name", {{"type", "string"}}}}},
            {"required", Json::array({"name"})},
            {"additionalProperties", false},
        },
        OperationEffect::Reads,
        [](App& app, const Json& params) -> Json {
            const std::string name = params.value("name", "");
            return {{"name", name}, {"lines", app.Services().LogsOf(name)}};
        },
    });

    m_registry.Register({
        "service.remove",
        "Stop and delete a managed background service.",
        {
            {"type", "object"},
            {"properties", {{"name", {{"type", "string"}}}}},
            {"required", Json::array({"name"})},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            std::string err;
            if (!app.Services().RemoveService(params.value("name", ""), err)) throw std::runtime_error(err);
            return {{"ok", true}};
        },
    });
    // ─── Workspace git snapshot / rollback ───────────────────────────────────

    m_registry.Register({
        "workspace.snapshot",
        "Create a local git snapshot commit of workspace/ (mods, services, state).",
        {
            {"type", "object"},
            {"properties", {{"message", {{"type", "string"}}}}},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            const std::string ws = app.Options().workspace.string();
            const std::string msg = params.value("message", "A-UI snapshot");
            const std::string cmd = "git -C \"" + ws + "\" init -q && git -C \"" + ws + "\" add -A && git -C \"" + ws + "\" commit -q -m \"" + msg + "\"";
            const int rc = std::system(cmd.c_str());
            return {{"ok", rc == 0}, {"workspace", ws}, {"message", msg}};
        },
    });

    m_registry.Register({
        "workspace.rollback",
        "Rollback workspace/ to the previous git snapshot commit.",
        {{"type", "object"}, {"properties", Json::object()}, {"additionalProperties", false}},
        OperationEffect::Changes,
        [](App& app, const Json&) -> Json {
            const std::string ws = app.Options().workspace.string();
            const std::string cmd = "git -C \"" + ws + "\" checkout -q -- .";
            const int rc = std::system(cmd.c_str());
            app.Mods().ReloadAll();
            return {{"ok", rc == 0}, {"workspace", ws}};
        },
    });

    m_registry.Register({
        "workspace.build",
        "Package the current workspace into a standalone distributable app folder (runtime + app/ + app.json) and optional archive.",
        {
            {"type", "object"},
            {"properties", {
                {"name", {{"type", "string"}, {"description", "App name (defaults to workspace folder name)"}}},
                {"outDir", {{"type", "string"}, {"description", "Output directory (defaults to <workspace>/dist/<name>-<targetOs>)"}}},
                {"targetOs", {{"type", "string"}, {"enum", Json::array({"current", "linux-x64", "windows-x64", "macos-arm64"})}, {"description", "Target OS runtime template (default: current)"}}},
                {"iconPath", {{"type", "string"}, {"description", "Optional path to a PNG icon copied to app/icon.png"}}},
                {"width", {{"type", "integer"}}},
                {"height", {{"type", "integer"}}},
                {"showChat", {{"type", "boolean"}}},
                {"showWorkbench", {{"type", "boolean"}}},
                {"showMenuBar", {{"type", "boolean"}}},
                {"showSidebar", {{"type", "boolean"}}},
                {"enableAgent", {{"type", "boolean"}}},
                {"includeData", {{"type", "boolean"}}},
                {"createArchive", {{"type", "boolean"}}},
                {"mods", {{"type", "array"}, {"items", {{"type", "string"}}}, {"description", "Optional list of mod filenames (without .py) to include"}}},
            }},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            std::string name = params.value("name", "");
            if (name.empty() || name == "." || name == "..") {
                std::error_code wec;
                const std::filesystem::path absWs = std::filesystem::weakly_canonical(app.Options().workspace, wec);
                name = (wec || absWs.empty()) ? app.Options().workspace.filename().string() : absWs.filename().string();
                if (name.empty() || name == "." || name == "..") name = "A-UI-App";
            }
            const std::string targetOs = params.value("targetOs", "current");
            std::filesystem::path outDir = params.value("outDir", "");
            if (outDir.empty()) {
                const std::string suffix = (targetOs == "current") ? "" : ("-" + targetOs);
                outDir = app.Options().workspace / "dist" / (name + suffix);
            }
            std::vector<std::string> selectedMods;
            if (params.contains("mods") && params["mods"].is_array()) {
                for (const Json& m : params["mods"]) {
                    if (m.is_string()) selectedMods.push_back(m.get<std::string>());
                }
            }
            return app.BuildStandaloneApp(
                name,
                outDir,
                targetOs,
                params.value("iconPath", ""),
                params.value("width", 1280),
                params.value("height", 780),
                params.value("showChat", false),
                params.value("showWorkbench", false),
                params.value("showMenuBar", true),
                params.value("showSidebar", false),
                params.value("enableAgent", false),
                params.value("includeData", false),
                params.value("createArchive", true),
                selectedMods);
        },
    });

    m_registry.Register({
        "workspace.new_app",
        "Scaffold a clean marketplace-compatible mod (and optional background service & app.json manifest) inside the current workspace.",
        {
            {"type", "object"},
            {"properties", {
                {"id", {{"type", "string"}}},
                {"title", {{"type", "string"}}},
                {"withService", {{"type", "boolean"}}},
                {"withManifest", {{"type", "boolean"}}},
            }},
            {"required", Json::array({"id"})},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            return app.ScaffoldNewApp(
                params.value("id", ""),
                params.value("title", ""),
                params.value("withService", false),
                params.value("withManifest", true));
        },
    });

    m_registry.Register({
        "workspace.export_marketplace",
        "Export the current workspace as a Marketplace bundle (.zip + registry-entry.json) ready to publish to marketplace/registry.json.",
        {
            {"type", "object"},
            {"properties", {
                {"id", {{"type", "string"}, {"description", "Marketplace item id (letters, digits, _, -)"}}},
                {"name", {{"type", "string"}}},
                {"version", {{"type", "string"}}},
                {"author", {{"type", "string"}}},
                {"category", {{"type", "string"}}},
                {"description", {{"type", "string"}}},
                {"bundleUrl", {{"type", "string"}, {"description", "HTTPS URL where the .zip bundle will be hosted"}}},
                {"outDir", {{"type", "string"}, {"description", "Output directory (defaults to <workspace>/dist/marketplace-<id>)"}}},
            }},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            std::string fallback = app.Options().workspace.filename().string();
            if (fallback.empty() || fallback == "." || fallback == "..") fallback = "my_app";
            const std::string id = params.value("id", fallback);
            std::filesystem::path outDir = params.value("outDir", "");
            if (outDir.empty()) {
                outDir = app.Options().workspace / "dist" / ("marketplace-" + id);
            }
            return app.ExportToMarketplace(
                id,
                params.value("name", id),
                params.value("version", "0.1.0"),
                params.value("author", "community"),
                params.value("category", "Apps"),
                params.value("description", ""),
                params.value("bundleUrl", ""),
                outDir);
        },
    });

    // ─── Visual inspection, event bus, and CLI discovery ─────────────────────

    m_registry.Register({
        "ui.screenshot",
        "Capture the live GPU window framebuffer to a PNG file so the agent can visually inspect A-UI.",
        {
            {"type", "object"},
            {"properties", {{"path", {{"type", "string"}, {"description", "Output PNG path (default: workspace/screenshot.png)"}}}}},
            {"additionalProperties", false},
        },
        OperationEffect::UsesWindow,
        [](App& app, const Json& params) -> Json {
            const std::string outPath = params.value("path", (app.Options().workspace / "screenshot.png").string());
            int w = 0, h = 0;
            if (!CaptureScreenshotPng(outPath, w, h)) {
                throw std::runtime_error("Failed to capture GPU screenshot");
            }
            return {{"ok", true}, {"path", outPath}, {"width", w}, {"height", h}};
        },
    });

    m_registry.Register({
        "event.emit",
        "Emit a named event on A-UI's event bus to wake any Python mod subscribed via `aui.on(event, fn)`.",
        {
            {"type", "object"},
            {"properties", {
                {"event", {{"type", "string"}}},
                {"payload", {{"type", "object"}}},
            }},
            {"required", Json::array({"event"})},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            const std::string ev = params.value("event", "");
            const Json payload = params.contains("payload") ? params["payload"] : Json::object();
            app.Mods().EmitEvent(ev, payload);
            return {{"ok", true}, {"event", ev}};
        },
    });

    m_registry.Register({
        "providers.detect",
        "Auto-detect installed AI agent CLIs on PATH (agy, claude, kimi, opencode, gemini, codex).",
        {{"type", "object"}, {"properties", Json::object()}, {"additionalProperties", false}},
        OperationEffect::Reads,
        [](App&, const Json&) -> Json {
            static constexpr const char* kClis[] = {"agy", "claude", "kimi", "opencode", "gemini", "codex"};
            Json found = Json::array();
            for (const char* cli : kClis) {
                const std::string probe = std::string("command -v ") + cli + " >/dev/null 2>&1";
                found.push_back({{"id", cli}, {"installed", std::system(probe.c_str()) == 0}});
            }
            return {{"providers", std::move(found)}};
        },
    });

    m_registry.Register({
        "chat.list",
        "List all saved chats in workspace/chats with their auto-generated titles and media status.",
        {{"type", "object"}, {"properties", Json::object()}, {"additionalProperties", false}},
        OperationEffect::Reads,
        [](App& app, const Json&) -> Json {
            return {{"chats", app.ListChats()}};
        },
    });

    m_registry.Register({
        "chat.delete",
        "Delete a saved chat JSON file and all of its attached media folder (workspace/chats/media/<id>/).",
        {
            {"type", "object"},
            {"properties", {{"id", {{"type", "string"}}}}},
            {"required", Json::array({"id"})},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            std::string err;
            if (!app.DeleteChat(params.value("id", ""), err)) throw std::runtime_error(err);
            return {{"ok", true}};
        },
    });

    // ─── File explorer & Git primitives (used by UI and Python mods) ─────────

    m_registry.Register({
        "fs.list",
        "List files and directories inside a path (defaults to workspace/).",
        {
            {"type", "object"},
            {"properties", {{"path", {{"type", "string"}}}}},
            {"additionalProperties", false},
        },
        OperationEffect::Reads,
        [](App& app, const Json& params) -> Json {
            std::filesystem::path dir = params.value("path", app.Options().workspace.string());
            std::error_code ec;
            if (!std::filesystem::is_directory(dir, ec) && (dir.empty() || dir == "workspace")) {
                dir = app.Options().workspace;
            }
            if (!std::filesystem::is_directory(dir, ec)) throw std::runtime_error("Directory not found: " + dir.string());
            Json entries = Json::array();
            for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
                entries.push_back({
                    {"name", entry.path().filename().string()},
                    {"path", entry.path().string()},
                    {"isDir", entry.is_directory(ec)},
                    {"size", entry.is_regular_file(ec) ? entry.file_size(ec) : 0},
                });
            }
            return {{"path", dir.string()}, {"entries", std::move(entries)}};
        },
    });

    m_registry.Register({
        "fs.read",
        "Read the text contents of a file (capped at 64 KB).",
        {
            {"type", "object"},
            {"properties", {{"path", {{"type", "string"}}}}},
            {"required", Json::array({"path"})},
            {"additionalProperties", false},
        },
        OperationEffect::Reads,
        [](App&, const Json& params) -> Json {
            const std::string path = params.value("path", "");
            std::ifstream in(path);
            if (!in) throw std::runtime_error("Could not open file: " + path);
            std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (content.size() > 65536) content.resize(65536);
            return {{"path", path}, {"content", std::move(content)}};
        },
    });

    m_registry.Register({
        "git.status",
        "Return `git status --short` for a repository path (defaults to workspace/).",
        {
            {"type", "object"},
            {"properties", {{"path", {{"type", "string"}}}}},
            {"additionalProperties", false},
        },
        OperationEffect::Reads,
        [](App& app, const Json& params) -> Json {
            const std::string dir = params.value("path", app.Options().workspace.string());
            const std::string cmd = "git -C \"" + dir + "\" status --short 2>&1";
            FILE* pipe = popen(cmd.c_str(), "r");
            std::string out;
            if (pipe) {
                char buf[1024];
                while (fgets(buf, sizeof(buf), pipe)) out += buf;
                pclose(pipe);
            }
            return {{"path", dir}, {"output", std::move(out)}};
        },
    });

    m_registry.Register({
        "git.diff",
        "Return `git diff` for a repository path (defaults to workspace/).",
        {
            {"type", "object"},
            {"properties", {{"path", {{"type", "string"}}}}},
            {"additionalProperties", false},
        },
        OperationEffect::Reads,
        [](App& app, const Json& params) -> Json {
            const std::string dir = params.value("path", app.Options().workspace.string());
            const std::string cmd = "git -C \"" + dir + "\" diff 2>&1";
            FILE* pipe = popen(cmd.c_str(), "r");
            std::string out;
            if (pipe) {
                char buf[1024];
                while (fgets(buf, sizeof(buf), pipe)) {
                    out += buf;
                    if (out.size() > 65536) break;
                }
                pclose(pipe);
            }
            return {{"path", dir}, {"diff", std::move(out)}};
        },
    });

    m_registry.Register({
        "git.repos",
        "Discover git repositories and submodules under a monorepo root (defaults to workspace/).",
        {
            {"type", "object"},
            {"properties", {{"path", {{"type", "string"}}}}},
            {"additionalProperties", false},
        },
        OperationEffect::Reads,
        [](App& app, const Json& params) -> Json {
            const std::filesystem::path root = params.value("path", app.Options().workspace.string());
            Json repos = Json::array();
            std::error_code ec;
            if (std::filesystem::exists(root / ".git", ec)) {
                repos.push_back(root.string());
            }
            if (std::filesystem::is_directory(root, ec)) {
                for (auto it = std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied, ec);
                     it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
                    if (it.depth() > 3) { it.disable_recursion_pending(); continue; }
                    if (it->path().filename() == ".git") {
                        const std::string parent = it->path().parent_path().string();
                        if (parent != root.string()) repos.push_back(parent);
                        it.disable_recursion_pending();
                    }
                }
            }
            return {{"root", root.string()}, {"repos", std::move(repos)}};
        },
    });

    m_registry.Register({
        "git.push_all",
        "Push all nested git repositories/submodules first, then the root repository (monorepo-safe).",
        {
            {"type", "object"},
            {"properties", {{"path", {{"type", "string"}}}}},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            const Json discovered = app.Registry().Call(app, "git.repos", params);
            Json results = Json::array();
            const Json repos = discovered.value("repos", Json::array());
            std::vector<std::string> ordered;
            for (const Json& r : repos) if (r.is_string()) ordered.push_back(r.get<std::string>());
            std::sort(ordered.begin(), ordered.end(), [](const std::string& a, const std::string& b) { return a.size() > b.size(); });
            for (const std::string& repoPath : ordered) {
                const std::string cmd = "git -C \"" + repoPath + "\" push 2>&1";
                FILE* pipe = popen(cmd.c_str(), "r");
                std::string out;
                int rc = -1;
                if (pipe) {
                    char buf[1024];
                    while (fgets(buf, sizeof(buf), pipe)) out += buf;
                    rc = pclose(pipe);
                }
                results.push_back({{"path", repoPath}, {"ok", rc == 0}, {"output", std::move(out)}});
            }
            return {{"results", std::move(results)}};
        },
    });

    m_registry.Register({
        "settings.open",
        "Open the A-UI Settings panel.",
        {{"type", "object"}, {"properties", Json::object()}, {"additionalProperties", false}},
        OperationEffect::UsesWindow,
        [](App& app, const Json&) -> Json {
            app.m_showSettings = true;
            return {{"ok", true}};
        },
    });

    m_registry.Register({
        "terminal.run",
        "Open the integrated Terminal panel and run a shell command in workspace/.",
        {
            {"type", "object"},
            {"properties", {{"command", {{"type", "string"}}}}},
            {"required", Json::array({"command"})},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            app.m_showTerminal = true;
            app.SendTerminalCommand(params.value("command", ""));
            return {{"ok", true}};
        },
    });

    m_registry.Register({
        "terminal.read",
        "Read recent output lines from the integrated Terminal panel.",
        {
            {"type", "object"},
            {"properties", {{"limit", {{"type", "integer"}, {"description", "Max lines to return (default 50)"}}}}},
            {"additionalProperties", false},
        },
        OperationEffect::Reads,
        [](App& app, const Json& params) -> Json {
            const int limit = std::max(1, params.value("limit", 50));
            const size_t total = app.m_terminalLines.size();
            const size_t start = total > static_cast<size_t>(limit) ? (total - static_cast<size_t>(limit)) : 0;
            Json lines = Json::array();
            for (size_t i = start; i < total; ++i) lines.push_back(app.m_terminalLines[i]);
            return {{"lines", std::move(lines)}, {"total", total}};
        },
    });

    m_registry.Register({
        "settings.get",
        "Read current A-UI settings (accent, githubRepo, provider, mode, model, bypassPermissions, panels, modSettings).",
        {{"type", "object"}, {"properties", Json::object()}, {"additionalProperties", false}},
        OperationEffect::Reads,
        [](App& app, const Json&) -> Json {
            char hex[10] = {};
            std::snprintf(hex, sizeof(hex), "#%02x%02x%02x",
                          static_cast<int>(app.Theme().accent[0] * 255.0f + 0.5f),
                          static_cast<int>(app.Theme().accent[1] * 255.0f + 0.5f),
                          static_cast<int>(app.Theme().accent[2] * 255.0f + 0.5f));
            return {
                {"accent", std::string(hex)},
                {"githubRepo", app.m_githubRepo},
                {"provider", app.m_activeProvider},
                {"mode", app.m_agent ? app.m_agent->CurrentMode() : app.m_savedMode},
                {"model", app.m_agent ? app.m_agent->CurrentModel() : app.m_savedModel},
                {"bypassPermissions", app.m_agent ? app.m_agent->BypassPermissions() : app.m_savedBypass},
                {"panels", {{"registry", app.m_showRegistry}, {"services", app.m_showServices}, {"mods", app.m_showMods}, {"terminal", app.m_showTerminal}, {"settings", app.m_showSettings}}},
                {"modSettings", app.Mods().GetModSettings()},
            };
        },
    });

    m_registry.Register({
        "settings.set",
        "Update A-UI settings (accent, githubRepo, bypassPermissions, or modSettings) and persist to workspace/state.json.",
        {
            {"type", "object"},
            {"properties", {
                {"accent", {{"type", "string"}}},
                {"githubRepo", {{"type", "string"}}},
                {"bypassPermissions", {{"type", "boolean"}}},
                {"modSettings", {{"type", "object"}}},
            }},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            if (params.contains("accent") && params["accent"].is_string()) {
                if (ParseHexColor(params["accent"].get<std::string>(), app.Theme().accent)) {
                    ApplyTheme(app.Theme());
                }
            }
            if (params.contains("githubRepo") && params["githubRepo"].is_string()) {
                app.m_githubRepo = params["githubRepo"].get<std::string>();
            }
            if (params.contains("bypassPermissions") && params["bypassPermissions"].is_boolean()) {
                app.m_savedBypass = params["bypassPermissions"].get<bool>();
                if (app.m_agent) app.m_agent->SetBypassPermissions(app.m_savedBypass);
            }
            if (params.contains("modSettings") && params["modSettings"].is_object()) {
                Json merged = app.Mods().GetModSettings();
                for (const auto& [mod, kv] : params["modSettings"].items()) {
                    if (!kv.is_object()) continue;
                    for (const auto& [k, v] : kv.items()) merged[mod][k] = v;
                }
                app.Mods().SetModSettings(merged);
            }
            app.SaveState();
            return {{"ok", true}};
        },
    });

    m_registry.Register({
        "panel.toggle",
        "Open or close any core panel (registry, services, mods, terminal, settings) or Python mod panel by title.",
        {
            {"type", "object"},
            {"properties", {
                {"name", {{"type", "string"}}},
                {"open", {{"type", "boolean"}}},
            }},
            {"required", Json::array({"name", "open"})},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            const std::string name = params.value("name", "");
            const bool open = params.value("open", true);
            if (name == "registry") app.m_showRegistry = open;
            else if (name == "services") app.m_showServices = open;
            else if (name == "mods") app.m_showMods = open;
            else if (name == "terminal") {
                app.m_showTerminal = open;
                if (open && (!app.m_terminal || !app.m_terminal->IsRunning())) app.StartTerminalShell();
            } else if (name == "settings") app.m_showSettings = open;
            else app.Mods().SetPanelStates({{name, open}});
            app.SaveState();
            return {{"ok", true}, {"name", name}, {"open", open}};
        },
    });

    // ─── Third-party mod installer & cross-chat messaging ────────────────────

    m_registry.Register({
        "mod.install",
        "Download a third-party Python mod (.py URL, e.g. GitHub raw) into local workspace/mods/ or global ~/.config/a-ui/mods/ and hot-reload it.",
        {
            {"type", "object"},
            {"properties", {
                {"name", {{"type", "string"}, {"description", "Mod filename without .py"}}},
                {"url", {{"type", "string"}, {"description", "Direct HTTPS URL to the .py mod file"}}},
                {"scope", {{"type", "string"}, {"enum", Json::array({"local", "global"})}}},
            }},
            {"required", Json::array({"name", "url"})},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            const std::string name = params.value("name", "");
            const std::string url = params.value("url", "");
            const std::string scope = params.value("scope", "local");
            if (name.empty() || name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos) {
                throw std::runtime_error("Invalid mod name");
            }
            if (!url.starts_with("https://") && !url.starts_with("http://")) {
                throw std::runtime_error("Mod URL must start with https:// or http://");
            }
            std::filesystem::path targetDir = app.Options().workspace / "mods";
            if (scope == "global") {
#if defined(_WIN32)
                if (const char* ad = std::getenv("APPDATA")) targetDir = std::filesystem::path(ad) / "A-UI" / "mods";
#else
                if (const char* h = std::getenv("HOME")) targetDir = std::filesystem::path(h) / ".config" / "a-ui" / "mods";
#endif
            }
            std::error_code ec;
            std::filesystem::create_directories(targetDir, ec);
            const std::filesystem::path dest = targetDir / (name + ".py");
            const std::string cmd =
                "python3 - <<'PY'\n"
                "import urllib.request\n"
                "req = urllib.request.Request(" + Json(url).dump() + ", headers={'User-Agent': 'a-ui'})\n"
                "data = urllib.request.urlopen(req, timeout=15).read()\n"
                "open(" + Json(dest.string()).dump() + ", 'wb').write(data)\n"
                "PY\n";
            if (std::system(cmd.c_str()) != 0) throw std::runtime_error("Failed to download mod from " + url);
            app.Mods().ReloadAll();
            return {{"ok", true}, {"name", name}, {"path", dest.string()}, {"scope", scope}};
        },
    });

    m_registry.Register({
        "chat.send_to",
        "Send a message to another saved chat by id (enables cross-chat collaboration between agents and mods).",
        {
            {"type", "object"},
            {"properties", {
                {"chatId", {{"type", "string"}}},
                {"role", {{"type", "string"}, {"enum", Json::array({"system", "user", "assistant"})}}},
                {"text", {{"type", "string"}}},
            }},
            {"required", Json::array({"chatId", "text"})},
            {"additionalProperties", false},
        },
        OperationEffect::Changes,
        [](App& app, const Json& params) -> Json {
            const std::string cid = params.value("chatId", "");
            const std::string role = params.value("role", "system");
            const std::string text = params.value("text", "");
            if (cid == app.m_activeChatId) {
                app.Messages().push_back({role, text});
                app.m_scrollToBottom = true;
                app.SaveActiveChat();
                return {{"ok", true}, {"chatId", cid}, {"delivered", "active"}};
            }
            const std::filesystem::path path = app.Options().workspace / "chats" / (cid + ".json");
            std::ifstream in(path);
            if (!in) throw std::runtime_error("Chat not found: " + cid);
            Json j = Json::parse(in);
            if (!j.contains("messages") || !j["messages"].is_array()) j["messages"] = Json::array();
            j["messages"].push_back({{"role", role}, {"text", text}});
            std::ofstream out(path, std::ios::trunc);
            out << j.dump(2) << "\n";
            return {{"ok", true}, {"chatId", cid}, {"delivered", "saved"}};
        },
    });

    // ─── Live UI Inspection & Visible Agent Input Automation ─────────────────

    m_registry.Register({
        "ui.inspect",
        "Inspect live mod AND core panel widgets drawn in the last frame with exact screen bounding boxes and centers (cx, cy).",
        {
            {"type", "object"},
            {"properties", {{"filter", {{"type", "string"}, {"description", "Optional substring filter on panel, kind, or label."}}}}},
            {"additionalProperties", false},
        },
        OperationEffect::Reads,
        [](App& app, const Json& params) -> Json {
            const std::string filter = params.value("filter", "");
            const ImVec2 disp = ImGui::GetIO().DisplaySize;
            Json cursors = Json::object();
            for (const auto& [name, st] : app.m_agentCursors) {
                cursors[name] = {{"x", st.x}, {"y", st.y}, {"color", st.color}};
            }
            return {
                {"windowWidth", disp.x},
                {"windowHeight", disp.y},
                {"cursors", cursors},
                {"widgets", app.AllInspectedWidgets(filter)},
            };
        },
    });

    m_registry.Register({
        "ui.click_label",
        "Find a live widget (mod or core panel) by label and click its center in one turn with a visible named/colored cursor.",
        {
            {"type", "object"},
            {"properties", {
                {"label", {{"type", "string"}}},
                {"panel", {{"type", "string"}}},
                {"button", {{"type", "integer"}}},
                {"agent", {{"type", "string"}}},
                {"color", {{"type", "string"}}},
            }},
            {"required", Json::array({"label"})},
            {"additionalProperties", false},
        },
        OperationEffect::UsesWindow,
        [](App& app, const Json& params) -> Json {
            const std::string wantLabel = params["label"].get<std::string>();
            const std::string wantPanel = params.value("panel", "");
            const int btn = std::clamp(params.value("button", 0), 0, 2);
            const std::string agent = params.value("agent", "agent");
            const std::string color = params.value("color", "");

            auto toLower = [](std::string s) {
                std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                return s;
            };
            const std::string wl = toLower(wantLabel);
            const std::string wp = toLower(wantPanel);
            const Json widgets = app.AllInspectedWidgets();

            const Json* exactMatch = nullptr;
            const Json* subMatch = nullptr;
            for (const Json& w : widgets) {
                if (!wp.empty() && toLower(w.value("panel", "")).find(wp) == std::string::npos) continue;
                const std::string lbl = toLower(w.value("label", ""));
                if (lbl == wl) { exactMatch = &w; break; }
                if (!subMatch && lbl.find(wl) != std::string::npos) subMatch = &w;
            }
            const Json* hit = exactMatch ? exactMatch : subMatch;
            if (!hit) throw std::runtime_error("Widget not found for label: " + wantLabel);

            const float cx = (*hit)["cx"].get<float>();
            const float cy = (*hit)["cy"].get<float>();
            app.m_inputQueue.push_back({.kind = App::AgentInputStep::Move, .x = cx, .y = cy, .agent = agent, .color = color});
            app.m_inputQueue.push_back({.kind = App::AgentInputStep::MouseDown, .x = cx, .y = cy, .button = btn, .agent = agent, .color = color, .clickRipple = true});
            app.m_inputQueue.push_back({.kind = App::AgentInputStep::MouseUp, .x = cx, .y = cy, .button = btn, .agent = agent, .color = color});
            return {
                {"ok", true},
                {"panel", (*hit)["panel"]},
                {"kind", (*hit)["kind"]},
                {"label", (*hit)["label"]},
                {"x", cx},
                {"y", cy},
                {"agent", agent},
            };
        },
    });

    m_registry.Register({
        "ui.move",
        "Move a visible agent cursor to screen coordinates (x, y).",
        {
            {"type", "object"},
            {"properties", {
                {"x", {{"type", "number"}}},
                {"y", {{"type", "number"}}},
                {"agent", {{"type", "string"}}},
                {"color", {{"type", "string"}}},
            }},
            {"required", Json::array({"x", "y"})},
            {"additionalProperties", false},
        },
        OperationEffect::UsesWindow,
        [](App& app, const Json& params) -> Json {
            const float x = params["x"].get<float>();
            const float y = params["y"].get<float>();
            const std::string agent = params.value("agent", "agent");
            const std::string color = params.value("color", "");
            app.m_inputQueue.push_back({.kind = App::AgentInputStep::Move, .x = x, .y = y, .agent = agent, .color = color});
            return {{"ok", true}, {"x", x}, {"y", y}, {"agent", agent}};
        },
    });

    m_registry.Register({
        "ui.click",
        "Move a visible agent cursor to (x, y) and click with an animated ripple. button: 0=left, 1=right, 2=middle.",
        {
            {"type", "object"},
            {"properties", {
                {"x", {{"type", "number"}}},
                {"y", {{"type", "number"}}},
                {"button", {{"type", "integer"}}},
                {"agent", {{"type", "string"}}},
                {"color", {{"type", "string"}}},
            }},
            {"required", Json::array({"x", "y"})},
            {"additionalProperties", false},
        },
        OperationEffect::UsesWindow,
        [](App& app, const Json& params) -> Json {
            const float x = params["x"].get<float>();
            const float y = params["y"].get<float>();
            const int btn = std::clamp(params.value("button", 0), 0, 2);
            const std::string agent = params.value("agent", "agent");
            const std::string color = params.value("color", "");
            app.m_inputQueue.push_back({.kind = App::AgentInputStep::Move, .x = x, .y = y, .agent = agent, .color = color});
            app.m_inputQueue.push_back({.kind = App::AgentInputStep::MouseDown, .x = x, .y = y, .button = btn, .agent = agent, .color = color, .clickRipple = true});
            app.m_inputQueue.push_back({.kind = App::AgentInputStep::MouseUp, .x = x, .y = y, .button = btn, .agent = agent, .color = color});
            return {{"ok", true}, {"x", x}, {"y", y}, {"button", btn}, {"agent", agent}};
        },
    });

    m_registry.Register({
        "ui.drag",
        "Smoothly drag a visible agent cursor from (x1, y1) to (x2, y2).",
        {
            {"type", "object"},
            {"properties", {
                {"x1", {{"type", "number"}}},
                {"y1", {{"type", "number"}}},
                {"x2", {{"type", "number"}}},
                {"y2", {{"type", "number"}}},
                {"button", {{"type", "integer"}}},
                {"steps", {{"type", "integer"}}},
                {"agent", {{"type", "string"}}},
                {"color", {{"type", "string"}}},
            }},
            {"required", Json::array({"x1", "y1", "x2", "y2"})},
            {"additionalProperties", false},
        },
        OperationEffect::UsesWindow,
        [](App& app, const Json& params) -> Json {
            const float x1 = params["x1"].get<float>();
            const float y1 = params["y1"].get<float>();
            const float x2 = params["x2"].get<float>();
            const float y2 = params["y2"].get<float>();
            const int btn = std::clamp(params.value("button", 0), 0, 2);
            const int steps = std::clamp(params.value("steps", 10), 2, 40);
            const std::string agent = params.value("agent", "agent");
            const std::string color = params.value("color", "");
            app.m_inputQueue.push_back({.kind = App::AgentInputStep::Move, .x = x1, .y = y1, .agent = agent, .color = color});
            app.m_inputQueue.push_back({.kind = App::AgentInputStep::MouseDown, .x = x1, .y = y1, .button = btn, .agent = agent, .color = color, .clickRipple = true});
            for (int i = 1; i <= steps; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(steps);
                app.m_inputQueue.push_back({.kind = App::AgentInputStep::Move, .x = x1 + (x2 - x1) * t, .y = y1 + (y2 - y1) * t, .agent = agent, .color = color});
            }
            app.m_inputQueue.push_back({.kind = App::AgentInputStep::MouseUp, .x = x2, .y = y2, .button = btn, .agent = agent, .color = color});
            return {{"ok", true}, {"from", Json::array({x1, y1})}, {"to", Json::array({x2, y2})}, {"agent", agent}};
        },
    });

    m_registry.Register({
        "ui.scroll",
        "Scroll the mouse wheel by dy (positive=up, negative=down) at optional (x, y).",
        {
            {"type", "object"},
            {"properties", {
                {"dy", {{"type", "number"}}},
                {"x", {{"type", "number"}}},
                {"y", {{"type", "number"}}},
            }},
            {"required", Json::array({"dy"})},
            {"additionalProperties", false},
        },
        OperationEffect::UsesWindow,
        [](App& app, const Json& params) -> Json {
            const float dy = params["dy"].get<float>();
            if (params.contains("x") && params.contains("y")) {
                app.m_inputQueue.push_back({.kind = App::AgentInputStep::Move, .x = params["x"].get<float>(), .y = params["y"].get<float>()});
            }
            app.m_inputQueue.push_back({.kind = App::AgentInputStep::Scroll, .dy = dy});
            return {{"ok", true}, {"dy", dy}};
        },
    });

    m_registry.Register({
        "ui.type",
        "Type UTF-8 text into the currently focused A-UI input widget.",
        {
            {"type", "object"},
            {"properties", {{"text", {{"type", "string"}}}}},
            {"required", Json::array({"text"})},
            {"additionalProperties", false},
        },
        OperationEffect::UsesWindow,
        [](App& app, const Json& params) -> Json {
            const std::string text = params["text"].get<std::string>();
            app.m_inputQueue.push_back({.kind = App::AgentInputStep::TypeText, .text = text});
            return {{"ok", true}, {"length", text.size()}};
        },
    });

    m_registry.Register({
        "ui.key",
        "Press a keyboard key or shortcut (e.g. 'enter', 'escape', 'tab', 'backspace', 'ctrl+a', 'ctrl+s', 'up', 'down').",
        {
            {"type", "object"},
            {"properties", {{"key", {{"type", "string"}}}}},
            {"required", Json::array({"key"})},
            {"additionalProperties", false},
        },
        OperationEffect::UsesWindow,
        [](App& app, const Json& params) -> Json {
            std::string raw = params["key"].get<std::string>();
            std::transform(raw.begin(), raw.end(), raw.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            bool ctrl = false, shift = false, alt = false;
            while (true) {
                if (raw.starts_with("ctrl+")) { ctrl = true; raw.erase(0, 5); }
                else if (raw.starts_with("shift+")) { shift = true; raw.erase(0, 6); }
                else if (raw.starts_with("alt+")) { alt = true; raw.erase(0, 4); }
                else break;
            }
            int key = ImGuiKey_None;
            if (raw == "enter" || raw == "return") key = ImGuiKey_Enter;
            else if (raw == "escape" || raw == "esc") key = ImGuiKey_Escape;
            else if (raw == "tab") key = ImGuiKey_Tab;
            else if (raw == "space") key = ImGuiKey_Space;
            else if (raw == "backspace") key = ImGuiKey_Backspace;
            else if (raw == "delete" || raw == "del") key = ImGuiKey_Delete;
            else if (raw == "up") key = ImGuiKey_UpArrow;
            else if (raw == "down") key = ImGuiKey_DownArrow;
            else if (raw == "left") key = ImGuiKey_LeftArrow;
            else if (raw == "right") key = ImGuiKey_RightArrow;
            else if (raw == "home") key = ImGuiKey_Home;
            else if (raw == "end") key = ImGuiKey_End;
            else if (raw.size() == 1 && raw[0] >= 'a' && raw[0] <= 'z') key = ImGuiKey_A + (raw[0] - 'a');
            else if (raw.size() == 1 && raw[0] >= '0' && raw[0] <= '9') key = ImGuiKey_0 + (raw[0] - '0');
            if (key == ImGuiKey_None) throw std::runtime_error("Unsupported key: " + raw);
            app.m_inputQueue.push_back({.kind = App::AgentInputStep::KeyDown, .key = key, .ctrl = ctrl, .shift = shift, .alt = alt});
            app.m_inputQueue.push_back({.kind = App::AgentInputStep::KeyUp, .key = key, .ctrl = ctrl, .shift = shift, .alt = alt});
            return {{"ok", true}, {"key", raw}};
        },
    });
}

void App::RecordCoreWidget(const char* panel, const char* kind, const std::string& label) {
    const ImVec2 mn = ImGui::GetItemRectMin();
    const ImVec2 mx = ImGui::GetItemRectMax();
    const float w = mx.x - mn.x;
    const float h = mx.y - mn.y;
    if (w <= 0.0f || h <= 0.0f || m_coreWidgets.size() >= 512) return;
    m_coreWidgets.push_back({panel, kind, label, mn.x, mn.y, w, h});
}

Json App::AllInspectedWidgets(const std::string& filter) const {
    Json out = m_mods.InspectWidgets(filter);
    std::string lowFilter = filter;
    std::transform(lowFilter.begin(), lowFilter.end(), lowFilter.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const CoreWidgetRect& w : m_coreWidgets) {
        if (!lowFilter.empty()) {
            std::string hay = w.panel + " " + w.kind + " " + w.label;
            std::transform(hay.begin(), hay.end(), hay.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (hay.find(lowFilter) == std::string::npos) continue;
        }
        out.push_back({
            {"panel", w.panel},
            {"kind", w.kind},
            {"label", w.label},
            {"x", w.x},
            {"y", w.y},
            {"w", w.w},
            {"h", w.h},
            {"cx", w.x + w.w * 0.5f},
            {"cy", w.y + w.h * 0.5f},
        });
    }
    return out;
}

void App::ProcessAgentInputQueue() {
    if (m_inputQueue.empty()) return;
    ImGuiIO& io = ImGui::GetIO();
    const AgentInputStep step = m_inputQueue.front();
    m_inputQueue.erase(m_inputQueue.begin());

    static const char* kPalette[] = {"#5a9ef5", "#34d399", "#f59e0b", "#f472b6", "#a78bfa", "#38bdf8"};
    const std::string agentName = step.agent.empty() ? m_lastAgentName : step.agent;
    m_lastAgentName = agentName;
    AgentCursorState& cur = m_agentCursors[agentName];
    if (!step.color.empty()) {
        cur.color = step.color;
    } else if (cur.color.empty()) {
        size_t h = 0;
        for (unsigned char c : agentName) h = h * 31 + c;
        cur.color = kPalette[h % (sizeof(kPalette) / sizeof(kPalette[0]))];
    }
    cur.lastActive = std::chrono::steady_clock::now();

    switch (step.kind) {
        case AgentInputStep::Move:
            cur.x = step.x;
            cur.y = step.y;
            io.AddMousePosEvent(step.x, step.y);
            break;
        case AgentInputStep::MouseDown:
            cur.x = step.x;
            cur.y = step.y;
            io.AddMousePosEvent(step.x, step.y);
            io.AddMouseButtonEvent(step.button, true);
            if (step.clickRipple) cur.ripple = 1.0f;
            break;
        case AgentInputStep::MouseUp:
            cur.x = step.x;
            cur.y = step.y;
            io.AddMousePosEvent(step.x, step.y);
            io.AddMouseButtonEvent(step.button, false);
            break;
        case AgentInputStep::Scroll:
            io.AddMouseWheelEvent(0.0f, step.dy);
            break;
        case AgentInputStep::TypeText:
            io.AddInputCharactersUTF8(step.text.c_str());
            break;
        case AgentInputStep::KeyDown:
            if (step.ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, true);
            if (step.shift) io.AddKeyEvent(ImGuiMod_Shift, true);
            if (step.alt) io.AddKeyEvent(ImGuiMod_Alt, true);
            io.AddKeyEvent(static_cast<ImGuiKey>(step.key), true);
            break;
        case AgentInputStep::KeyUp:
            io.AddKeyEvent(static_cast<ImGuiKey>(step.key), false);
            if (step.ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, false);
            if (step.shift) io.AddKeyEvent(ImGuiMod_Shift, false);
            if (step.alt) io.AddKeyEvent(ImGuiMod_Alt, false);
            break;
    }
}

void App::DrawAgentCursorOverlay() {
    if (m_agentCursors.empty()) return;
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    const auto now = std::chrono::steady_clock::now();
    for (auto& [name, cur] : m_agentCursors) {
        if (cur.x < 0.0f || cur.y < 0.0f) continue;
        const float elapsed = std::chrono::duration<float>(now - cur.lastActive).count();
        if (elapsed > 4.0f && m_inputQueue.empty()) continue;

        float rgb[4] = {0.35f, 0.62f, 0.96f, 1.0f};
        ParseHexColor(cur.color, rgb);
        const int r = static_cast<int>(rgb[0] * 255.0f);
        const int g = static_cast<int>(rgb[1] * 255.0f);
        const int b = static_cast<int>(rgb[2] * 255.0f);

        const float alpha = elapsed > 3.0f ? std::clamp(4.0f - elapsed, 0.0f, 1.0f) : 1.0f;
        const ImVec2 p(cur.x, cur.y);

        if (cur.ripple > 0.01f) {
            const float radius = 8.0f + (1.0f - cur.ripple) * 28.0f;
            fg->AddCircle(p, radius, IM_COL32(r, g, b, static_cast<int>(cur.ripple * 220.0f)), 24, 2.5f);
            cur.ripple = std::max(0.0f, cur.ripple - ImGui::GetIO().DeltaTime * 2.4f);
        }

        const ImU32 fill = IM_COL32(r, g, b, static_cast<int>(240.0f * alpha));
        const ImU32 outline = IM_COL32(15, 18, 24, static_cast<int>(230.0f * alpha));
        const ImVec2 tri[3] = {p, ImVec2(p.x + 14.0f, p.y + 8.0f), ImVec2(p.x + 6.0f, p.y + 15.0f)};
        fg->AddTriangleFilled(tri[0], tri[1], tri[2], fill);
        fg->AddTriangle(tri[0], tri[1], tri[2], outline, 1.5f);

        const ImVec2 badgePos(p.x + 14.0f, p.y + 14.0f);
        const ImVec2 textSz = ImGui::CalcTextSize(name.c_str());
        fg->AddRectFilled(badgePos, ImVec2(badgePos.x + textSz.x + 10.0f, badgePos.y + textSz.y + 4.0f),
                          IM_COL32(18, 22, 30, static_cast<int>(225.0f * alpha)), 4.0f);
        fg->AddRect(badgePos, ImVec2(badgePos.x + textSz.x + 10.0f, badgePos.y + textSz.y + 4.0f),
                    IM_COL32(r, g, b, static_cast<int>(180.0f * alpha)), 4.0f, 0, 1.0f);
        fg->AddText(ImVec2(badgePos.x + 5.0f, badgePos.y + 2.0f),
                    IM_COL32(235, 240, 248, static_cast<int>(245.0f * alpha)), name.c_str());
    }
}

void App::Draw(const char* gpuBackend) {
    m_coreWidgets.clear();
    ProcessAgentInputQueue();
    Tick();
    if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_K, false)) {
        m_showPalette = !m_showPalette;
        m_paletteFilter.clear();
    }
    if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Comma, false)) {
        m_showSettings = !m_showSettings;
    }
    if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_GraveAccent, false)) {
        m_showTerminal = !m_showTerminal;
        if (m_showTerminal && (!m_terminal || !m_terminal->IsRunning())) StartTerminalShell();
        SaveState();
    }
    if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_B, false)) {
        m_sidebarOpen = !m_sidebarOpen;
        SaveState();
    }
    DrawDockspace(gpuBackend);
    if (m_options.manifest.showChat) DrawChatPanel(gpuBackend);
    const bool prevReg = m_showRegistry;
    const bool prevSvc = m_showServices;
    const bool prevMod = m_showMods;
    const bool prevTerm = m_showTerminal;
    if (m_showRegistry) DrawRegistryPanel();
    if (m_showServices) DrawServicesPanel();
    if (m_showMods) DrawModsPanel();
    if (m_showSettings) DrawSettingsPanel();
    if (m_showTerminal) DrawTerminalPanel();
    if (m_showMarketplace) DrawMarketplacePanel();
    const bool standaloneAppOnly = m_options.manifest.loaded && !m_options.manifest.showChat && !m_options.manifest.showWorkbench;
    m_mods.DrawPanels(standaloneAppOnly);
    if (m_showPalette) DrawCommandPalette();
    if (m_showBuildModal) DrawBuildAppModal();
    if (m_showExportMarketModal) DrawExportMarketModal();
    if (m_showNewAppModal) DrawNewAppModal();
    if (m_showRegisterOffer) DrawRegisterOffer();
    if (prevReg != m_showRegistry || prevSvc != m_showServices || prevMod != m_showMods || prevTerm != m_showTerminal) {
        SaveState();
    }
    DrawAgentCursorOverlay();
}

bool App::IsRegisteredOnSystem() const {
#if defined(_WIN32)
    return true;
#else
    const char* home = std::getenv("HOME");
    if (!home) return true;
    std::error_code ec;
    const std::filesystem::path binLink = std::filesystem::path(home) / ".local" / "bin" / "aui";
    const std::filesystem::path desktop = std::filesystem::path(home) / ".local" / "share" / "applications" / "aui.desktop";
    return std::filesystem::exists(binLink, ec) && std::filesystem::exists(desktop, ec);
#endif
}

void App::DrawRegisterOffer() {
    ImGui::OpenPopup("Register A-UI");
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(420.0f, 165.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Register A-UI", &m_showRegisterOffer, ImGuiWindowFlags_NoResize)) {
        ImGui::TextWrapped("A-UI is not registered on this system yet. Register now to add the `aui` command to your terminal and the app icon to your launcher?");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        if (ImGui::Button("Register now")) {
            if (!m_options.exePath.empty()) {
                const std::string cmd = "\"" + m_options.exePath.string() + "\" --register";
                const int rc = std::system(cmd.c_str());
                m_messages.push_back({"system", rc == 0 ? "A-UI registered successfully (`aui` command + desktop icon)." : "Registration failed."});
                m_scrollToBottom = true;
            }
            m_showRegisterOffer = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Not now")) {
            m_showRegisterOffer = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Don't ask again")) {
            m_dismissedRegisterForever = true;
            m_showRegisterOffer = false;
            SaveState();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void App::DrawMarketplacePanel() {
    auto loadCatalog = [&]() {
        m_marketLoaded = true;
        m_marketItems = Json::array();
        std::error_code lec;
        const std::filesystem::path localFile = m_options.appDir / "marketplace" / "registry.json";
        if (std::filesystem::is_regular_file(localFile, lec)) {
            std::ifstream in(localFile);
            if (in) {
                try { m_marketItems = Json::parse(in); } catch (...) {}
            }
        }
        if (m_marketItems.empty() && std::filesystem::is_regular_file("marketplace/registry.json", lec)) {
            std::ifstream in("marketplace/registry.json");
            if (in) {
                try { m_marketItems = Json::parse(in); } catch (...) {}
            }
        }
    };
    auto fetchRemote = [&]() {
        m_marketLoaded = true;
        const std::string sep = (m_marketUrl.find('?') == std::string::npos) ? "?" : "&";
        const std::string bustUrl = m_marketUrl + sep + "t=" + std::to_string(std::time(nullptr));
        std::string raw;
#if !defined(_WIN32)
        const std::string cmd =
            "python3 - <<'PY'\n"
            "import urllib.request\n"
            "req = urllib.request.Request(" + Json(bustUrl).dump() + ", headers={'User-Agent': 'a-ui', 'Cache-Control': 'no-cache'})\n"
            "print(urllib.request.urlopen(req, timeout=6).read().decode('utf-8', 'replace'))\n"
            "PY\n";
        FILE* pipe = popen(cmd.c_str(), "r");
        if (pipe) {
            char buf[2048];
            while (fgets(buf, sizeof(buf), pipe)) raw += buf;
            pclose(pipe);
        }
#else
        DWORD exitCode = 1;
        std::error_code tec;
        const std::filesystem::path bundledPy = FindPythonFile("python/runtime/python.exe");
        if (std::filesystem::is_regular_file(bundledPy, tec)) {
            const std::filesystem::path scPath = std::filesystem::temp_directory_path(tec) / "aui_market_fetch.py";
            {
                std::ofstream sc(scPath, std::ios::trunc);
                sc << "import urllib.request\n"
                   << "req = urllib.request.Request(" << Json(bustUrl).dump() << ", headers={'User-Agent': 'a-ui', 'Cache-Control': 'no-cache'})\n"
                   << "print(urllib.request.urlopen(req, timeout=6).read().decode('utf-8', 'replace'))\n";
            }
            RunHiddenProcessWindows("\"" + bundledPy.string() + "\" \"" + scPath.string() + "\"", &raw, exitCode);
            std::filesystem::remove(scPath, tec);
        } else {
            const std::string psCmd =
                "powershell.exe -NoProfile -NonInteractive -Command \""
                "try { (Invoke-WebRequest -UseBasicParsing -Uri '" + EscapePowerShellSingleQuoted(bustUrl) + "' -TimeoutSec 6).Content } catch {}\"";
            RunHiddenProcessWindows(psCmd, &raw, exitCode);
        }
#endif
        try {
            const Json parsed = Json::parse(raw);
            if (parsed.is_array()) {
                m_marketItems = parsed;
                return;
            }
        } catch (...) {}
        loadCatalog();
        if (m_marketItems.empty()) {
            m_messages.push_back({"error", "Marketplace fetch failed and no local catalog found."});
            m_scrollToBottom = true;
        }
    };

    if (!m_marketLoaded) {
        loadCatalog();
        if (m_marketItems.empty()) fetchRemote();
    }

    ImGui::SetNextWindowSize(ImVec2(640.0f, 520.0f), ImGuiCond_FirstUseEver);
    ImGui::Begin("Marketplace", &m_showMarketplace);

    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(9.0f, 6.0f));
    ImGui::SetNextItemWidth(-90.0f);
    ImGui::InputTextWithHint("##mkt_filter", "Search mods by name, author, category or tag...", &m_marketFilter);
    ImGui::SameLine();
    if (ImGui::Button("Refresh", ImVec2(82.0f, 0.0f))) fetchRemote();
    RecordCoreWidget("Marketplace", "button", "Refresh");
    ImGui::PopStyleVar(2);

    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Install scope:");
    ImGui::SameLine();
    ImGui::RadioButton("Local (workspace)", &m_marketScope, 0);
    ImGui::SameLine();
    ImGui::RadioButton("Global (all projects)", &m_marketScope, 1);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    const Json installed = m_mods.DescribeMods();
    auto isInstalled = [&](const std::string& id) {
        for (const Json& m : installed) {
            if (m.value("name", "") == id) return true;
        }
        return false;
    };

    auto installBundle = [&](const Json& item) {
        const std::string id = item.value("id", "");
        const std::string bundleUrl = item.value("bundleUrl", "");
        const std::string url = item.value("url", "");
        const std::string scope = m_marketScope == 1 ? "global" : "local";
        if (!bundleUrl.empty()) {
            const std::string wantSha = item.value("sha256", "");
            std::filesystem::path targetRoot = m_options.workspace;
            if (scope == "global") {
                const std::filesystem::path gdir = GlobalConfigDir();
                if (!gdir.empty()) targetRoot = gdir;
            }
            std::error_code bec;
            std::filesystem::create_directories(targetRoot, bec);
            const std::filesystem::path zipPath = targetRoot / (id + ".bundle.zip");
            const std::string pyBody =
                "import urllib.request, zipfile, hashlib, os, sys\n"
                "req = urllib.request.Request(" + Json(bundleUrl).dump() + ", headers={'User-Agent': 'a-ui'})\n"
                "data = urllib.request.urlopen(req, timeout=60).read()\n"
                "want = " + Json(wantSha).dump() + ".strip().lower()\n"
                "if want and hashlib.sha256(data).hexdigest().lower() != want:\n"
                "    sys.exit(2)\n"
                "open(" + Json(zipPath.string()).dump() + ", 'wb').write(data)\n"
                "with zipfile.ZipFile(" + Json(zipPath.string()).dump() + ", 'r') as zf:\n"
                "    zf.extractall(" + Json(targetRoot.string()).dump() + ")\n"
                "os.remove(" + Json(zipPath.string()).dump() + ")\n";
#if !defined(_WIN32)
            const std::string dl = "python3 - <<'PY'\n" + pyBody + "PY\n";
            if (std::system(dl.c_str()) != 0) {
                m_messages.push_back({"error", "Failed to install bundle (download or sha256 mismatch): " + bundleUrl});
                return;
            }
#else
            const std::filesystem::path bundledPy = FindPythonFile("python/runtime/python.exe");
            DWORD exitCode = 1;
            bool ran = false;
            if (std::filesystem::is_regular_file(bundledPy, bec)) {
                const std::filesystem::path scriptPath = targetRoot / "install_bundle.py";
                {
                    std::ofstream sc(scriptPath, std::ios::trunc);
                    sc << pyBody;
                }
                ran = RunHiddenProcessWindows("\"" + bundledPy.string() + "\" \"" + scriptPath.string() + "\"", nullptr, exitCode);
                std::filesystem::remove(scriptPath, bec);
            }
            if (!ran || exitCode != 0) {
                m_messages.push_back({"error", "Failed to install bundle (download or sha256 mismatch): " + bundleUrl});
                return;
            }
#endif
            m_mods.ReloadAll();
            m_services.LoadAll();
            m_messages.push_back({"system", "Installed marketplace bundle '" + id + "' into " + targetRoot.string()});
            m_scrollToBottom = true;
            return;
        }
        m_registry.Call(*this, "mod.install", {{"name", id}, {"url", url}, {"scope", scope}});
        if (item.contains("services") && item["services"].is_array()) {
            const std::filesystem::path svcDir = m_options.workspace / "services";
            std::error_code sec;
            std::filesystem::create_directories(svcDir, sec);
            for (const Json& svc : item["services"]) {
                const std::string sname = svc.value("name", "");
                const std::string surl = svc.value("url", "");
                const std::string scriptName = svc.value("scriptName", sname + ".py");
                if (sname.empty() || surl.empty()) continue;
                const std::filesystem::path dest = svcDir / scriptName;
                const std::string dl =
                    "python3 - <<'PY'\n"
                    "import urllib.request\n"
                    "req = urllib.request.Request(" + Json(surl).dump() + ", headers={'User-Agent': 'a-ui'})\n"
                    "data = urllib.request.urlopen(req, timeout=15).read()\n"
                    "open(" + Json(dest.string()).dump() + ", 'wb').write(data)\n"
                    "PY\n";
                if (std::system(dl.c_str()) != 0) continue;
                Json createParams = {
                    {"name", sname},
                    {"command", svc.value("command", "python3")},
                    {"args", svc.contains("args") && svc["args"].is_array() ? svc["args"] : Json::array({dest.string()})},
                    {"intervalSeconds", svc.value("intervalSeconds", 60.0)},
                    {"autoStart", svc.value("autoStart", true)},
                };
                m_registry.Call(*this, "service.create", createParams);
            }
        }
    };

    auto toLower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    const std::string lowFilter = toLower(m_marketFilter);
    const UiFonts& fonts = GetFonts();

    ImGui::BeginChild("MarketplaceList", ImVec2(0.0f, -92.0f), false);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (m_marketItems.empty()) {
        ImGui::TextDisabled("No catalog items loaded yet. Click Refresh or install by URL below.");
    }
    for (const Json& item : m_marketItems) {
        const std::string id = item.value("id", "");
        const std::string name = item.value("name", id);
        const std::string desc = item.value("description", "");
        const std::string ver = item.value("version", "0.1.0");
        const std::string author = item.value("author", "community");
        const std::string category = item.value("category", "Mod");
        const std::string iconText = item.value("icon", name.size() >= 2 ? name.substr(0, 2) : name);
        const std::string accentHex = item.value("accent", "#3b82f6");
        const bool hasServices = item.contains("services") && item["services"].is_array() && !item["services"].empty();
        if (!lowFilter.empty()) {
            std::string hay = name + " " + desc + " " + author + " " + category;
            if (item.contains("tags") && item["tags"].is_array()) {
                for (const Json& tg : item["tags"]) {
                    if (tg.is_string()) hay += " " + tg.get<std::string>();
                }
            }
            if (toLower(hay).find(lowFilter) == std::string::npos) continue;
        }

        float rgb[4] = {0.23f, 0.51f, 0.96f, 1.0f};
        ParseHexColor(accentHex, rgb);
        const int ar = static_cast<int>(rgb[0] * 255.0f);
        const int ag = static_cast<int>(rgb[1] * 255.0f);
        const int ab = static_cast<int>(rgb[2] * 255.0f);
        const bool modInstalled = isInstalled(id);

        ImGui::PushID(id.c_str());
        dl->ChannelsSplit(2);
        dl->ChannelsSetCurrent(1);
        const ImVec2 cardMin = ImGui::GetCursorScreenPos();
        const float cardW = ImGui::GetContentRegionAvail().x;
        const float iconSz = 56.0f;
        const float padX = 14.0f;
        const float padY = 14.0f;

        // Draw real PNG icon if bundled in marketplace/icons/<id>.png or cached from iconUrl, else colored monogram badge.
        const ImVec2 iconMin(cardMin.x + padX, cardMin.y + padY);
        const ImVec2 iconMax(iconMin.x + iconSz, iconMin.y + iconSz);
        int iconW = 0, iconH = 0;
        uintptr_t iconTex = 0;
        {
            std::error_code iec;
            const std::filesystem::path appIcon = m_options.appDir / "marketplace" / "icons" / (id + ".png");
            const std::filesystem::path cwdIcon = std::filesystem::path("marketplace") / "icons" / (id + ".png");
            std::filesystem::path cacheIcon;
#if defined(_WIN32)
            if (const char* la = std::getenv("LOCALAPPDATA")) {
                cacheIcon = std::filesystem::path(la) / "A-UI" / "marketplace-icons" / (id + ".png");
            }
#else
            if (const char* h = std::getenv("HOME")) {
                cacheIcon = std::filesystem::path(h) / ".cache" / "a-ui" / "marketplace-icons" / (id + ".png");
            }
#endif
            if (std::filesystem::is_regular_file(appIcon, iec)) {
                iconTex = LoadGpuTexture(appIcon, iconW, iconH);
            } else if (std::filesystem::is_regular_file(cwdIcon, iec)) {
                iconTex = LoadGpuTexture(cwdIcon, iconW, iconH);
            } else if (!cacheIcon.empty() && std::filesystem::is_regular_file(cacheIcon, iec)) {
                iconTex = LoadGpuTexture(cacheIcon, iconW, iconH);
            } else {
                const std::string iconUrl = item.value("iconUrl", "");
                static std::set<std::string> s_iconFetchStarted;
                if (!cacheIcon.empty() && !iconUrl.empty() && (iconUrl.starts_with("https://") || iconUrl.starts_with("http://")) &&
                    !s_iconFetchStarted.contains(id)) {
                    s_iconFetchStarted.insert(id);
                    const std::filesystem::path bundledPy = FindPythonFile("python/runtime/python.exe");
                    std::thread([iconUrl, cacheIcon, bundledPy]() {
                        std::error_code dec;
                        std::filesystem::create_directories(cacheIcon.parent_path(), dec);
#if !defined(_WIN32)
                        (void)bundledPy;
                        const std::string cmd =
                            "python3 - <<'PY'\n"
                            "import urllib.request\n"
                            "req = urllib.request.Request(" + Json(iconUrl).dump() + ", headers={'User-Agent': 'a-ui'})\n"
                            "data = urllib.request.urlopen(req, timeout=15).read()\n"
                            "open(" + Json(cacheIcon.string()).dump() + ", 'wb').write(data)\n"
                            "PY\n";
                        std::system(cmd.c_str());
#else
                        if (std::filesystem::is_regular_file(bundledPy, dec)) {
                            const std::filesystem::path tmpPy = cacheIcon.parent_path() / "fetch_icon.py";
                            {
                                std::ofstream sc(tmpPy, std::ios::trunc);
                                sc << "import urllib.request\n"
                                   << "req = urllib.request.Request(" << Json(iconUrl).dump() << ", headers={'User-Agent': 'a-ui'})\n"
                                   << "data = urllib.request.urlopen(req, timeout=15).read()\n"
                                   << "open(" << Json(cacheIcon.string()).dump() << ", 'wb').write(data)\n";
                            }
                            DWORD rc = 1;
                            RunHiddenProcessWindows("\"" + bundledPy.string() + "\" \"" + tmpPy.string() + "\"", nullptr, rc);
                        }
#endif
                    }).detach();
                }
            }
        }
        if (iconTex != 0) {
            dl->AddImageRounded(static_cast<ImTextureID>(iconTex), iconMin, iconMax, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 12.0f);
            dl->AddRect(iconMin, iconMax, IM_COL32(255, 255, 255, 28), 12.0f, 0, 1.0f);
        } else {
            dl->AddRectFilled(iconMin, iconMax, IM_COL32(ar, ag, ab, 48), 12.0f);
            dl->AddRect(iconMin, iconMax, IM_COL32(ar, ag, ab, 175), 12.0f, 0, 1.3f);
            if (fonts.bold) ImGui::PushFont(fonts.bold);
            const ImVec2 glyphSz = ImGui::CalcTextSize(iconText.c_str());
            dl->AddText(ImVec2(iconMin.x + (iconSz - glyphSz.x) * 0.5f, iconMin.y + (iconSz - glyphSz.y) * 0.5f),
                        IM_COL32(ar, ag, ab, 255), iconText.c_str());
            if (fonts.bold) ImGui::PopFont();
        }

        // Indent ALL card text & buttons cleanly to the right of the icon (fixes overlap).
        const float textLeft = padX + iconSz + 14.0f;
        ImGui::SetCursorScreenPos(ImVec2(cardMin.x, cardMin.y + padY));
        ImGui::Indent(textLeft);
        ImGui::PushTextWrapPos(cardMin.x + cardW - 16.0f);

        if (fonts.bold) ImGui::PushFont(fonts.bold);
        ImGui::TextColored(ImVec4(0.93f, 0.95f, 0.98f, 1.0f), "%s", name.c_str());
        if (fonts.bold) ImGui::PopFont();

        ImGui::SameLine();
        ImGui::TextDisabled("v%s  ·  %s", ver.c_str(), author.c_str());

        if (modInstalled) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.26f, 0.85f, 0.56f, 1.0f), "● Installed");
        }

        // Crisp rounded metadata pills (no raw brackets).
        auto drawPill = [&](const std::string& label, int pr, int pg, int pb) {
            const ImVec2 pPos = ImGui::GetCursorScreenPos();
            const ImVec2 tSz = ImGui::CalcTextSize(label.c_str());
            const ImVec2 pMax(pPos.x + tSz.x + 12.0f, pPos.y + tSz.y + 4.0f);
            dl->AddRectFilled(pPos, pMax, IM_COL32(pr, pg, pb, 40), 4.0f);
            dl->AddRect(pPos, pMax, IM_COL32(pr, pg, pb, 120), 4.0f, 0, 1.0f);
            dl->AddText(ImVec2(pPos.x + 6.0f, pPos.y + 2.0f), IM_COL32(pr, pg, pb, 245), label.c_str());
            ImGui::Dummy(ImVec2(tSz.x + 12.0f, tSz.y + 4.0f));
        };
        ImGui::Dummy(ImVec2(0.0f, 1.0f));
        drawPill(category, ar, ag, ab);
        if (hasServices) {
            ImGui::SameLine(0.0f, 6.0f);
            drawPill("service", 235, 190, 90);
        }

        ImGui::Dummy(ImVec2(0.0f, 3.0f));
        ImGui::TextColored(ImVec4(0.73f, 0.76f, 0.81f, 1.0f), "%s", desc.c_str());
        ImGui::Dummy(ImVec2(0.0f, 5.0f));

        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(11.0f, 4.0f));
        if (modInstalled) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.22f, 0.28f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.25f, 0.30f, 0.38f, 1.0f));
            if (ImGui::SmallButton("Update")) {
                try { installBundle(item); } catch (const std::exception& e) { m_messages.push_back({"error", e.what()}); }
            }
            ImGui::PopStyleColor(2);
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.32f, 0.16f, 0.18f, 0.85f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.68f, 0.22f, 0.24f, 1.0f));
            if (ImGui::SmallButton("Uninstall")) {
                std::string err;
                m_mods.RemoveMod(id, err);
                if (hasServices) {
                    for (const Json& svc : item["services"]) {
                        std::string serr;
                        m_services.RemoveService(svc.value("name", ""), serr);
                    }
                }
            }
            ImGui::PopStyleColor(2);
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(rgb[0], rgb[1], rgb[2], 0.85f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(rgb[0], rgb[1], rgb[2], 1.0f));
            if (ImGui::SmallButton("Install")) {
                try { installBundle(item); } catch (const std::exception& e) { m_messages.push_back({"error", e.what()}); }
            }
            ImGui::PopStyleColor(2);
        }
        ImGui::PopStyleVar(2);
        ImGui::PopTextWrapPos();
        ImGui::Unindent(textLeft);

        const float cardMaxY = std::max(ImGui::GetCursorScreenPos().y + padY - 2.0f, iconMax.y + padY);
        dl->ChannelsSetCurrent(0);
        const ImVec2 cMin(cardMin.x + 2.0f, cardMin.y);
        const ImVec2 cMax(cardMin.x + cardW - 2.0f, cardMaxY);
        dl->AddRectFilled(cMin, cMax, IM_COL32(25, 27, 33, 225), 10.0f);
        dl->AddRect(cMin, cMax, IM_COL32(255, 255, 255, 18), 10.0f, 0, 1.0f);
        dl->AddRectFilled(cMin, ImVec2(cMin.x + 3.0f, cMax.y), IM_COL32(ar, ag, ab, 210), 10.0f, ImDrawFlags_RoundCornersLeft);
        dl->ChannelsMerge();

        ImGui::SetCursorScreenPos(ImVec2(cardMin.x, cardMaxY));
        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::PopID();
    }
    ImGui::EndChild();

    ImGui::Separator();
    ImGui::Spacing();
    ImGui::TextDisabled("Install from direct .py URL:");
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 5.0f));
    ImGui::SetNextItemWidth(140.0f);
    ImGui::InputTextWithHint("##mkt_name", "mod_id", &m_marketCustomName);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-90.0f);
    ImGui::InputTextWithHint("##mkt_url", "https://raw.githubusercontent.com/.../mod.py", &m_marketCustomUrl);
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(m_theme.accent[0], m_theme.accent[1], m_theme.accent[2], 0.90f));
    if (ImGui::Button("Install", ImVec2(82.0f, 0.0f)) && !m_marketCustomName.empty() && !m_marketCustomUrl.empty()) {
        try {
            m_registry.Call(*this, "mod.install", {{"name", m_marketCustomName}, {"url", m_marketCustomUrl}, {"scope", m_marketScope == 1 ? "global" : "local"}});
            m_marketCustomName.clear();
            m_marketCustomUrl.clear();
        } catch (const std::exception& e) {
            m_messages.push_back({"error", e.what()});
        }
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    ImGui::End();
}

void App::DrawTerminalPanel() {
    ImGui::SetNextWindowSize(ImVec2(720.0f, 260.0f), ImGuiCond_FirstUseEver);
    ImGui::Begin("Terminal", &m_showTerminal);
    if (!m_terminal || !m_terminal->IsRunning()) {
        if (ImGui::SmallButton("Start")) StartTerminalShell();
    } else {
        if (ImGui::SmallButton("Restart")) StartTerminalShell();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear")) m_terminalLines.clear();
    ImGui::SameLine();
    ImGui::TextDisabled("Shell:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160.0f);
    const char* shells[] = {
#if defined(_WIN32)
        "powershell.exe", "pwsh.exe", "cmd.exe"
#else
        "/bin/bash", "/bin/zsh", "/bin/sh", "pwsh"
#endif
    };
    if (ImGui::BeginCombo("##term_shell", m_terminalShell.c_str())) {
        for (const char* sh : shells) {
            if (ImGui::Selectable(sh, m_terminalShell == sh)) {
                m_terminalShell = sh;
                StartTerminalShell();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::Separator();

    const UiFonts& fonts = GetFonts();
    const float footerH = ImGui::GetFrameHeightWithSpacing() + 8.0f;
    ImGui::BeginChild("TerminalOutput", ImVec2(0.0f, -footerH), false);
    if (fonts.mono) ImGui::PushFont(fonts.mono);
    for (const std::string& line : m_terminalLines) {
        ImGui::TextUnformatted(line.c_str());
    }
    if (fonts.mono) ImGui::PopFont();
    if (m_terminalScroll) {
        ImGui::SetScrollHereY(1.0f);
        m_terminalScroll = false;
    }
    ImGui::EndChild();

    ImGui::SetNextItemWidth(-70.0f);
    const bool submitted = ImGui::InputTextWithHint("##term_in", "Type shell command and press Enter...", &m_terminalInput, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if ((ImGui::Button("Run", ImVec2(62.0f, 0.0f)) || submitted) && !m_terminalInput.empty()) {
        SendTerminalCommand(m_terminalInput);
        m_terminalInput.clear();
        ImGui::SetKeyboardFocusHere(-1);
    }
    ImGui::End();
}

namespace {

bool ShouldSkipBuildEntry(const std::string& name, bool isTopLevel, bool includeData) {
    if (name == "__pycache__" || name == ".DS_Store") return true;
    if (name.size() >= 4 && name.compare(name.size() - 4, 4, ".pyc") == 0) return true;
    if (isTopLevel) {
        static constexpr const char* kSkipTop[] = {
            ".git", ".agents", ".specs", ".vscode", ".idea", "chats", "tests",
            "dist", "node_modules", ".mcp.json", "AGENTS.md", "AGENTS.override.md",
            "DESIGN.md", "layout.ini", "antigravity_quota.json", "screenshot.png",
        };
        for (const char* s : kSkipTop) {
            if (name == s) return true;
        }
        if (name == "data" && !includeData) return true;
    } else {
        if (name.rfind("antigravity_quota", 0) == 0 ||
            name.rfind("antigravity-quota", 0) == 0 ||
            name.rfind("antigravity_sync", 0) == 0) {
            return true;
        }
    }
    return false;
}

void CopyFilteredTree(const std::filesystem::path& src,
                      const std::filesystem::path& dst,
                      bool isTopLevel,
                      bool includeData,
                      int& fileCount) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(src, ec)) return;
    fs::create_directories(dst, ec);
    for (const auto& entry : fs::directory_iterator(src, ec)) {
        const std::string name = entry.path().filename().string();
        if (ShouldSkipBuildEntry(name, isTopLevel, includeData)) continue;
        const fs::path target = dst / name;
        if (entry.is_directory(ec)) {
            CopyFilteredTree(entry.path(), target, false, includeData, fileCount);
        } else if (entry.is_regular_file(ec)) {
            fs::copy_file(entry.path(), target, fs::copy_options::overwrite_existing, ec);
            if (!ec) ++fileCount;
        }
    }
}

std::string HostOsKey() {
#if defined(_WIN32)
    return "windows-x64";
#elif defined(__APPLE__)
    return "macos-arm64";
#else
    return "linux-x64";
#endif
}

std::filesystem::path TemplateCacheDir(const std::string& targetOs) {
    namespace fs = std::filesystem;
    std::error_code ec;
#if defined(_WIN32)
    if (const char* localApp = std::getenv("LOCALAPPDATA")) {
        return fs::path(localApp) / "A-UI" / "templates" / targetOs;
    }
#else
    if (const char* home = std::getenv("HOME")) {
        return fs::path(home) / ".cache" / "a-ui" / "templates" / targetOs;
    }
#endif
    return fs::temp_directory_path(ec) / "aui-templates" / targetOs;
}

bool DownloadRuntimeTemplate(const std::string& targetOs,
                             const std::filesystem::path& cacheDir,
                             const std::filesystem::path& bundledPy,
                             std::string& error) {
    namespace fs = std::filesystem;
    const bool isWinTarget = (targetOs == "windows-x64");
    const std::string expectedExe = isWinTarget ? "aui.exe" : "aui";
    std::error_code ec;
    if (fs::is_regular_file(cacheDir / expectedExe, ec)) {
        return true;
    }

    const std::string asset =
        (targetOs == "windows-x64") ? "a-ui-windows-x64.zip" :
        (targetOs == "macos-arm64") ? "a-ui-macos-arm64.tar.gz" :
        "a-ui-linux-x64.tar.gz";
    const std::string url = "https://github.com/KlebersonCollab/a-ui/releases/latest/download/" + asset;

    fs::remove_all(cacheDir, ec);
    fs::create_directories(cacheDir, ec);
    const fs::path archivePath = cacheDir / asset;

#if !defined(_WIN32)
    (void)bundledPy;
    const std::string pyCmd =
        "python3 - <<'PY'\n"
        "import urllib.request, zipfile, tarfile, os\n"
        "url = " + Json(url).dump() + "\n"
        "arc = " + Json(archivePath.string()).dump() + "\n"
        "dst = " + Json(cacheDir.string()).dump() + "\n"
        "req = urllib.request.Request(url, headers={'User-Agent': 'a-ui'})\n"
        "open(arc, 'wb').write(urllib.request.urlopen(req, timeout=120).read())\n"
        "if arc.endswith('.zip'):\n"
        "    with zipfile.ZipFile(arc, 'r') as zf: zf.extractall(dst)\n"
        "else:\n"
        "    with tarfile.open(arc, 'r:gz') as tf: tf.extractall(dst)\n"
        "os.remove(arc)\n"
        "PY\n";
    if (std::system(pyCmd.c_str()) != 0 || !fs::is_regular_file(cacheDir / expectedExe, ec)) {
        error = "Failed to download runtime template for " + targetOs + " from " + url;
        return false;
    }
    return true;
#else
    DWORD exitCode = 1;
    bool ran = false;
    if (fs::is_regular_file(bundledPy, ec)) {
        const fs::path scriptPath = cacheDir / "fetch_template.py";
        {
            std::ofstream script(scriptPath, std::ios::trunc);
            script << "import urllib.request, zipfile, tarfile, os\n"
                   << "url = " << Json(url).dump() << "\n"
                   << "arc = " << Json(archivePath.string()).dump() << "\n"
                   << "dst = " << Json(cacheDir.string()).dump() << "\n"
                   << "req = urllib.request.Request(url, headers={'User-Agent': 'a-ui'})\n"
                   << "open(arc, 'wb').write(urllib.request.urlopen(req, timeout=120).read())\n"
                   << "if arc.endswith('.zip'):\n"
                   << "    with zipfile.ZipFile(arc, 'r') as zf: zf.extractall(dst)\n"
                   << "else:\n"
                   << "    with tarfile.open(arc, 'r:gz') as tf: tf.extractall(dst)\n"
                   << "os.remove(arc)\n";
        }
        const std::string cmd = "\"" + bundledPy.string() + "\" \"" + scriptPath.string() + "\"";
        ran = RunHiddenProcessWindows(cmd, nullptr, exitCode);
        fs::remove(scriptPath, ec);
    } else if (isWinTarget) {
        const std::string psCmd =
            "powershell.exe -NoProfile -NonInteractive -Command \""
            "$ProgressPreference='SilentlyContinue'; "
            "Invoke-WebRequest -Uri '" + EscapePowerShellSingleQuoted(url) +
            "' -OutFile '" + EscapePowerShellSingleQuoted(archivePath.string()) + "'; "
            "Expand-Archive -Path '" + EscapePowerShellSingleQuoted(archivePath.string()) +
            "' -DestinationPath '" + EscapePowerShellSingleQuoted(cacheDir.string()) + "' -Force; "
            "Remove-Item '" + EscapePowerShellSingleQuoted(archivePath.string()) + "' -Force\"";
        ran = RunHiddenProcessWindows(psCmd, nullptr, exitCode);
    }
    if (!ran || exitCode != 0 || !fs::is_regular_file(cacheDir / expectedExe, ec)) {
        error = "Failed to download runtime template for " + targetOs + " from " + url;
        return false;
    }
    return true;
#endif
}

} // namespace

Json App::BuildStandaloneApp(const std::string& appName,
                             const std::filesystem::path& outDir,
                             const std::string& targetOs,
                             const std::string& iconPath,
                             int width,
                             int height,
                             bool showChat,
                             bool showWorkbench,
                             bool showMenuBar,
                             bool showSidebar,
                             bool enableAgent,
                             bool includeData,
                             bool createArchive,
                             const std::vector<std::string>& selectedMods) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const std::string resolvedOs = (targetOs.empty() || targetOs == "current") ? HostOsKey() : targetOs;
    const bool isWinTarget = (resolvedOs == "windows-x64");
    const std::string safeName = appName.empty() ? "A-UI-App" : appName;
    const fs::path absOut = fs::weakly_canonical(outDir, ec);
    fs::path targetDir = (absOut.empty() ? outDir : absOut).lexically_normal();
    if (targetDir.filename().empty() || targetDir.filename() == ".") {
        targetDir = targetDir.parent_path();
    }

    // Resolve runtime source directory (local appDir for host OS, or cached GitHub Release template).
    fs::path runtimeDir = m_options.appDir;
    if (resolvedOs != HostOsKey()) {
        runtimeDir = TemplateCacheDir(resolvedOs);
        std::string dlErr;
        if (!DownloadRuntimeTemplate(resolvedOs, runtimeDir, FindPythonFile("python/runtime/python.exe"), dlErr)) {
            return {{"ok", false}, {"error", dlErr}, {"targetOs", resolvedOs}};
        }
    }

    fs::remove_all(targetDir, ec);
    fs::create_directories(targetDir, ec);
    if (ec) {
        return {{"ok", false}, {"error", "Failed to create output directory: " + ec.message()}};
    }

    int copiedFiles = 0;

    auto copyRuntimeFile = [&](const std::string& filename, bool executable) {
        const fs::path src = runtimeDir / filename;
        std::error_code fec;
        if (!fs::is_regular_file(src, fec)) return;
        const fs::path dst = targetDir / filename;
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, fec);
        if (!fec) {
            ++copiedFiles;
#if !defined(_WIN32)
            if (executable) {
                fs::permissions(dst, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read | fs::perms::others_exec, fec);
            }
#else
            (void)executable;
#endif
        }
    };

    if (isWinTarget) {
        copyRuntimeFile("aui.exe", false);
        copyRuntimeFile("aui-update.exe", false);
        copyRuntimeFile("SDL3.dll", false);
    } else {
        copyRuntimeFile("aui", true);
        copyRuntimeFile("aui-update", true);
    }
    CopyFilteredTree(runtimeDir / "python", targetDir / "python", false, true, copiedFiles);
    CopyFilteredTree(runtimeDir / "assets", targetDir / "assets", false, true, copiedFiles);

    // Copy workspace contents (mods, services, custom Python packages, state.json, optional data/) into app/
    const fs::path appContentDir = targetDir / "app";
    CopyFilteredTree(m_options.workspace, appContentDir, true, includeData, copiedFiles);

    // If user explicitly picked specific mods, remove unchecked mods from app/mods/.
    if (!selectedMods.empty()) {
        const fs::path builtModsDir = appContentDir / "mods";
        if (fs::is_directory(builtModsDir, ec)) {
            std::set<std::string> keep(selectedMods.begin(), selectedMods.end());
            for (const auto& entry : fs::directory_iterator(builtModsDir, ec)) {
                if (!entry.is_regular_file(ec) || entry.path().extension() != ".py") continue;
                const std::string stem = entry.path().stem().string();
                if (!keep.contains(stem)) {
                    fs::remove(entry.path(), ec);
                }
            }
        }
    }

    // Copy optional icon into app/icon.png
    std::string manifestIcon;
    if (!iconPath.empty()) {
        const fs::path srcIcon(iconPath);
        std::error_code iec;
        if (fs::is_regular_file(srcIcon, iec)) {
            fs::create_directories(appContentDir, iec);
            fs::copy_file(srcIcon, appContentDir / "icon.png", fs::copy_options::overwrite_existing, iec);
            if (!iec) {
                manifestIcon = "app/icon.png";
                ++copiedFiles;
            }
        }
    }

    // Emit standalone app.json manifest
    char accentHex[10] = {};
    std::snprintf(accentHex, sizeof(accentHex), "#%02x%02x%02x",
                  static_cast<int>(m_theme.accent[0] * 255.0f + 0.5f),
                  static_cast<int>(m_theme.accent[1] * 255.0f + 0.5f),
                  static_cast<int>(m_theme.accent[2] * 255.0f + 0.5f));
    Json manifest = {
        {"name", safeName},
        {"workspace", "app"},
        {"width", std::max(320, width)},
        {"height", std::max(240, height)},
        {"accent", std::string(accentHex)},
        {"showChat", showChat},
        {"showWorkbench", showWorkbench},
        {"showMenuBar", showMenuBar},
        {"showSidebar", showSidebar},
        {"includeGlobals", showWorkbench},
        {"enableAgent", enableAgent},
        {"offerRegister", false},
    };
    if (!manifestIcon.empty()) manifest["icon"] = manifestIcon;
    {
        std::ofstream out(targetDir / "app.json", std::ios::trunc);
        if (!out) {
            return {{"ok", false}, {"error", "Failed to write app.json"}};
        }
        out << manifest.dump(2) << "\n";
        ++copiedFiles;
    }

    std::string archivePath;
    if (createArchive) {
        const fs::path parent = targetDir.parent_path();
        std::string base = targetDir.filename().string();
        if (base.empty() || base == "." || base == "..") base = safeName;
        if (isWinTarget) {
            const fs::path zipPath = parent / (base + ".zip");
            std::error_code zec;
            fs::remove(zipPath, zec);
#if !defined(_WIN32)
            const std::string pyZip =
                "python3 - <<'PY'\n"
                "import shutil\n"
                "shutil.make_archive(" + Json((parent / base).string()).dump() +
                ", 'zip', root_dir=" + Json(parent.string()).dump() +
                ", base_dir=" + Json(base).dump() + ")\n"
                "PY\n";
            if (std::system(pyZip.c_str()) == 0 && fs::is_regular_file(zipPath, zec)) {
                archivePath = zipPath.string();
            }
#else
            DWORD exitCode = 1;
            const std::string psCmd =
                "powershell.exe -NoProfile -NonInteractive -Command \""
                "$ProgressPreference='SilentlyContinue'; "
                "Compress-Archive -Path '" + EscapePowerShellSingleQuoted(targetDir.string()) +
                "' -DestinationPath '" + EscapePowerShellSingleQuoted(zipPath.string()) + "' -Force\"";
            if (RunHiddenProcessWindows(psCmd, nullptr, exitCode) && exitCode == 0) {
                archivePath = zipPath.string();
            }
#endif
        } else {
            const fs::path tarPath = parent / (base + ".tar.gz");
            const std::string cmd = "tar -czf \"" + tarPath.string() + "\" -C \"" + parent.string() + "\" \"" + base + "\"";
            if (std::system(cmd.c_str()) == 0) {
                archivePath = tarPath.string();
            }
        }
    }

    return {
        {"ok", true},
        {"name", safeName},
        {"targetOs", resolvedOs},
        {"outDir", targetDir.string()},
        {"archivePath", archivePath},
        {"copiedFiles", copiedFiles},
    };
}

void App::DrawBuildAppModal() {
    if (m_openBuildPopup) {
        ImGui::OpenPopup("Build Standalone App");
        m_openBuildPopup = false;
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(540.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Build Standalone App", &m_showBuildModal, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("Package this workspace with the A-UI runtime and an app.json manifest. Non-host OS targets download and cache the release template automatically.");
        ImGui::Separator();

        static constexpr const char* kOsLabels[] = {"Current OS (local)", "Linux (x64)", "Windows (x64)", "macOS (arm64)"};
        static constexpr const char* kOsKeys[] = {"current", "linux-x64", "windows-x64", "macos-arm64"};
        if (ImGui::Combo("Target OS", &m_buildTargetOs, kOsLabels, 4)) {
            const std::string key = kOsKeys[m_buildTargetOs];
            const std::string suffix = (key == "current") ? "" : ("-" + key);
            m_buildOutDir = (m_options.workspace / "dist" / (m_buildName + suffix)).string();
        }
        ImGui::InputText("App Name", &m_buildName);
        ImGui::InputText("Output Folder", &m_buildOutDir);
        ImGui::InputText("Icon PNG (optional)", &m_buildIconPath);
        ImGui::SetNextItemWidth(110.0f);
        ImGui::InputInt("Width", &m_buildWidth);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.0f);
        ImGui::InputInt("Height", &m_buildHeight);
        if (m_buildWidth < 320) m_buildWidth = 320;
        if (m_buildHeight < 240) m_buildHeight = 240;

        ImGui::Spacing();
        ImGui::Checkbox("Show Chat panel", &m_buildShowChat);
        ImGui::Checkbox("Show Workbench panels (Registry / Services / Mods)", &m_buildShowWorkbench);
        ImGui::Checkbox("Show top Menu Bar", &m_buildShowMenuBar);
        ImGui::Checkbox("Show Sidebar / Activity Bar", &m_buildShowSidebar);
        ImGui::Checkbox("Enable ACP Agent on startup", &m_buildEnableAgent);
        ImGui::Checkbox("Include data/ folder (personal DB & cache)", &m_buildIncludeData);
        ImGui::Checkbox("Create distribution archive (.zip for Windows, .tar.gz for Unix)", &m_buildArchive);

        if (!m_buildModChoices.empty()) {
            ImGui::Spacing();
            ImGui::TextDisabled("Mods to include (workspace/mods):");
            for (auto& [modStem, enabled] : m_buildModChoices) {
                ImGui::Checkbox((modStem + "##bm_" + modStem).c_str(), &enabled);
            }
        }

        if (!m_buildStatus.empty()) {
            ImGui::Spacing();
            const ImVec4 col = m_buildStatusOk
                ? ImVec4(0.30f, 0.85f, 0.55f, 1.0f)
                : ImVec4(0.95f, 0.40f, 0.40f, 1.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, col);
            ImGui::TextWrapped("%s", m_buildStatus.c_str());
            ImGui::PopStyleColor();
        }

        ImGui::Spacing();
        ImGui::Separator();
        if (ImGui::Button("Build", ImVec2(120.0f, 0.0f))) {
            std::vector<std::string> pickedMods;
            for (const auto& [modStem, enabled] : m_buildModChoices) {
                if (enabled) pickedMods.push_back(modStem);
            }
            const Json res = BuildStandaloneApp(
                m_buildName,
                m_buildOutDir,
                kOsKeys[m_buildTargetOs],
                m_buildIconPath,
                m_buildWidth,
                m_buildHeight,
                m_buildShowChat,
                m_buildShowWorkbench,
                m_buildShowMenuBar,
                m_buildShowSidebar,
                m_buildEnableAgent,
                m_buildIncludeData,
                m_buildArchive,
                pickedMods);
            m_buildStatusOk = res.value("ok", false);
            if (m_buildStatusOk) {
                const std::string arch = res.value("archivePath", "");
                m_buildStatus = "[" + res.value("targetOs", "") + "] Built " +
                                std::to_string(res.value("copiedFiles", 0)) +
                                " files -> " + res.value("outDir", "");
                if (!arch.empty()) m_buildStatus += "\nArchive: " + arch;
                m_messages.push_back({"system", "[build] " + m_buildStatus});
                m_scrollToBottom = true;
            } else {
                m_buildStatus = "Build failed: " + res.value("error", "unknown error");
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Close", ImVec2(100.0f, 0.0f))) {
            m_showBuildModal = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

Json App::ExportToMarketplace(const std::string& id,
                                 const std::string& name,
                                 const std::string& version,
                                 const std::string& author,
                                 const std::string& category,
                                 const std::string& description,
                                 const std::string& bundleUrl,
                                 const std::filesystem::path& outDir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::string cleanId;
    for (char c : id) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
            cleanId.push_back(c);
        } else if (c == ' ') {
            cleanId.push_back('_');
        }
    }
    if (cleanId.empty()) return {{"ok", false}, {"error", "Invalid marketplace item id"}};

    const fs::path absOut = fs::weakly_canonical(outDir, ec);
    const fs::path targetDir = (absOut.empty() ? outDir : absOut).lexically_normal();
    fs::remove_all(targetDir, ec);
    fs::create_directories(targetDir, ec);
    if (ec) return {{"ok", false}, {"error", "Failed to create output directory: " + ec.message()}};

    const fs::path stageDir = targetDir / (".stage-" + cleanId);
    int copiedFiles = 0;
    CopyFilteredTree(m_options.workspace, stageDir, true, false, copiedFiles);

    const fs::path zipPath = targetDir / (cleanId + ".zip");
    bool zipped = false;
#if !defined(_WIN32)
    const std::string pyZip =
        "python3 - <<'PY'\n"
        "import shutil\n"
        "shutil.make_archive(" + Json((targetDir / cleanId).string()).dump() +
        ", 'zip', root_dir=" + Json(stageDir.string()).dump() + ")\n"
        "PY\n";
    zipped = (std::system(pyZip.c_str()) == 0 && fs::is_regular_file(zipPath, ec));
#else
    DWORD exitCode = 1;
    const std::string psCmd =
        "powershell.exe -NoProfile -NonInteractive -Command \""
        "$ProgressPreference='SilentlyContinue'; "
        "Compress-Archive -Path '" + EscapePowerShellSingleQuoted((stageDir / "*").string()) +
        "' -DestinationPath '" + EscapePowerShellSingleQuoted(zipPath.string()) + "' -Force\"";
    zipped = (RunHiddenProcessWindows(psCmd, nullptr, exitCode) && exitCode == 0 && fs::is_regular_file(zipPath, ec));
#endif
    fs::remove_all(stageDir, ec);
    if (!zipped) {
        return {{"ok", false}, {"error", "Failed to create marketplace zip bundle"}};
    }

    char accentHex[10] = {};
    std::snprintf(accentHex, sizeof(accentHex), "#%02x%02x%02x",
                  static_cast<int>(m_theme.accent[0] * 255.0f + 0.5f),
                  static_cast<int>(m_theme.accent[1] * 255.0f + 0.5f),
                  static_cast<int>(m_theme.accent[2] * 255.0f + 0.5f));
    const std::string displayName = name.empty() ? cleanId : name;
    const std::string iconText = displayName.size() >= 2 ? displayName.substr(0, 2) : displayName;

    Json servicesMeta = Json::array();
    const fs::path svcDir = m_options.workspace / "services";
    if (fs::is_directory(svcDir, ec)) {
        for (const auto& entry : fs::directory_iterator(svcDir, ec)) {
            if (!entry.is_regular_file(ec) || entry.path().extension() != ".json") continue;
            const std::string fname = entry.path().filename().string();
            if (fname.rfind("antigravity", 0) == 0) continue;
            std::ifstream in(entry.path());
            if (!in) continue;
            try {
                servicesMeta.push_back(Json::parse(in));
            } catch (...) {}
        }
    }

    const Json entry = {
        {"id", cleanId},
        {"name", displayName},
        {"version", version.empty() ? "0.1.0" : version},
        {"author", author.empty() ? "community" : author},
        {"category", category.empty() ? "Apps" : category},
        {"icon", iconText},
        {"accent", std::string(accentHex)},
        {"tags", Json::array({"bundle", "app"})},
        {"description", description},
        {"bundleUrl", bundleUrl.empty() ? ("https://github.com/OWNER/REPO/releases/latest/download/" + cleanId + ".zip") : bundleUrl},
        {"services", servicesMeta},
    };
    const fs::path entryPath = targetDir / "registry-entry.json";
    {
        std::ofstream out(entryPath, std::ios::trunc);
        if (!out) return {{"ok", false}, {"error", "Failed to write registry-entry.json"}};
        out << entry.dump(2) << "\n";
    }

    return {
        {"ok", true},
        {"id", cleanId},
        {"outDir", targetDir.string()},
        {"bundlePath", zipPath.string()},
        {"registryEntryPath", entryPath.string()},
        {"copiedFiles", copiedFiles},
    };
}

void App::DrawExportMarketModal() {
    if (m_openExportMarketPopup) {
        ImGui::OpenPopup("Export to Marketplace");
        m_openExportMarketPopup = false;
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(540.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Export to Marketplace", &m_showExportMarketModal, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("Package this workspace as a Marketplace bundle (.zip + registry-entry.json). Upload the .zip to a release and paste registry-entry.json into marketplace/registry.json.");
        ImGui::Separator();

        ImGui::InputText("ID", &m_exportId);
        ImGui::InputText("Name", &m_exportName);
        ImGui::InputText("Version", &m_exportVersion);
        ImGui::InputText("Author", &m_exportAuthor);
        ImGui::InputText("Category", &m_exportCategory);
        ImGui::InputText("Description", &m_exportDesc);
        ImGui::InputText("Bundle URL", &m_exportBundleUrl);
        ImGui::InputText("Output Folder", &m_exportOutDir);

        if (!m_exportStatus.empty()) {
            ImGui::Spacing();
            const ImVec4 col = m_exportStatusOk
                ? ImVec4(0.30f, 0.85f, 0.55f, 1.0f)
                : ImVec4(0.95f, 0.40f, 0.40f, 1.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, col);
            ImGui::TextWrapped("%s", m_exportStatus.c_str());
            ImGui::PopStyleColor();
        }

        ImGui::Spacing();
        ImGui::Separator();
        if (ImGui::Button("Export", ImVec2(120.0f, 0.0f))) {
            const Json res = ExportToMarketplace(
                m_exportId,
                m_exportName,
                m_exportVersion,
                m_exportAuthor,
                m_exportCategory,
                m_exportDesc,
                m_exportBundleUrl,
                m_exportOutDir);
            m_exportStatusOk = res.value("ok", false);
            if (m_exportStatusOk) {
                m_exportStatus = "Exported " + std::to_string(res.value("copiedFiles", 0)) +
                                 " files\nBundle: " + res.value("bundlePath", "") +
                                 "\nEntry: " + res.value("registryEntryPath", "");
                m_messages.push_back({"system", "[marketplace] " + m_exportStatus});
                m_scrollToBottom = true;
            } else {
                m_exportStatus = "Export failed: " + res.value("error", "unknown error");
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Close", ImVec2(100.0f, 0.0f))) {
            m_showExportMarketModal = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

Json App::ScaffoldNewApp(const std::string& id,
                            const std::string& title,
                            bool withService,
                            bool withManifest) {
    namespace fs = std::filesystem;
    std::string cleanId;
    for (char c : id) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
            cleanId.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        } else if (c == ' ') {
            cleanId.push_back('_');
        }
    }
    if (cleanId.empty()) return {{"ok", false}, {"error", "Invalid app id"}};
    const std::string displayTitle = title.empty() ? cleanId : title;

    std::error_code ec;
    const fs::path modsDir = m_options.workspace / "mods";
    fs::create_directories(modsDir, ec);
    const fs::path modPath = modsDir / (cleanId + ".py");
    {
        std::ofstream out(modPath, std::ios::trunc);
        if (!out) return {{"ok", false}, {"error", "Failed to write " + modPath.string()}};
        out << "\"\"\"\n"
            << "name: " << displayTitle << "\n"
            << "id: " << cleanId << "\n"
            << "version: 0.1.0\n"
            << "description: " << displayTitle << " app for A-UI.\n"
            << "author: Local\n"
            << "\"\"\"\n\n"
            << "import aui\n"
            << "from aui import ui\n\n"
            << "aui.state.setdefault('count', 0)\n\n"
            << "def draw():\n"
            << "    ui.text(" << Json(displayTitle).dump() << ")\n"
            << "    ui.separator()\n"
            << "    if ui.button('Click me'):\n"
            << "        aui.state['count'] += 1\n"
            << "    ui.value('Count', str(aui.state['count']))\n\n"
            << "aui.panel(" << Json(displayTitle).dump() << ", draw)\n";
    }

    std::string servicePath;
    if (withService) {
        const fs::path svcDir = m_options.workspace / "services";
        fs::create_directories(svcDir, ec);
        const std::string scriptName = cleanId + "_worker.py";
        {
            std::ofstream s(svcDir / scriptName, std::ios::trunc);
            s << "import json, time\n"
              << "from pathlib import Path\n"
              << "out = Path('" << cleanId << "_status.json')\n"
              << "out.write_text(json.dumps({'updatedAt': time.time(), 'ok': True}))\n";
        }
        const Json svcJson = {
            {"name", cleanId + "-worker"},
            {"command", "python3"},
            {"args", Json::array({scriptName})},
            {"cwd", ""},
            {"intervalSeconds", 60.0},
            {"autoStart", true},
        };
        const fs::path mPath = svcDir / (cleanId + "-worker.json");
        std::ofstream m(mPath, std::ios::trunc);
        m << svcJson.dump(2) << "\n";
        servicePath = mPath.string();
    }

    std::string manifestPath;
    if (withManifest) {
        const Json appManifest = {
            {"name", displayTitle},
            {"workspace", "app"},
            {"width", 1280},
            {"height", 780},
            {"showChat", false},
            {"showWorkbench", false},
            {"showMenuBar", true},
            {"enableAgent", false},
            {"offerRegister", false},
        };
        const fs::path aPath = m_options.workspace / "app.json";
        std::ofstream a(aPath, std::ios::trunc);
        a << appManifest.dump(2) << "\n";
        manifestPath = aPath.string();
    }

    m_mods.ReloadAll();
    if (withService) m_services.LoadAll();
    return {
        {"ok", true},
        {"id", cleanId},
        {"modPath", modPath.string()},
        {"servicePath", servicePath},
        {"manifestPath", manifestPath},
    };
}

void App::DrawNewAppModal() {
    if (m_openNewAppPopup) {
        ImGui::OpenPopup("New App / Mod");
        m_openNewAppPopup = false;
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(480.0f, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("New App / Mod", &m_showNewAppModal, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("Scaffold a new marketplace-compatible mod inside this workspace.");
        ImGui::Separator();
        ImGui::InputText("ID", &m_newAppId);
        ImGui::InputText("Title", &m_newAppTitle);
        ImGui::Checkbox("Include background service worker", &m_newAppWithService);
        ImGui::Checkbox("Write default app.json template", &m_newAppWithManifest);
        if (!m_newAppStatus.empty()) {
            ImGui::Spacing();
            const ImVec4 col = m_newAppStatusOk
                ? ImVec4(0.30f, 0.85f, 0.55f, 1.0f)
                : ImVec4(0.95f, 0.40f, 0.40f, 1.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, col);
            ImGui::TextWrapped("%s", m_newAppStatus.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::Spacing();
        ImGui::Separator();
        if (ImGui::Button("Create", ImVec2(110.0f, 0.0f))) {
            const Json res = ScaffoldNewApp(m_newAppId, m_newAppTitle, m_newAppWithService, m_newAppWithManifest);
            m_newAppStatusOk = res.value("ok", false);
            m_newAppStatus = m_newAppStatusOk
                ? ("Created " + res.value("modPath", ""))
                : ("Failed: " + res.value("error", "unknown error"));
        }
        ImGui::SameLine();
        if (ImGui::Button("Close", ImVec2(100.0f, 0.0f))) {
            m_showNewAppModal = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void App::DrawSettingsPanel() {
    static std::string selected = "Appearance";
    ImGui::SetNextWindowSize(ImVec2(640.0f, 440.0f), ImGuiCond_FirstUseEver);
    ImGui::Begin("Settings", &m_showSettings);

    // Left category sidebar (VS Code style)
    ImGui::BeginChild("SettingsCategories", ImVec2(170.0f, 0.0f), ImGuiChildFlags_Borders);
    for (const char* cat : {"Appearance", "Agent", "Updates", "Paths & Runtime"}) {
        if (ImGui::Selectable(cat, selected == cat)) selected = cat;
    }
    const Json modList = m_mods.DescribeMods();
    if (!modList.empty()) {
        ImGui::Spacing();
        ImGui::TextDisabled("MODS");
        ImGui::Separator();
        for (const Json& mod : modList) {
            const std::string name = mod.value("name", "");
            const std::string cat = "mod:" + name;
            if (ImGui::Selectable(name.c_str(), selected == cat)) selected = cat;
        }
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // Right settings page
    ImGui::BeginChild("SettingsBody", ImVec2(0.0f, 0.0f), false);
    if (selected == "Appearance") {
        ImGui::TextColored(ImVec4(m_theme.accent[0], m_theme.accent[1], m_theme.accent[2], 1.0f), "Appearance");
        ImGui::Separator();
        if (ImGui::ColorEdit3("Accent color", m_theme.accent)) {
            ApplyTheme(m_theme);
            SaveState();
        }
    } else if (selected == "Agent") {
        ImGui::TextColored(ImVec4(m_theme.accent[0], m_theme.accent[1], m_theme.accent[2], 1.0f), "Agent");
        ImGui::Separator();
        ImGui::TextDisabled("Provider: %s", m_activeProvider.c_str());
        if (m_agent) {
            ImGui::TextDisabled("Model: %s", m_agent->CurrentModel().empty() ? "(default)" : m_agent->CurrentModel().c_str());
            bool bypass = m_agent->BypassPermissions();
            if (ImGui::Checkbox("Bypass permissions (auto-allow tools)", &bypass)) {
                m_savedBypass = bypass;
                m_agent->SetBypassPermissions(bypass);
                SaveState();
            }
        }
    } else if (selected == "Updates") {
        ImGui::TextColored(ImVec4(m_theme.accent[0], m_theme.accent[1], m_theme.accent[2], 1.0f), "Updates (GitHub Releases)");
        ImGui::Separator();
        if (ImGui::InputTextWithHint("GitHub repo", "owner/a-ui", &m_githubRepo)) {
            SaveState();
        }
        if (ImGui::Checkbox("Auto-check for updates (startup & every 6h)", &m_autoCheckUpdates)) {
            SaveState();
        }
        ImGui::TextDisabled("Current version: v%s", AUI_VERSION);
    } else if (selected == "Paths & Runtime") {
        ImGui::TextColored(ImVec4(m_theme.accent[0], m_theme.accent[1], m_theme.accent[2], 1.0f), "Paths & Runtime");
        ImGui::Separator();
        ImGui::TextDisabled("Workspace: %s", m_options.workspace.string().c_str());
        ImGui::TextDisabled("Local mods: %s", (m_options.workspace / "mods").string().c_str());
        ImGui::TextDisabled("Services: %s", (m_options.workspace / "services").string().c_str());
        ImGui::TextDisabled("MCP socket: %s", m_channel.SocketPath().empty() ? "(off)" : m_channel.SocketPath().c_str());
        ImGui::TextDisabled("Python 3.14 mods host: %s", m_mods.IsReady() ? "active" : "inactive");
        ImGui::TextDisabled("Exposed operations: %zu", m_registry.All().size());
    } else {
        bool changed = false;
        if (!m_mods.DrawModSettingsSections(selected, changed)) {
            ImGui::TextDisabled("This mod has not registered settings yet via `aui.setting(...)`.");
        }
        if (changed) SaveState();
    }
    ImGui::EndChild();

    ImGui::End();
}

void App::DrawCommandPalette() {
    ImGui::OpenPopup("Command Palette");
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(520.0f, 340.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Command Palette", &m_showPalette, ImGuiWindowFlags_NoResize)) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##palette_filter", "Search operations (e.g. mod, service, snapshot, theme)...", &m_paletteFilter);
        ImGui::Separator();
        ImGui::BeginChild("PaletteList", ImVec2(0.0f, -34.0f));
        for (const Operation& op : m_registry.All()) {
            if (!m_paletteFilter.empty() &&
                op.name.find(m_paletteFilter) == std::string::npos &&
                op.description.find(m_paletteFilter) == std::string::npos) {
                continue;
            }
            const char* badge = op.effect == OperationEffect::Reads ? "READ" : "CHANGE";
            const std::string label = std::string("[") + badge + "] " + op.name;
            if (ImGui::Selectable(label.c_str())) {
                if (op.inputSchema.value("required", Json::array()).empty()) {
                    try {
                        const Json res = m_registry.Call(*this, op.name, Json::object());
                        m_messages.push_back({"system", op.name + " -> " + res.dump()});
                        m_scrollToBottom = true;
                    } catch (const std::exception& e) {
                        m_messages.push_back({"error", e.what()});
                    }
                } else {
                    m_messages.push_back({"system", "Run via chat or MCP: `" + op.name + "` — " + op.description});
                    m_scrollToBottom = true;
                }
                m_showPalette = false;
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", op.description.c_str());
        }
        ImGui::EndChild();
        if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            m_showPalette = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void App::DrawDockspace(const char*) {
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::SetNextWindowViewport(viewport->ID);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDocking |
                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;
    if (m_options.manifest.showMenuBar) {
        flags |= ImGuiWindowFlags_MenuBar;
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin("AUI_DockHost", nullptr, flags);
    ImGui::PopStyleVar(3);

    float actualMenuBarH = 0.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(9.0f, 7.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 6.0f));
    ImGui::PushStyleColor(ImGuiCol_MenuBarBg, ImVec4(0.078f, 0.082f, 0.094f, 1.0f));
    const bool menuBarOpen = m_options.manifest.showMenuBar && ImGui::BeginMenuBar();
    if (menuBarOpen) {
        const ImVec2 mbPos = ImGui::GetWindowPos();
        const float mbW = ImGui::GetWindowWidth();
        const float mbH = ImGui::GetFrameHeight();
        actualMenuBarH = mbH;
        ImDrawList* mbDl = ImGui::GetWindowDrawList();
        const ImU32 accentU32 = ImGui::ColorConvertFloat4ToU32(
            ImVec4(m_theme.accent[0], m_theme.accent[1], m_theme.accent[2], 1.0f));
        mbDl->AddCircleFilled(ImVec2(mbPos.x + 14.0f, mbPos.y + mbH * 0.5f), 4.0f, accentU32);
        mbDl->AddLine(ImVec2(mbPos.x, mbPos.y + mbH - 0.5f), ImVec2(mbPos.x + mbW, mbPos.y + mbH - 0.5f), IM_COL32(43, 45, 50, 255), 1.0f);
        ImGui::Dummy(ImVec2(14.0f, 0.0f));
        const UiFonts& mbFonts = GetFonts();
        if (mbFonts.bold) ImGui::PushFont(mbFonts.bold);
        ImGui::TextColored(ImVec4(0.92f, 0.94f, 0.97f, 1.0f), "%s", m_options.manifest.name.c_str());
        if (mbFonts.bold) ImGui::PopFont();
        ImGui::Dummy(ImVec2(6.0f, 0.0f));
        const bool standaloneCleanTitle = m_options.manifest.loaded && !m_options.manifest.showWorkbench;
        if (!standaloneCleanTitle && ImGui::BeginMenu("View")) {
            if (ImGui::MenuItem("Sidebar (Ctrl+B)", nullptr, &m_sidebarOpen)) {
                SaveState();
            }
            const auto modPanels = m_mods.PanelToggles();
            if (!modPanels.empty()) {
                ImGui::Separator();
                for (const auto& [title, openFlag] : modPanels) {
                    if (ImGui::MenuItem(title.c_str(), nullptr, openFlag)) {
                        m_mods.SetPanelStates({{title, *openFlag}});
                        SaveState();
                    }
                }
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Reset Layout")) {
                m_sidebarOpen = true;
                for (const auto& [title, openFlag] : modPanels) {
                    *openFlag = true;
                    m_mods.SetPanelStates({{title, true}});
                }
                std::error_code ec;
                std::filesystem::remove(m_options.workspace / "layout.ini", ec);
                m_firstLayout = true;
                SaveState();
            }
            ImGui::EndMenu();
        }
        if (!standaloneCleanTitle && ImGui::BeginMenu("Workspace")) {
            if (ImGui::MenuItem("New App / Mod...")) {
                m_newAppStatus.clear();
                m_showNewAppModal = true;
                m_openNewAppPopup = true;
            }
            if (ImGui::MenuItem("Build Standalone App...")) {
                if (m_buildName.empty() || m_buildName == "." || m_buildName == "..") {
                    std::error_code wec;
                    const std::filesystem::path absWs = std::filesystem::weakly_canonical(m_options.workspace, wec);
                    m_buildName = (wec || absWs.empty()) ? m_options.workspace.filename().string() : absWs.filename().string();
                    if (m_buildName.empty() || m_buildName == "." || m_buildName == "..") m_buildName = "A-UI-App";
                }
                if (m_buildOutDir.empty()) {
                    m_buildOutDir = (m_options.workspace / "dist" / m_buildName).string();
                }
                m_buildModChoices.clear();
                std::error_code mec;
                const std::filesystem::path wsMods = m_options.workspace / "mods";
                if (std::filesystem::is_directory(wsMods, mec)) {
                    for (const auto& entry : std::filesystem::directory_iterator(wsMods, mec)) {
                        if (!entry.is_regular_file(mec) || entry.path().extension() != ".py") continue;
                        const std::string stem = entry.path().stem().string();
                        const bool defaultOn = (stem.rfind("antigravity_quota", 0) != 0);
                        m_buildModChoices.emplace_back(stem, defaultOn);
                    }
                }
                m_buildStatus.clear();
                m_showBuildModal = true;
                m_openBuildPopup = true;
            }
            if (ImGui::MenuItem("Export to Marketplace...")) {
                if (m_exportId.empty() || m_exportId == "." || m_exportId == "..") {
                    std::error_code wec;
                    const std::filesystem::path absWs = std::filesystem::weakly_canonical(m_options.workspace, wec);
                    m_exportId = (wec || absWs.empty()) ? m_options.workspace.filename().string() : absWs.filename().string();
                    if (m_exportId.empty() || m_exportId == "." || m_exportId == "..") m_exportId = "my_app";
                }
                if (m_exportName.empty()) m_exportName = m_exportId;
                if (m_exportOutDir.empty()) {
                    m_exportOutDir = (m_options.workspace / "dist" / ("marketplace-" + m_exportId)).string();
                }
                m_exportStatus.clear();
                m_showExportMarketModal = true;
                m_openExportMarketPopup = true;
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Git Snapshot")) {
                const Json res = m_registry.Call(*this, "workspace.snapshot", {{"message", "Manual snapshot"}});
                m_messages.push_back({"system", res.value("ok", false) ? "Workspace snapshot saved." : "Snapshot failed (nothing to commit or git missing)."});
                m_scrollToBottom = true;
            }
            if (ImGui::MenuItem("Rollback Changes")) {
                const Json res = m_registry.Call(*this, "workspace.rollback", Json::object());
                m_messages.push_back({"system", res.value("ok", false) ? "Workspace rolled back to last snapshot." : "Rollback failed."});
                m_scrollToBottom = true;
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Check for updates (GitHub)")) {
                if (m_githubRepo.empty()) {
                    m_messages.push_back({"system", "Set GitHub repo in Settings -> Updates (current: v" AUI_VERSION ")."});
                } else {
#if defined(_WIN32)
                    const std::string assetName = "a-ui-windows-x64.zip";
#elif defined(__APPLE__)
                    const std::string assetName = "a-ui-macos-arm64.tar.gz";
#else
                    const std::string assetName = "a-ui-linux-x64.tar.gz";
#endif
                    const std::string cmd =
                        "python3 - <<'PY'\n"
                        "import urllib.request, urllib.error, json\n"
                        "hdr = {'User-Agent': 'a-ui'}\n"
                        "repo = " + Json(m_githubRepo).dump() + "\n"
                        "want = " + Json(assetName).dump() + "\n"
                        "def fetch(u):\n"
                        "    return json.loads(urllib.request.urlopen(urllib.request.Request(u, headers=hdr), timeout=6).read())\n"
                        "try:\n"
                        "    req = urllib.request.Request('https://github.com/' + repo + '/releases/latest', headers=hdr, method='HEAD')\n"
                        "    with urllib.request.urlopen(req, timeout=6) as r:\n"
                        "        final_url = r.geturl()\n"
                        "    tag = final_url.rstrip('/').split('/tag/')[-1] if '/tag/' in final_url else ''\n"
                        "    if tag:\n"
                        "        url = 'https://github.com/' + repo + '/releases/download/' + tag + '/' + want\n"
                        "        print(json.dumps({'tag': tag, 'url': url}))\n"
                        "    else:\n"
                        "        d = fetch('https://api.github.com/repos/' + repo + '/releases/latest')\n"
                        "        tag = d.get('tag_name', '')\n"
                        "        url = next((a.get('browser_download_url','') for a in d.get('assets',[]) if a.get('name') == want), '')\n"
                        "        print(json.dumps({'tag': tag, 'url': url}))\n"
                        "except urllib.error.HTTPError as e:\n"
                        "    print(json.dumps({'error': 'GitHub HTTP ' + str(e.code)}))\n"
                        "except Exception as ex:\n"
                        "    print(json.dumps({'error': str(ex)}))\n"
                        "PY\n";
                    FILE* pipe = popen(cmd.c_str(), "r");
                    std::string out;
                    if (pipe) {
                        char buf[1024];
                        while (fgets(buf, sizeof(buf), pipe)) out += buf;
                        pclose(pipe);
                    }
                    try {
                        const Json info = Json::parse(out);
                        if (info.contains("error")) {
                            m_messages.push_back({"error", info.value("error", "Update check failed")});
                        } else {
                            const std::string tag = info.value("tag", "");
                            const std::string url = info.value("url", "");
                            if (!tag.empty() && tag != std::string("v") + AUI_VERSION && !url.empty()) {
                                m_remoteUpdateTag = tag;
                                m_remoteUpdateUrl = url;
                                m_messages.push_back({"system", "Update available: " + tag + " (current: v" AUI_VERSION "). Click 'Upgrade to " + tag + "' in the top bar."});
                            } else {
                                m_remoteUpdateTag.clear();
                                m_remoteUpdateUrl.clear();
                                m_messages.push_back({"system", "Up to date (current: v" AUI_VERSION ", latest: " + tag + ")."});
                            }
                        }
                    } catch (...) {
                        m_messages.push_back({"error", "Could not parse GitHub release response."});
                    }
                }
                m_scrollToBottom = true;
            }
            if (!m_remoteUpdateTag.empty() && !m_remoteUpdateUrl.empty()) {
                if (ImGui::MenuItem(("Upgrade to " + m_remoteUpdateTag).c_str())) {
                    InstallRemoteUpdate();
                }
            }
            ImGui::EndMenu();
        }
        // Centered VS Code-style Command Center pill (Ctrl+K)
        const float mbCurX = ImGui::GetCursorPosX();
        const float pillW = std::min(340.0f, mbW * 0.28f);
        const float pillX = (mbW - pillW) * 0.5f;
        float centerX0 = 0.0f;
        float centerX1 = 0.0f;
        if (!standaloneCleanTitle && mbW > 860.0f && pillX > mbCurX + 16.0f) {
            ImGui::SetCursorPosX(pillX);
            const ImVec2 pillPos = ImGui::GetCursorScreenPos();
            const float pillH = ImGui::GetFrameHeight() - 8.0f;
            const ImVec2 p0(pillPos.x, pillPos.y + 4.0f);
            const ImVec2 p1(pillPos.x + pillW, pillPos.y + 4.0f + pillH);
            centerX0 = p0.x - mbPos.x;
            centerX1 = p1.x - mbPos.x;
            ImGui::SetCursorScreenPos(p0);
            ImGui::InvisibleButton("##cmd_center_pill", ImVec2(pillW, pillH));
            const bool pillHov = ImGui::IsItemHovered();
            if (ImGui::IsItemClicked()) {
                m_showPalette = true;
                m_paletteFilter.clear();
            }
            mbDl->AddRectFilled(p0, p1, pillHov ? IM_COL32(42, 45, 52, 255) : IM_COL32(31, 33, 39, 255), 5.0f);
            mbDl->AddRect(p0, p1, pillHov ? IM_COL32(82, 88, 102, 255) : IM_COL32(52, 55, 63, 255), 5.0f, 0, 1.0f);
            const std::string label = "Search or run command...  (Ctrl+K)";
            const ImVec2 lsz = ImGui::CalcTextSize(label.c_str());
            mbDl->AddText(ImVec2(p0.x + (pillW - lsz.x) * 0.5f, p0.y + (pillH - lsz.y) * 0.5f),
                          pillHov ? IM_COL32(226, 232, 240, 255) : IM_COL32(148, 155, 168, 255),
                          label.c_str());
        }

        // Right-aligned action badges + custom borderless window controls (Minimize, Maximize, Close)
        const bool hasWinBtns = static_cast<bool>(m_winControls.close);
        const float winBtnsW = hasWinBtns ? (42.0f * 3.0f) : 0.0f;
        float badgesW = 0.0f;
        if (m_options.safeMode) badgesW += 82.0f;
        if (m_updateAvailable) badgesW += 132.0f;
        if (!m_remoteUpdateTag.empty() && !m_remoteUpdateUrl.empty()) badgesW += 136.0f;
        const float rightUsed = winBtnsW + badgesW + (badgesW > 0.0f ? 8.0f : 0.0f);

        if (badgesW > 0.0f && mbW - rightUsed > ImGui::GetCursorPosX()) {
            ImGui::SetCursorPosX(mbW - rightUsed);
        }
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 2.0f));
        if (!m_remoteUpdateTag.empty() && !m_remoteUpdateUrl.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.65f, 0.38f, 0.90f));
            if (ImGui::SmallButton(("Upgrade " + m_remoteUpdateTag).c_str())) {
                InstallRemoteUpdate();
            }
            ImGui::PopStyleColor();
            ImGui::SameLine(0.0f, 6.0f);
        }
        if (m_updateAvailable) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(m_theme.accent[0], m_theme.accent[1], m_theme.accent[2], 0.90f));
            if (ImGui::SmallButton("Restart to update")) {
                TriggerRestartToUpdate();
            }
            ImGui::PopStyleColor();
            ImGui::SameLine(0.0f, 6.0f);
        }
        if (m_options.safeMode) {
            ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.25f, 1.0f), "SAFE MODE");
        }
        ImGui::PopStyleVar(2);

        if (hasWinBtns) {
            const float bxStart = mbPos.x + mbW - winBtnsW;
            auto winCtrlBtn = [&](const char* id, float bx, int kind) {
                ImGui::SetCursorScreenPos(ImVec2(bx, mbPos.y));
                ImGui::InvisibleButton(id, ImVec2(42.0f, mbH));
                const bool hov = ImGui::IsItemHovered();
                const bool clk = ImGui::IsItemClicked();
                if (hov) {
                    const ImU32 bg = (kind == 2) ? IM_COL32(215, 38, 52, 235) : IM_COL32(255, 255, 255, 22);
                    mbDl->AddRectFilled(ImVec2(bx, mbPos.y), ImVec2(bx + 42.0f, mbPos.y + mbH - 1.0f), bg);
                }
                const ImU32 fg = hov ? IM_COL32(255, 255, 255, 255) : IM_COL32(180, 186, 198, 255);
                const ImVec2 c(bx + 21.0f, mbPos.y + mbH * 0.5f);
                if (kind == 0) {
                    mbDl->AddLine(ImVec2(c.x - 5.0f, c.y + 0.5f), ImVec2(c.x + 5.0f, c.y + 0.5f), fg, 1.3f);
                } else if (kind == 1) {
                    const bool maxd = m_winControls.isMaximized && m_winControls.isMaximized();
                    if (maxd) {
                        mbDl->AddRect(ImVec2(c.x - 3.5f, c.y - 5.0f), ImVec2(c.x + 5.0f, c.y + 3.0f), fg, 0.0f, 0, 1.2f);
                        mbDl->AddRectFilled(ImVec2(c.x - 5.5f, c.y - 2.5f), ImVec2(c.x + 3.0f, c.y + 5.5f), IM_COL32(20, 21, 24, 255));
                        mbDl->AddRect(ImVec2(c.x - 5.5f, c.y - 2.5f), ImVec2(c.x + 3.0f, c.y + 5.5f), fg, 0.0f, 0, 1.2f);
                    } else {
                        mbDl->AddRect(ImVec2(c.x - 4.5f, c.y - 4.5f), ImVec2(c.x + 4.5f, c.y + 4.5f), fg, 0.0f, 0, 1.2f);
                    }
                } else {
                    mbDl->AddLine(ImVec2(c.x - 4.5f, c.y - 4.5f), ImVec2(c.x + 4.5f, c.y + 4.5f), fg, 1.3f);
                    mbDl->AddLine(ImVec2(c.x + 4.5f, c.y - 4.5f), ImVec2(c.x - 4.5f, c.y + 4.5f), fg, 1.3f);
                }
                return clk;
            };
            if (winCtrlBtn("##win_min", bxStart, 0) && m_winControls.minimize) m_winControls.minimize();
            if (winCtrlBtn("##win_max", bxStart + 42.0f, 1) && m_winControls.toggleMaximize) m_winControls.toggleMaximize();
            if (winCtrlBtn("##win_close", bxStart + 84.0f, 2) && m_winControls.close) m_winControls.close();
        }
        if (m_winControls.setDrag) {
            m_winControls.setDrag(mbH, mbCurX + 8.0f, rightUsed + 8.0f, centerX0, centerX1);
        }
        ImGui::EndMenuBar();
    } else if (m_winControls.setDrag) {
        m_winControls.setDrag(12.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    const bool showVsCodeShell = !(m_options.manifest.loaded && !m_options.manifest.showSidebar);
    const float menuBarH = actualMenuBarH;
    const float statusBarH = showVsCodeShell ? 24.0f : 0.0f;
    const float activityW = showVsCodeShell ? 46.0f : 0.0f;
    const float sidebarW = (showVsCodeShell && m_sidebarOpen) ? 248.0f : 0.0f;
    const float bodyY = viewport->WorkPos.y + menuBarH;
    const float bodyH = std::max(0.0f, viewport->WorkSize.y - menuBarH - statusBarH);

    if (showVsCodeShell) {
        DrawActivityBar(bodyY, bodyH);
        if (m_sidebarOpen) {
            DrawSidebar(viewport->WorkPos.x + activityW, bodyY, sidebarW, bodyH);
        }
        DrawStatusBar(viewport->WorkPos.y + viewport->WorkSize.y - statusBarH, viewport->WorkSize.x, statusBarH);
    }

    ImGui::SetCursorScreenPos(ImVec2(viewport->WorkPos.x + activityW + sidebarW, bodyY));
    const ImGuiID dockId = ImGui::GetID("AUI_MainDockspace");
    const bool standaloneAppOnly = m_options.manifest.loaded && !m_options.manifest.showChat && !m_options.manifest.showWorkbench;
    const ImGuiDockNodeFlags dockFlags = standaloneAppOnly
        ? ImGuiDockNodeFlags_AutoHideTabBar
        : ImGuiDockNodeFlags_None;
    ImGui::DockSpace(dockId, ImVec2(std::max(0.0f, viewport->WorkSize.x - activityW - sidebarW), bodyH), dockFlags);

    if (m_firstLayout) {
        std::error_code ec;
        const bool hasSavedLayout = std::filesystem::is_regular_file(m_options.workspace / "layout.ini", ec);
        if (hasSavedLayout) {
            m_firstLayout = false;
        } else if (standaloneAppOnly) {
            const auto winIds = m_mods.PanelWindowIds();
            if (!winIds.empty()) {
                m_firstLayout = false;
                ImGui::DockBuilderRemoveNode(dockId);
                ImGui::DockBuilderAddNode(dockId, static_cast<ImGuiDockNodeFlags>(ImGuiDockNodeFlags_DockSpace) | ImGuiDockNodeFlags_AutoHideTabBar);
                ImGui::DockBuilderSetNodeSize(dockId, viewport->WorkSize);
                for (const std::string& winId : winIds) {
                    ImGui::DockBuilderDockWindow(winId.c_str(), dockId);
                }
                ImGui::DockBuilderFinish(dockId);
            }
        } else {
            m_firstLayout = false;
            ImGui::DockBuilderRemoveNode(dockId);
            ImGui::DockBuilderAddNode(dockId, ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(dockId, ImVec2(std::max(100.0f, viewport->WorkSize.x - activityW - sidebarW), std::max(100.0f, bodyH)));

            ImGuiID leftId = 0;
            ImGuiID rightId = 0;
            ImGuiID bottomRightId = 0;
            ImGui::DockBuilderSplitNode(dockId, ImGuiDir_Right, 0.34f, &rightId, &leftId);
            ImGui::DockBuilderSplitNode(rightId, ImGuiDir_Down, 0.45f, &bottomRightId, &rightId);

            if (m_options.manifest.showChat) ImGui::DockBuilderDockWindow("Chat", leftId);
            ImGui::DockBuilderDockWindow("Operation Registry", rightId);
            ImGui::DockBuilderDockWindow("Mods (Python)", bottomRightId);
            ImGui::DockBuilderDockWindow("Services", bottomRightId);
            ImGui::DockBuilderFinish(dockId);
        }
    }

    ImGui::End();
}

void App::DrawActivityBar(float topY, float height) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float w = 46.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0(vp->WorkPos.x, topY);
    const ImVec2 p1(p0.x + w, topY + height);
    dl->AddRectFilled(p0, p1, IM_COL32(20, 21, 24, 255));
    dl->AddLine(ImVec2(p1.x, p0.y), ImVec2(p1.x, p1.y), IM_COL32(43, 45, 50, 255), 1.0f);

    const ImU32 accentU32 = ImGui::ColorConvertFloat4ToU32(
        ImVec4(m_theme.accent[0], m_theme.accent[1], m_theme.accent[2], 1.0f));
    const ImU32 dimU32 = IM_COL32(142, 148, 160, 255);
    const ImU32 activeU32 = IM_COL32(236, 240, 248, 255);

    auto iconButton = [&](const char* id, const char* tooltip, float y, bool isActive, int kind) -> bool {
        ImGui::SetCursorScreenPos(ImVec2(p0.x, y));
        ImGui::InvisibleButton(id, ImVec2(w, 42.0f));
        const bool hovered = ImGui::IsItemHovered();
        const bool clicked = ImGui::IsItemClicked();
        if (hovered && !isActive) {
            dl->AddRectFilled(ImVec2(p0.x, y), ImVec2(p1.x, y + 42.0f), IM_COL32(255, 255, 255, 14));
        }
        if (isActive) {
            dl->AddRectFilled(ImVec2(p0.x, y + 6.0f), ImVec2(p0.x + 2.5f, y + 36.0f), accentU32);
        }
        const ImU32 col = (isActive || hovered) ? activeU32 : dimU32;
        const ImVec2 c(p0.x + w * 0.5f, y + 21.0f);
        if (kind == 0) {
            // Chats bubble
            dl->AddRect(ImVec2(c.x - 9, c.y - 7), ImVec2(c.x + 9, c.y + 5), col, 3.0f, 0, 1.6f);
            dl->AddLine(ImVec2(c.x - 4, c.y + 5), ImVec2(c.x - 7, c.y + 9), col, 1.6f);
            dl->AddLine(ImVec2(c.x - 7, c.y + 9), ImVec2(c.x - 1, c.y + 5), col, 1.6f);
        } else if (kind == 1) {
            // Mods blocks
            dl->AddRect(ImVec2(c.x - 8, c.y - 8), ImVec2(c.x - 1, c.y - 1), col, 1.5f, 0, 1.5f);
            dl->AddRect(ImVec2(c.x + 1, c.y - 8), ImVec2(c.x + 8, c.y - 1), col, 1.5f, 0, 1.5f);
            dl->AddRect(ImVec2(c.x - 8, c.y + 1), ImVec2(c.x - 1, c.y + 8), col, 1.5f, 0, 1.5f);
            dl->AddRectFilled(ImVec2(c.x + 1, c.y + 1), ImVec2(c.x + 8, c.y + 8), col, 1.5f);
        } else if (kind == 2) {
            // Services stack
            dl->AddRect(ImVec2(c.x - 9, c.y - 8), ImVec2(c.x + 9, c.y - 2), col, 2.0f, 0, 1.5f);
            dl->AddRect(ImVec2(c.x - 9, c.y + 2), ImVec2(c.x + 9, c.y + 8), col, 2.0f, 0, 1.5f);
            dl->AddCircleFilled(ImVec2(c.x + 5, c.y - 5), 1.5f, col);
            dl->AddCircleFilled(ImVec2(c.x + 5, c.y + 5), 1.5f, col);
        } else if (kind == 3) {
            // Registry lines
            dl->AddLine(ImVec2(c.x - 8, c.y - 6), ImVec2(c.x + 8, c.y - 6), col, 1.7f);
            dl->AddLine(ImVec2(c.x - 8, c.y), ImVec2(c.x + 8, c.y), col, 1.7f);
            dl->AddLine(ImVec2(c.x - 8, c.y + 6), ImVec2(c.x + 4, c.y + 6), col, 1.7f);
        } else if (kind == 4) {
            // Marketplace bag
            dl->AddRect(ImVec2(c.x - 8, c.y - 4), ImVec2(c.x + 8, c.y + 9), col, 2.0f, 0, 1.5f);
            dl->AddBezierCubic(ImVec2(c.x - 4, c.y - 4), ImVec2(c.x - 4, c.y - 10), ImVec2(c.x + 4, c.y - 10), ImVec2(c.x + 4, c.y - 4), col, 1.5f);
        } else if (kind == 5) {
            // Terminal >_
            dl->AddLine(ImVec2(c.x - 7, c.y - 5), ImVec2(c.x - 1, c.y), col, 1.7f);
            dl->AddLine(ImVec2(c.x - 1, c.y), ImVec2(c.x - 7, c.y + 5), col, 1.7f);
            dl->AddLine(ImVec2(c.x + 1, c.y + 5), ImVec2(c.x + 7, c.y + 5), col, 1.7f);
        } else if (kind == 6) {
            // Settings gear
            dl->AddCircle(c, 4.5f, col, 16, 1.7f);
            dl->AddCircle(c, 8.2f, col, 8, 1.4f);
        }
        if (hovered) ImGui::SetTooltip("%s", tooltip);
        return clicked;
    };

    float y = topY + 6.0f;
    auto tabClick = [&](int tab) {
        if (m_sidebarOpen && m_sidebarTab == tab) m_sidebarOpen = false;
        else { m_sidebarTab = tab; m_sidebarOpen = true; }
        SaveState();
    };
    if (iconButton("##act_chats", "Chats (Ctrl+B)", y, m_sidebarOpen && m_sidebarTab == 0, 0)) tabClick(0);
    y += 44.0f;
    if (iconButton("##act_mods", "Mods (Python)", y, m_sidebarOpen && m_sidebarTab == 1, 1)) tabClick(1);
    y += 44.0f;
    if (iconButton("##act_services", "Services", y, m_sidebarOpen && m_sidebarTab == 2, 2)) tabClick(2);
    y += 44.0f;
    if (iconButton("##act_registry", "Operation Registry", y, m_sidebarOpen && m_sidebarTab == 3, 3)) tabClick(3);
    y += 44.0f;
    if (iconButton("##act_market", "Marketplace", y, m_showMarketplace, 4)) m_showMarketplace = !m_showMarketplace;

    const float botY = topY + height - 92.0f;
    if (iconButton("##act_term", "Terminal (Ctrl+`)", botY, m_showTerminal, 5)) {
        m_showTerminal = !m_showTerminal;
        if (m_showTerminal && (!m_terminal || !m_terminal->IsRunning())) StartTerminalShell();
        SaveState();
    }
    if (iconButton("##act_settings", "Settings (Ctrl+,)", botY + 44.0f, m_showSettings, 6)) {
        m_showSettings = !m_showSettings;
    }
}

void App::DrawSidebar(float x, float y, float width, float height) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + width, y + height), IM_COL32(24, 25, 29, 255));
    dl->AddLine(ImVec2(x + width, y), ImVec2(x + width, y + height), IM_COL32(43, 45, 50, 255), 1.0f);

    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    ImGui::BeginChild("##AUI_Sidebar", ImVec2(width - 1.0f, height), false);
    const UiFonts& fonts = GetFonts();
    static constexpr const char* kHeaders[] = {"CHATS", "MODS", "SERVICES", "REGISTRY"};
    if (fonts.bold) ImGui::PushFont(fonts.bold);
    ImGui::TextColored(ImVec4(0.62f, 0.65f, 0.72f, 1.0f), "%s", kHeaders[std::clamp(m_sidebarTab, 0, 3)]);
    if (fonts.bold) ImGui::PopFont();
    ImGui::SameLine(width - 34.0f);
    if (ImGui::SmallButton("×##sb_close")) {
        m_sidebarOpen = false;
        SaveState();
    }
    ImGui::Separator();

    if (m_sidebarTab == 0) {
        if (ImGui::Button("+ New Chat", ImVec2(-1.0f, 0.0f))) NewChat();
        ImGui::Spacing();
        const Json chats = ListChats();
        std::string sbDeleteId;
        for (const Json& c : chats) {
            const std::string cid = c.value("id", "");
            const std::string title = c.value("title", cid);
            if (ImGui::Selectable((title + "##sb_" + cid).c_str(), cid == m_activeChatId)) {
                LoadChat(cid);
            }
            if (ImGui::BeginPopupContextItem(("##sb_ctx_" + cid).c_str())) {
                if (ImGui::MenuItem("Delete chat & media")) {
                    sbDeleteId = cid;
                }
                ImGui::EndPopup();
            }
        }
        if (!sbDeleteId.empty()) {
            std::string err;
            if (!DeleteChat(sbDeleteId, err)) m_messages.push_back({"error", err});
        }
    } else if (m_sidebarTab == 1) {
        if (ImGui::Button("Reload All", ImVec2(-1.0f, 0.0f))) m_mods.ReloadAll();
        ImGui::Spacing();
        const auto toggles = m_mods.PanelToggles();
        if (!toggles.empty()) {
            ImGui::TextDisabled("Panels");
            for (const auto& [title, openFlag] : toggles) {
                if (ImGui::Checkbox(title.c_str(), openFlag)) {
                    m_mods.SetPanelStates({{title, *openFlag}});
                    SaveState();
                }
            }
            ImGui::Separator();
        }
        const Json mods = m_mods.DescribeMods();
        for (const Json& mod : mods) {
            const std::string name = mod.value("name", "");
            const std::string state = mod.value("state", "");
            const std::string err = mod.value("error", "");
            const ImVec4 dotCol = err.empty()
                ? ImVec4(0.30f, 0.85f, 0.55f, 1.0f)
                : ImVec4(0.95f, 0.38f, 0.38f, 1.0f);
            ImGui::TextColored(dotCol, "●");
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::TextUnformatted(name.c_str());
            if (!err.empty()) {
                ImGui::PushID(name.c_str());
                ImGui::TextColored(ImVec4(0.95f, 0.38f, 0.38f, 1.0f), "%s", err.c_str());
                if (ImGui::SmallButton("Ask Agent to Fix")) {
                    m_input = "Fix the error in mod `" + name + "` (`workspace/mods/" + name + ".py`):\n```\n" + err + "\n```";
                    SubmitPrompt();
                }
                ImGui::PopID();
            }
            (void)state;
        }
    } else if (m_sidebarTab == 2) {
        for (const ManagedService& svc : m_services.All()) {
            ImGui::PushID(svc.spec.name.c_str());
            const bool running = (svc.state == "running" || svc.state == "scheduled");
            const ImVec4 dotCol = running
                ? ImVec4(0.30f, 0.85f, 0.55f, 1.0f)
                : (svc.state == "error" ? ImVec4(0.95f, 0.38f, 0.38f, 1.0f) : ImVec4(0.55f, 0.58f, 0.64f, 1.0f));
            ImGui::TextColored(dotCol, "●");
            ImGui::SameLine(0.0f, 6.0f);
            ImGui::TextUnformatted(svc.spec.name.c_str());
            std::string serr;
            if (running) {
                if (ImGui::SmallButton("Stop")) m_services.StopService(svc.spec.name, serr);
            } else {
                if (ImGui::SmallButton("Start")) m_services.StartService(svc.spec.name, serr);
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Logs")) {
                m_selectedServiceLogs = svc.spec.name;
                m_showServices = true;
            }
            ImGui::Separator();
            ImGui::PopID();
        }
    } else if (m_sidebarTab == 3) {
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##sb_reg_filter", "Filter ops...", &m_sidebarRegFilter);
        ImGui::Spacing();
        const Json ops = m_registry.DescribeAll();
        for (const Json& op : ops) {
            const std::string name = op.value("name", "");
            if (!m_sidebarRegFilter.empty() && name.find(m_sidebarRegFilter) == std::string::npos) continue;
            ImGui::TextUnformatted(name.c_str());
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", op.value("description", "").c_str());
            }
        }
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void App::DrawStatusBar(float y, float width, float height) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float x = vp->WorkPos.x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + width, y + height), IM_COL32(20, 21, 24, 255));
    dl->AddLine(ImVec2(x, y), ImVec2(x + width, y), IM_COL32(43, 45, 50, 255), 1.0f);

    const std::string wsName = m_options.workspace.filename().string();
    const std::string agentState = m_agent ? m_agent->StatusText() : (m_options.manifest.enableAgent ? "disconnected" : "agent off");
    const bool connected = (agentState.find("ready") != std::string::npos || agentState.find("connected") != std::string::npos || agentState.find("busy") != std::string::npos);
    const ImVec4 dotCol = connected
        ? ImVec4(0.30f, 0.85f, 0.55f, 1.0f)
        : ImVec4(0.58f, 0.62f, 0.70f, 1.0f);

    ImGui::SetCursorScreenPos(ImVec2(x + 10.0f, y + 3.0f));
    ImGui::TextColored(dotCol, "●");
    ImGui::SameLine(0.0f, 6.0f);
    ImGui::TextColored(ImVec4(0.78f, 0.81f, 0.87f, 1.0f), "%s · %s", m_activeProvider.c_str(), wsName.empty() ? "workspace" : wsName.c_str());
    if (m_agent && !m_agent->CurrentModel().empty()) {
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::TextDisabled("%s", m_agent->CurrentModel().c_str());
    }

    const std::string rightText =
        std::to_string(m_mods.DescribeMods().size()) + " mods · " +
        std::to_string(m_services.All().size()) + " services · v" AUI_VERSION;
    const float rightW = ImGui::CalcTextSize(rightText.c_str()).x;
    ImGui::SetCursorScreenPos(ImVec2(x + width - rightW - 14.0f, y + 3.0f));
    ImGui::TextDisabled("%s", rightText.c_str());
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
}

void App::DrawChatPanel(const char* gpuBackend) {
    ImGui::Begin("Chat");

    // Multi-tab chat switcher bar (+ new chat tab, quick switch between saved chats)
    if (ImGui::BeginTabBar("ChatTabs", ImGuiTabBarFlags_AutoSelectNewTabs | ImGuiTabBarFlags_FittingPolicyScroll)) {
        const Json chats = ListChats();
        bool activeListed = false;
        std::string deleteAfterLoop;
        for (const Json& c : chats) {
            const std::string cid = c.value("id", "");
            const std::string title = c.value("title", cid);
            if (cid == m_activeChatId) activeListed = true;
            const std::string tabLabel = (title.size() > 20 ? TruncateUtf8(title, 20) + "..." : title) + "##tab_" + cid;
            bool keepOpen = true;
            if (ImGui::BeginTabItem(tabLabel.c_str(), &keepOpen)) {
                if (keepOpen && cid != m_activeChatId) LoadChat(cid);
                ImGui::EndTabItem();
            }
            if (!keepOpen) deleteAfterLoop = cid;
        }
        if (!activeListed) {
            const std::string curLabel = (m_activeChatTitle.empty() ? "New chat" : TruncateUtf8(m_activeChatTitle, 20)) + "##tab_" + m_activeChatId;
            bool keepOpen = true;
            if (ImGui::BeginTabItem(curLabel.c_str(), &keepOpen)) ImGui::EndTabItem();
            if (!keepOpen) deleteAfterLoop = m_activeChatId;
        }
        if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip)) {
            NewChat();
        }
        ImGui::EndTabBar();
        if (!deleteAfterLoop.empty()) {
            std::string err;
            DeleteChat(deleteAfterLoop, err);
        }
    }

    const float chipsHeight = m_pendingMedia.empty() ? 0.0f : (ImGui::GetFrameHeightWithSpacing() + 4.0f);
    const float footerHeight = 86.0f + chipsHeight;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 10.0f));
    ImGui::BeginChild("ChatScroll", ImVec2(0.0f, -footerHeight), false);
    ImGui::PopStyleVar();
    ImDrawList* chatDl = ImGui::GetWindowDrawList();
    for (size_t idx = 0; idx < m_messages.size(); ++idx) {
        const ChatMessage& msg = m_messages[idx];
        ImGui::PushID(static_cast<int>(idx));

        if (msg.role == "tool" || msg.role == "thought") {
            const bool isTool = msg.role == "tool";
            std::string preview = msg.text;
            if (const size_t nl = preview.find('\n'); nl != std::string::npos) preview.resize(nl);
            if (preview.size() > 76) preview = TruncateUtf8(preview, 76) + "...";
            const std::string label = (isTool ? "Tool  " : "Thinking  ") + preview;

            chatDl->ChannelsSplit(2);
            chatDl->ChannelsSetCurrent(1);
            const ImVec2 rowMin = ImGui::GetCursorScreenPos();
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 6.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, isTool ? ImVec4(0.92f, 0.78f, 0.42f, 0.90f) : ImVec4(0.58f, 0.60f, 0.65f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.18f, 0.19f, 0.22f, 0.0f));
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.04f));
            ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(1.0f, 1.0f, 1.0f, 0.06f));
            if (ImGui::TreeNodeEx("##compact", ImGuiTreeNodeFlags_SpanAvailWidth, "%s", label.c_str())) {
                ImGui::PopStyleColor(4);
                const UiFonts& fonts = GetFonts();
                if (isTool && fonts.mono) ImGui::PushFont(fonts.mono);
                ImGui::TextWrapped("%s", msg.text.c_str());
                if (isTool && fonts.mono) ImGui::PopFont();
                ImGui::TreePop();
            } else {
                ImGui::PopStyleColor(4);
            }
            const float rowMaxY = ImGui::GetCursorScreenPos().y;
            const float availW = ImGui::GetContentRegionAvail().x;
            chatDl->ChannelsSetCurrent(0);
            const ImU32 pillBg = isTool ? IM_COL32(36, 33, 24, 155) : IM_COL32(28, 30, 35, 135);
            chatDl->AddRectFilled(ImVec2(rowMin.x + 2.0f, rowMin.y - 1.0f), ImVec2(rowMin.x + availW - 2.0f, rowMaxY - 1.0f), pillBg, 5.0f);
            chatDl->ChannelsMerge();
            ImGui::Dummy(ImVec2(0.0f, 2.0f));
            ImGui::PopID();
            continue;
        }

        const bool isUser = msg.role == "user";
        const bool isAssistant = msg.role == "assistant";
        const bool isError = msg.role == "error";
        const ImU32 accentCol = IM_COL32(
            static_cast<int>(m_theme.accent[0] * 255.0f),
            static_cast<int>(m_theme.accent[1] * 255.0f),
            static_cast<int>(m_theme.accent[2] * 255.0f),
            235);
        const ImU32 stripeCol = isUser ? accentCol
                              : isAssistant ? IM_COL32(68, 204, 138, 225)
                              : isError ? IM_COL32(242, 96, 96, 235)
                              : IM_COL32(110, 116, 128, 160);
        const ImU32 cardBg = isUser ? IM_COL32(29, 36, 48, 210)
                           : isAssistant ? IM_COL32(24, 26, 31, 210)
                           : isError ? IM_COL32(46, 24, 26, 215)
                           : IM_COL32(22, 23, 27, 165);

        chatDl->ChannelsSplit(2);
        chatDl->ChannelsSetCurrent(1);
        const ImVec2 cardMin = ImGui::GetCursorScreenPos();
        const float cardW = ImGui::GetContentRegionAvail().x;
        ImGui::Dummy(ImVec2(0.0f, 6.0f));
        ImGui::Indent(14.0f);
        ImGui::PushTextWrapPos(cardMin.x + cardW - 14.0f);

        const UiFonts& fonts = GetFonts();
        if (fonts.bold) ImGui::PushFont(fonts.bold);
        if (isUser) {
            ImGui::TextColored(ImVec4(m_theme.accent[0], m_theme.accent[1], m_theme.accent[2], 1.0f), "You");
        } else if (isAssistant) {
            ImGui::TextColored(ImVec4(0.42f, 0.85f, 0.62f, 1.0f), "Agent");
            ImGui::SameLine(std::max(0.0f, cardW - 122.0f));
            if (fonts.regular) ImGui::PushFont(fonts.regular);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(1.0f, 1.0f, 1.0f, 0.06f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.14f));
            if (ImGui::SmallButton("Copy")) {
                ImGui::SetClipboardText(msg.text.c_str());
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Select")) {
                ImGui::OpenPopup("##select_msg_popup");
            }
            ImGui::PopStyleColor(2);
            ImGui::PopStyleVar();
            if (ImGui::BeginPopup("##select_msg_popup")) {
                ImGui::TextDisabled("Select any snippet and press Ctrl+C:");
                std::string selBuf = msg.text;
                if (fonts.mono) ImGui::PushFont(fonts.mono);
                ImGui::InputTextMultiline(
                    "##sel_area",
                    const_cast<char*>(selBuf.c_str()),
                    selBuf.size() + 1,
                    ImVec2(560.0f, 300.0f),
                    ImGuiInputTextFlags_ReadOnly);
                if (fonts.mono) ImGui::PopFont();
                ImGui::EndPopup();
            }
            if (fonts.regular) ImGui::PopFont();
        } else if (isError) {
            ImGui::TextColored(ImVec4(0.95f, 0.38f, 0.38f, 1.0f), "Error");
        } else {
            ImGui::TextDisabled("Kernel");
        }
        if (fonts.bold) ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        if (isAssistant || isUser) {
            DrawMarkdown(msg.text, m_theme.accent);
        } else {
            ImGui::TextWrapped("%s", msg.text.c_str());
        }
        for (const std::string& texKey : msg.imageKeys) {
            std::error_code tec;
            int tw = 0, th = 0;
            const uintptr_t tex = std::filesystem::is_regular_file(texKey, tec)
                ? LoadGpuTexture(texKey, tw, th)
                : LoadGpuTextureFromMemory(texKey, {}, tw, th);
            if (tex != 0 && tw > 0 && th > 0) {
                const float maxW = 260.0f;
                const float scale = tw > maxW ? (maxW / static_cast<float>(tw)) : 1.0f;
                ImGui::Image(static_cast<ImTextureID>(tex), ImVec2(static_cast<float>(tw) * scale, static_cast<float>(th) * scale));
            }
        }
        ImGui::PopTextWrapPos();
        ImGui::Unindent(14.0f);
        ImGui::Dummy(ImVec2(0.0f, 8.0f));
        const float cardMaxY = ImGui::GetCursorScreenPos().y;

        chatDl->ChannelsSetCurrent(0);
        const ImVec2 cMin(cardMin.x + 2.0f, cardMin.y);
        const ImVec2 cMax(cardMin.x + cardW - 2.0f, cardMaxY - 2.0f);
        if (isUser) {
            // Claude Code in VS Code: subtle rounded dark card with crisp border, no loud side stripe.
            chatDl->AddRectFilled(cMin, cMax, IM_COL32(36, 38, 44, 240), 8.0f);
            chatDl->AddRect(cMin, cMax, IM_COL32(255, 255, 255, 22), 8.0f, 0, 1.0f);
        } else if (isAssistant) {
            // Borderless airy prose directly on the canvas with a faint bottom separator.
            chatDl->AddLine(ImVec2(cMin.x + 4.0f, cMax.y + 3.0f), ImVec2(cMax.x - 4.0f, cMax.y + 3.0f), IM_COL32(255, 255, 255, 10), 1.0f);
        } else if (isError) {
            chatDl->AddRectFilled(cMin, cMax, IM_COL32(52, 22, 24, 185), 6.0f);
            chatDl->AddRect(cMin, cMax, IM_COL32(239, 68, 68, 90), 6.0f, 0, 1.0f);
        } else {
            chatDl->AddRectFilled(cMin, cMax, IM_COL32(28, 30, 35, 130), 6.0f);
            chatDl->AddRect(cMin, cMax, IM_COL32(255, 255, 255, 12), 6.0f, 0, 1.0f);
        }
        (void)cardBg;
        (void)stripeCol;
        chatDl->ChannelsMerge();
        ImGui::Dummy(ImVec2(0.0f, isAssistant ? 10.0f : 7.0f));
        ImGui::PopID();
    }

    for (PermissionPrompt& perm : m_permissions) {
        if (perm.resolved) continue;
        ImGui::PushID(perm.requestId.c_str());
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.30f, 1.0f), "Permission requested:");
        ImGui::TextWrapped("%s", perm.title.c_str());
        if (ImGui::Button("Allow")) {
            if (m_agent) m_agent->AnswerPermission(perm.requestId, true);
            perm.resolved = true;
            m_messages.push_back({"system", "Allowed: " + perm.title});
        }
        ImGui::SameLine();
        if (ImGui::Button("Deny")) {
            if (m_agent) m_agent->AnswerPermission(perm.requestId, false);
            perm.resolved = true;
            m_messages.push_back({"system", "Denied: " + perm.title});
        }
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::PopID();
    }

    const bool turnActive = (m_agent && m_agent->IsTurnActive());
    if (turnActive) {
        const float t = static_cast<float>(ImGui::GetTime());
        const float elapsed = m_turnStartTime.time_since_epoch().count() > 0
            ? std::chrono::duration<float>(std::chrono::steady_clock::now() - m_turnStartTime).count()
            : 0.0f;
        const ImVec2 pMin = ImGui::GetCursorScreenPos();
        const float cardW = ImGui::GetContentRegionAvail().x;
        const float cardH = 34.0f;
        const ImVec2 cMin(pMin.x + 2.0f, pMin.y + 2.0f);
        const ImVec2 cMax(pMin.x + std::min(cardW - 2.0f, 260.0f), pMin.y + 2.0f + cardH);
        chatDl->AddRectFilled(cMin, cMax, IM_COL32(24, 30, 40, 220), 8.0f);
        chatDl->AddRect(cMin, cMax, IM_COL32(255, 255, 255, 18), 8.0f, 0, 1.0f);

        const int ar = static_cast<int>(m_theme.accent[0] * 255.0f);
        const int ag = static_cast<int>(m_theme.accent[1] * 255.0f);
        const int ab = static_cast<int>(m_theme.accent[2] * 255.0f);
        chatDl->AddRectFilled(cMin, ImVec2(cMin.x + 3.0f, cMax.y), IM_COL32(ar, ag, ab, 230), 8.0f, ImDrawFlags_RoundCornersLeft);

        const float dotY = cMin.y + cardH * 0.5f;
        for (int i = 0; i < 3; ++i) {
            const float phase = t * 6.0f - static_cast<float>(i) * 0.75f;
            const float pulse = 0.5f + 0.5f * std::sin(phase);
            const float radius = 2.8f + pulse * 1.4f;
            const int alpha = static_cast<int>(90.0f + pulse * 165.0f);
            chatDl->AddCircleFilled(ImVec2(cMin.x + 18.0f + static_cast<float>(i) * 11.0f, dotY - pulse * 2.0f),
                                    radius, IM_COL32(ar, ag, ab, alpha));
        }

        const char* stateLabel = m_streamingAssistant ? "Responding" : m_streamingThought ? "Thinking" : "Working";
        char buf[64] = {};
        std::snprintf(buf, sizeof(buf), "%s...  %.1fs", stateLabel, elapsed);
        chatDl->AddText(ImVec2(cMin.x + 54.0f, dotY - ImGui::GetTextLineHeight() * 0.5f),
                        IM_COL32(205, 214, 228, 230), buf);
        ImGui::Dummy(ImVec2(0.0f, cardH + 10.0f));
    }

    if (m_scrollToBottom) {
        ImGui::SetScrollHereY(1.0f);
        m_scrollToBottom = false;
    }
    ImGui::EndChild();

    if (!m_pendingMedia.empty()) {
        for (size_t i = 0; i < m_pendingMedia.size(); ++i) {
            if (i > 0) ImGui::SameLine();
            ImGui::PushID(static_cast<int>(i));
            const size_t kb = (m_pendingMedia[i].byteSize + 1023) / 1024;
            const std::string name = m_pendingMedia[i].label.empty() ? m_pendingMedia[i].kind : m_pendingMedia[i].label;
            const std::string chip = "[" + name + " · " + std::to_string(kb) + " KB] x";
            if (ImGui::SmallButton(chip.c_str())) {
                m_pendingMedia.erase(m_pendingMedia.begin() + static_cast<std::ptrdiff_t>(i));
                ImGui::PopID();
                break;
            }
            ImGui::PopID();
        }
    }

    auto tryPasteMedia = [&]() {
        const std::vector<ClipboardMedia> items = ReadClipboardMedia();
        if (items.empty()) return false;
        for (const ClipboardMedia& item : items) {
            MediaAttachment att;
            att.kind = item.kind;
            att.mimeType = item.mimeType;
            att.path = item.path;
            att.label = item.path.empty() ? item.kind : std::filesystem::path(item.path).filename().string();
            att.byteSize = item.bytes.size();
            if ((item.kind == "image" || item.kind == "audio") && !item.bytes.empty()) {
                att.base64Data = Base64Encode(item.bytes);
            }
            if (item.kind == "image" && !item.bytes.empty()) {
                std::error_code ec;
                const std::filesystem::path mediaDir = m_options.workspace / "chats" / "media" / m_activeChatId;
                std::filesystem::create_directories(mediaDir, ec);
                const std::string ext = item.mimeType == "image/jpeg" ? ".jpg" : item.mimeType == "image/bmp" ? ".bmp" : ".png";
                const std::filesystem::path file = mediaDir / ("img-" + std::to_string(std::time(nullptr)) + "-" + std::to_string(m_pendingMedia.size()) + ext);
                std::ofstream out(file, std::ios::binary | std::ios::trunc);
                if (out) {
                    out.write(reinterpret_cast<const char*>(item.bytes.data()), static_cast<std::streamsize>(item.bytes.size()));
                    att.path = file.string();
                }
            }
            m_pendingMedia.push_back(std::move(att));
        }
        return true;
    };

    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false)) {
        tryPasteMedia();
    }

    // Unified Claude Code-style rounded composer card
    ImGui::Spacing();
    const bool active = m_agent && m_agent->IsTurnActive();
    const std::string modeLabel = m_agent
        ? (m_agent->BypassPermissions() ? "bypass" : (m_agent->CurrentMode().empty() ? "default" : m_agent->CurrentMode()))
        : "none";
    const ImVec2 compPos = ImGui::GetCursorScreenPos();
    const float compW = ImGui::GetContentRegionAvail().x;
    const float compH = 78.0f;
    ImDrawList* compDl = ImGui::GetWindowDrawList();
    compDl->AddRectFilled(compPos, ImVec2(compPos.x + compW, compPos.y + compH), IM_COL32(20, 21, 25, 255), 10.0f);
    compDl->AddRect(compPos, ImVec2(compPos.x + compW, compPos.y + compH), IM_COL32(52, 55, 64, 255), 10.0f, 0, 1.0f);

    ImGui::SetCursorScreenPos(ImVec2(compPos.x + 10.0f, compPos.y + 8.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 5.0f));
    ImGui::SetNextItemWidth(std::max(120.0f, compW - 20.0f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    const bool submitted = ImGui::InputTextWithHint(
        "##chat_input",
        "Ask anything, paste media (Ctrl+V), or type /ops...",
        &m_input,
        ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::PopStyleColor();
    RecordCoreWidget("Chat", "input", "chat_input");

    const float btnH = ImGui::GetTextLineHeight() + 8.0f;
    const float rowY = compPos.y + compH - btnH - 9.0f;
    const float sendW = 68.0f;
    const float stopW = 60.0f;
    const float rightBtnsW = active ? (stopW + 6.0f + sendW) : sendW;
    const float leftMaxX = compPos.x + compW - rightBtnsW - 18.0f;

    ImGui::SetCursorScreenPos(ImVec2(compPos.x + 10.0f, rowY));
    ImGui::PushClipRect(ImVec2(compPos.x + 8.0f, rowY - 2.0f), ImVec2(std::max(compPos.x + 12.0f, leftMaxX), rowY + btnH + 2.0f), true);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7.0f, 4.0f));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(1.0f, 1.0f, 1.0f, 0.06f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.13f));
    if (ImGui::Button("Media", ImVec2(0.0f, btnH))) {
        if (!tryPasteMedia()) {
            m_messages.push_back({"system", "No image, audio, video, or file found in clipboard."});
            m_scrollToBottom = true;
        }
    }
    ImGui::PopStyleColor(2);
    RecordCoreWidget("Chat", "button", "Media");
    ImGui::SameLine(0.0f, 6.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(1.0f, 1.0f, 1.0f, 0.06f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.13f));
    if (ImGui::Button((m_activeProvider + " ▾##chat_provider_btn").c_str(), ImVec2(0.0f, btnH))) {
        ImGui::OpenPopup("##chat_provider_popup");
    }
    if (ImGui::BeginPopup("##chat_provider_popup")) {
        auto pick = [&](const char* label, const char* id) {
            if (ImGui::MenuItem(label, nullptr, m_activeProvider == id)) {
                m_activeProvider = id;
                m_savedMode.clear();
                SaveState();
                ConnectActiveProvider();
            }
        };
        pick("Antigravity (ACP)", "antigravity");
        pick("Kimi (ACP)", "kimi");
        pick("OpenCode (ACP)", "opencode");
        pick("Gemini (ACP)", "gemini");
        if (!m_customProviders.empty()) {
            ImGui::Separator();
            for (const ProviderConfig& custom : m_customProviders) {
                pick(custom.name.c_str(), custom.id.c_str());
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Detect CLIs")) {
            const Json res = m_registry.Call(*this, "providers.detect", Json::object());
            m_messages.push_back({"system", "Detected CLIs:\n" + res.dump(2)});
            m_scrollToBottom = true;
        }
        ImGui::EndPopup();
    }

    ImGui::SameLine(0.0f, 6.0f);
    std::string curModelLabel = (m_agent && !m_agent->CurrentModel().empty()) ? m_agent->CurrentModel() : "model";
    if (curModelLabel.size() > 22) curModelLabel = TruncateUtf8(curModelLabel, 20) + "…";
    if (ImGui::Button((curModelLabel + " ▾##chat_model_btn").c_str(), ImVec2(0.0f, btnH))) {
        ImGui::OpenPopup("##chat_model_popup");
    }
    if (ImGui::BeginPopup("##chat_model_popup")) {
        if (m_agent && !m_agent->AvailableModels().empty()) {
            for (const auto& model : m_agent->AvailableModels()) {
                const bool selected = m_agent->CurrentModel() == model.id;
                if (ImGui::MenuItem(model.name.c_str(), nullptr, selected)) {
                    m_savedModel = model.id;
                    m_agent->SetModel(model.id);
                    SaveState();
                }
            }
        } else {
            ImGui::TextDisabled("No models reported");
        }
        ImGui::EndPopup();
    }

    ImGui::SameLine(0.0f, 6.0f);
    if (ImGui::Button(("mode:" + modeLabel + " ▾##chat_mode_btn").c_str(), ImVec2(0.0f, btnH))) {
        ImGui::OpenPopup("##chat_mode_popup");
    }
    if (ImGui::BeginPopup("##chat_mode_popup")) {
        const bool isBypass = m_agent && m_agent->BypassPermissions();
        if (m_agent) {
            for (const auto& mode : m_agent->AvailableModes()) {
                const bool selected = !isBypass && m_agent->CurrentMode() == mode.id;
                if (ImGui::MenuItem(mode.name.c_str(), nullptr, selected)) {
                    m_savedMode = mode.id;
                    m_savedBypass = false;
                    m_agent->SetMode(mode.id);
                    SaveState();
                }
                if (!mode.description.empty() && ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", mode.description.c_str());
                }
            }
            if (!m_agent->AvailableModes().empty()) ImGui::Separator();
            if (ImGui::MenuItem("Bypass permissions (auto-allow)", nullptr, isBypass)) {
                m_savedBypass = !isBypass;
                m_agent->SetBypassPermissions(m_savedBypass);
                SaveState();
                m_messages.push_back({"system", m_savedBypass ? "Bypass permissions enabled (auto-allowing tools)." : "Bypass permissions disabled (asking before tools)."});
                m_scrollToBottom = true;
            }
        } else {
            ImGui::TextDisabled("Not connected");
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(2);
    ImGui::PopClipRect();

    ImGui::SetCursorScreenPos(ImVec2(compPos.x + compW - rightBtnsW - 10.0f, rowY));
    if (active) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.24f, 0.26f, 0.90f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.88f, 0.28f, 0.30f, 1.0f));
        if (ImGui::Button("Stop", ImVec2(stopW, btnH))) {
            m_agent->Cancel();
        }
        ImGui::PopStyleColor(2);
        RecordCoreWidget("Chat", "button", "Stop");
        ImGui::SameLine(0.0f, 6.0f);
    }
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(m_theme.accent[0], m_theme.accent[1], m_theme.accent[2], 0.92f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(m_theme.accent[0], m_theme.accent[1], m_theme.accent[2], 1.0f));
    if (ImGui::Button("Send", ImVec2(sendW, btnH)) || submitted) {
        SubmitPrompt();
        ImGui::SetKeyboardFocusHere(-1);
    }
    ImGui::PopStyleColor(2);
    RecordCoreWidget("Chat", "button", "Send");
    ImGui::PopStyleVar(3);
    ImGui::SetCursorScreenPos(ImVec2(compPos.x, compPos.y + compH + 2.0f));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    (void)gpuBackend;

    ImGui::End();
}

void App::SubmitPrompt() {
    if (m_input.empty() && m_pendingMedia.empty()) return;
    const std::string prompt = std::move(m_input);
    const std::vector<MediaAttachment> media = std::move(m_pendingMedia);
    m_input.clear();
    m_pendingMedia.clear();

    std::string display = prompt;
    std::vector<std::string> thumbKeys;
    if (!media.empty()) {
        std::string tags;
        for (const MediaAttachment& m : media) {
            tags += (tags.empty() ? "" : ", ") + (m.label.empty() ? m.kind : m.label);
            if (m.kind == "image" && !m.path.empty()) {
                thumbKeys.push_back(m.path);
            }
        }
        display += (display.empty() ? "" : "\n") + std::string("[Attached: ") + tags + "]";
    }
    if (m_activeChatTitle.empty() && !prompt.empty() && !prompt.starts_with("/")) {
        std::string title = prompt;
        if (const size_t nl = title.find('\n'); nl != std::string::npos) title.resize(nl);
        if (title.size() > 42) title = TruncateUtf8(title, 42) + "...";
        m_activeChatTitle = title;
    }
    m_messages.push_back({"user", display, std::move(thumbKeys)});
    SaveActiveChat();
    m_mods.EmitEvent("chat_message", {{"role", "user"}, {"text", prompt}});
    m_streamingAssistant = false;
    m_streamingThought = false;
    m_turnStartTime = std::chrono::steady_clock::now();

    if (prompt == "/ops") {
        m_messages.push_back({"system", m_registry.DescribeAll().dump(2)});
    } else if (prompt == "/reconnect") {
        ConnectActiveProvider();
    } else if (prompt == "/reload") {
        m_mods.ReloadAll();
    } else if (prompt.starts_with("/theme ")) {
        const std::string hex = prompt.substr(7);
        try {
            const Json res = m_registry.Call(*this, "ui.theme.set_accent", {{"hex", hex}});
            m_messages.push_back({"system", "Applied live accent color: " + res.value("accent", hex)});
        } catch (const std::exception& e) {
            m_messages.push_back({"error", e.what()});
        }
    } else if (m_httpAgent) {
        m_httpAgent->SendPrompt(prompt);
    } else if (m_agent) {
        m_agent->SendPromptWithMedia(prompt, media);
    } else {
        m_messages.push_back({"system", "No agent connected. Run /reconnect or disable --safe."});
    }
    m_scrollToBottom = true;
}

void App::DrawRegistryPanel() {
    ImGui::Begin("Operation Registry", &m_showRegistry);
    ImGui::TextDisabled("Exposed via MCP (%zu ops):", m_registry.All().size());
    if (!m_channel.SocketPath().empty()) {
        ImGui::TextDisabled("Socket: %s", m_channel.SocketPath().c_str());
    }
    ImGui::Separator();
    for (const Operation& op : m_registry.All()) {
        const char* badge = op.effect == OperationEffect::Reads ? "READ"
                            : op.effect == OperationEffect::Changes ? "CHANGE"
                            : "WINDOW";
        if (ImGui::TreeNode(op.name.c_str(), "[%s] %s", badge, op.name.c_str())) {
            ImGui::TextWrapped("%s", op.description.c_str());
            ImGui::TextDisabled("%s", op.inputSchema.dump(2).c_str());
            ImGui::TreePop();
        }
    }
    ImGui::End();
}

void App::DrawServicesPanel() {
    ImGui::Begin("Services", &m_showServices);
    ImGui::TextDisabled("Dir: %s", (m_options.workspace / "services").string().c_str());
    ImGui::Separator();
    const Json services = m_services.DescribeAll();
    if (services.empty()) {
        ImGui::TextWrapped("No services yet. Ask the agent to create a cron or background worker via `service.create`.");
    }
    for (const Json& svc : services) {
        const std::string name = svc.value("name", "");
        const std::string state = svc.value("state", "stopped");
        const double interval = svc.value("intervalSeconds", 0.0);
        ImGui::PushID(name.c_str());
        ImGui::Text("%s [%s]", name.c_str(), state.c_str());
        if (interval > 0.0) {
            ImGui::SameLine();
            ImGui::TextDisabled("(every %.0fs)", interval);
        }
        if (ImGui::SmallButton("Start")) {
            std::string err;
            if (!m_services.StartService(name, err)) m_messages.push_back({"error", err});
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Stop")) {
            std::string err;
            if (!m_services.StopService(name, err)) m_messages.push_back({"error", err});
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Logs")) {
            m_selectedServiceLogs = name;
        }
        ImGui::Separator();
        ImGui::PopID();
    }
    if (!m_selectedServiceLogs.empty()) {
        ImGui::TextDisabled("Logs: %s", m_selectedServiceLogs.c_str());
        const Json lines = m_services.LogsOf(m_selectedServiceLogs);
        ImGui::BeginChild("ServiceLogBox", ImVec2(0.0f, 110.0f), true);
        for (const Json& l : lines) ImGui::TextUnformatted(l.get<std::string>().c_str());
        ImGui::EndChild();
    }
    ImGui::End();
}

void App::DrawModsPanel() {
    ImGui::Begin("Mods (Python)", &m_showMods);
    ImGui::TextDisabled("Dir: %s", (m_options.workspace / "mods").string().c_str());
    ImGui::TextDisabled("Python 3.14 host: %s", m_mods.IsReady() ? "active (hot reload)" : "inactive");
    if (!m_mods.LoadError().empty()) {
        ImGui::TextColored(ImVec4(0.95f, 0.38f, 0.38f, 1.0f), "%s", m_mods.LoadError().c_str());
    }
    if (ImGui::Button("Reload All")) {
        m_mods.ReloadAll();
    }
    RecordCoreWidget("Mods (Python)", "button", "Reload All");
    ImGui::Separator();
    const Json mods = m_mods.DescribeMods();
    if (mods.empty()) {
        ImGui::TextWrapped("No mods yet. Save a .py file in workspace/mods/ or ask the agent to call `mod.write`.");
    } else {
        for (const Json& mod : mods) {
            const std::string name = mod.value("name", "");
            const std::string state = mod.value("state", "");
            const std::string err = mod.value("error", "");
            ImGui::Text("%s [%s]", name.c_str(), state.c_str());
            if (!err.empty()) {
                ImGui::TextColored(ImVec4(0.95f, 0.38f, 0.38f, 1.0f), "  %s", err.c_str());
                ImGui::PushID(name.c_str());
                if (ImGui::SmallButton("Ask Agent to Fix")) {
                    m_input = "Fix the error in mod `" + name + "` (`workspace/mods/" + name + ".py`):\n```\n" + err + "\n```";
                    SubmitPrompt();
                }
                ImGui::PopID();
            }
        }
    }
    ImGui::Spacing();
    ImGui::Separator();
    if (ImGui::ColorEdit3("Live Accent", m_theme.accent)) {
        ApplyTheme(m_theme);
    }
    ImGui::End();
}

} // namespace aui
