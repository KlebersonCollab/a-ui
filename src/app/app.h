#pragma once
#include "agent/acp_link.h"
#include "agent/http_link.h"
#include "mods/mod_host.h"
#include "remote/channel.h"
#include "remote/registry.h"
#include "services/supervisor.h"
#include "ui/theme.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace aui {

struct ChatMessage {
    std::string role; // "user", "assistant", "thought", "tool", "system", "error"
    std::string text;
    std::vector<std::string> imageKeys = {}; // cached GPU texture keys for inline thumbnails
};

struct PermissionPrompt {
    std::string requestId;
    std::string title;
    bool resolved = false;
};

struct AppManifest {
    bool loaded = false;
    std::string name = "A-UI";
    std::string icon;
    std::string workspace;
    std::string accent;
    std::string githubRepo;
    int width = 1280;
    int height = 780;
    bool showChat = true;
    bool showWorkbench = true;
    bool showMenuBar = true;
    bool showSidebar = true;
    bool includeGlobals = true;
    bool enableAgent = true;
    bool offerRegister = true;
};

struct RuntimeOptions {
    std::filesystem::path workspace = "workspace";
    std::filesystem::path appDir = ".";
    std::filesystem::path exePath;
    bool safeMode = false;
    AppManifest manifest;
};

AppManifest LoadAppManifest(const std::filesystem::path& appDir);

struct WindowControls {
    std::function<void()> minimize;
    std::function<void()> toggleMaximize;
    std::function<void()> close;
    std::function<bool()> isMaximized;
    std::function<void(float height, float leftKeepOut, float rightKeepOut, float centerX0, float centerX1)> setDrag;
};

class App {
public:
    explicit App(RuntimeOptions options);
    ~App();

    void StartRuntimeServices();
    void RegisterCoreOperations();
    void Tick();
    void Draw(const char* gpuBackend);

    OperationRegistry& Registry() { return m_registry; }
    const OperationRegistry& Registry() const { return m_registry; }
    const RuntimeOptions& Options() const { return m_options; }
    ThemeColors& Theme() { return m_theme; }
    const ThemeColors& Theme() const { return m_theme; }
    std::vector<ChatMessage>& Messages() { return m_messages; }
    ModHost& Mods() { return m_mods; }
    ServiceSupervisor& Services() { return m_services; }
    const std::string& SocketPath() const { return m_channel.SocketPath(); }

    void SetWindowControls(WindowControls controls) { m_winControls = std::move(controls); }
    bool IsRestartRequested() const { return m_restartRequested; }

private:
    void CheckForBuildUpdate();
    void CheckForRemoteUpdateAsync(bool silentIfUpToDate);
    void InstallRemoteUpdate();
    void TriggerRestartToUpdate();
    std::filesystem::path FindPythonFile(const std::filesystem::path& rel) const;
    void LoadState();
    void SaveState() const;
    void LoadCustomProviders();
    void SaveActiveChat() const;
    void LoadChat(const std::string& chatId);
    bool DeleteChat(const std::string& chatId, std::string& error);
    void NewChat();
    Json ListChats() const;
    std::string ChatTitleOf(const std::string& chatId) const;
    void DrawCommandPalette();
    void DrawSettingsPanel();
    void DrawBuildAppModal();
    void DrawExportMarketModal();
    void DrawNewAppModal();
    Json ExportToMarketplace(const std::string& id,
                             const std::string& name,
                             const std::string& version,
                             const std::string& author,
                             const std::string& category,
                             const std::string& description,
                             const std::string& bundleUrl,
                             const std::filesystem::path& outDir);
    Json BuildStandaloneApp(const std::string& appName,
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
                            const std::vector<std::string>& selectedMods = {});
    Json ScaffoldNewApp(const std::string& id,
                        const std::string& title,
                        bool withService,
                        bool withManifest);
    void DrawTerminalPanel();
    void DrawMarketplacePanel();
    void DrawRegisterOffer();
    bool IsRegisteredOnSystem() const;
    void StartTerminalShell();
    void SendTerminalCommand(const std::string& cmd);
    void ConnectActiveProvider();
    void HandleAgentEvent(const TimelineEvent& ev);
    void DrawDockspace(const char* gpuBackend);
    void DrawActivityBar(float topY, float height);
    void DrawSidebar(float x, float y, float width, float height);
    void DrawStatusBar(float y, float width, float height);
    void DrawChatPanel(const char* gpuBackend);
    void DrawRegistryPanel();
    void DrawServicesPanel();
    void DrawModsPanel();
    void SubmitPrompt();

    RuntimeOptions m_options;
    WindowControls m_winControls;
    OperationRegistry m_registry;
    RemoteChannel m_channel;
    ModHost m_mods;
    ServiceSupervisor m_services;
    ThemeColors m_theme;
    std::unique_ptr<AcpLink> m_agent;
    std::unique_ptr<HttpLink> m_httpAgent;
    std::vector<ChatMessage> m_messages;
    std::vector<PermissionPrompt> m_permissions;
    std::vector<MediaAttachment> m_pendingMedia;
    std::vector<ProviderConfig> m_customProviders;
    std::string m_input;
    std::string m_activeChatId;
    std::string m_activeChatTitle;
    mutable Json m_cachedChats = Json::array();
    mutable std::chrono::steady_clock::time_point m_lastChatListRefresh{};
    mutable bool m_chatsDirty = true;
    std::string m_activeProvider = "antigravity";
    std::string m_savedMode;
    std::string m_savedModel;
    std::string m_githubRepo;
    std::string m_remoteUpdateTag;
    std::string m_remoteUpdateUrl;
    std::string m_paletteFilter;
    std::unique_ptr<ChildProcess> m_terminal;
    std::vector<std::string> m_terminalLines;
    std::string m_terminalInput;
    std::string m_terminalShell;
    std::string m_marketUrl = "https://raw.githubusercontent.com/KlebersonCollab/a-ui/master/marketplace/registry.json";
    std::string m_marketFilter;
    std::string m_marketCustomName;
    std::string m_marketCustomUrl;
    int m_marketScope = 0; // 0 = local, 1 = global
    Json m_marketItems = Json::array();
    bool m_marketLoaded = false;
    bool m_terminalScroll = false;
    bool m_savedBypass = false;
    bool m_showPalette = false;
    bool m_showSettings = false;
    bool m_showBuildModal = false;
    bool m_openBuildPopup = false;
    std::string m_buildName;
    std::string m_buildOutDir;
    std::string m_buildIconPath;
    int m_buildTargetOs = 0; // 0 = current, 1 = linux-x64, 2 = windows-x64, 3 = macos-arm64
    int m_buildWidth = 1280;
    int m_buildHeight = 780;
    bool m_buildShowChat = false;
    bool m_buildShowWorkbench = false;
    bool m_buildShowMenuBar = true;
    bool m_buildShowSidebar = false;
    bool m_buildEnableAgent = false;
    bool m_buildIncludeData = false;
    bool m_buildArchive = true;
    std::vector<std::pair<std::string, bool>> m_buildModChoices;
    std::string m_buildStatus;
    bool m_buildStatusOk = false;
    bool m_showExportMarketModal = false;
    bool m_openExportMarketPopup = false;
    std::string m_exportId;
    std::string m_exportName;
    std::string m_exportVersion = "0.1.0";
    std::string m_exportAuthor;
    std::string m_exportCategory = "Apps";
    std::string m_exportDesc;
    std::string m_exportBundleUrl;
    std::string m_exportOutDir;
    std::string m_exportStatus;
    bool m_exportStatusOk = false;
    bool m_showNewAppModal = false;
    bool m_openNewAppPopup = false;
    std::string m_newAppId;
    std::string m_newAppTitle;
    bool m_newAppWithService = false;
    bool m_newAppWithManifest = true;
    std::string m_newAppStatus;
    bool m_newAppStatusOk = false;
    bool m_showTerminal = false;
    bool m_showMarketplace = false;
    bool m_showRegisterOffer = false;
    bool m_dismissedRegisterForever = false;
    bool m_updateAvailable = false;
    bool m_restartRequested = false;
    std::filesystem::file_time_type m_startedExeTime{};
    std::chrono::steady_clock::time_point m_lastUpdateCheck{};
    std::chrono::steady_clock::time_point m_lastRemoteCheck{};
    std::chrono::steady_clock::time_point m_appStartTime = std::chrono::steady_clock::now();
    bool m_autoCheckUpdates = true;
    bool m_didStartupRemoteCheck = false;
    void ProcessAgentInputQueue();
    void DrawAgentCursorOverlay();
    void RecordCoreWidget(const char* panel, const char* kind, const std::string& label);
    Json AllInspectedWidgets(const std::string& filter = "") const;

    struct CoreWidgetRect {
        std::string panel;
        std::string kind;
        std::string label;
        float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
    };
    struct AgentCursorState {
        float x = -100.0f;
        float y = -100.0f;
        float ripple = 0.0f;
        std::string color = {};
        std::chrono::steady_clock::time_point lastActive{};
    };
    struct AgentInputStep {
        enum Kind { Move, MouseDown, MouseUp, Scroll, TypeText, KeyDown, KeyUp } kind = Move;
        float x = 0.0f, y = 0.0f;
        float dy = 0.0f;
        int button = 0;
        int key = 0;
        bool ctrl = false, shift = false, alt = false;
        std::string text = {};
        std::string agent = {};
        std::string color = {};
        bool clickRipple = false;
    };
    std::vector<CoreWidgetRect> m_coreWidgets;
    std::vector<AgentInputStep> m_inputQueue;
    std::map<std::string, AgentCursorState> m_agentCursors;
    std::string m_lastAgentName = "agent";
    std::string m_selectedServiceLogs;
    bool m_runtimeStarted = false;
    bool m_streamingAssistant = false;
    bool m_streamingThought = false;
    std::chrono::steady_clock::time_point m_turnStartTime{};
    bool m_scrollToBottom = false;
    bool m_firstLayout = true;
    bool m_showRegistry = true;
    bool m_showServices = true;
    bool m_showMods = true;
    bool m_sidebarOpen = true;
    int m_sidebarTab = 0; // 0 = Chats, 1 = Mods, 2 = Services, 3 = Registry
    std::string m_sidebarRegFilter;
};

} // namespace aui
