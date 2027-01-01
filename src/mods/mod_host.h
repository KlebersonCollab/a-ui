#pragma once
#include <chrono>
#include <filesystem>
#include <functional>
#include <json.hpp>
#include <map>
#include <string>
#include <vector>

namespace aui {

using Json = nlohmann::json;

struct ModPanelInfo {
    std::string modName;
    std::string title;
    bool open = true;
    std::string lastError;
};

struct ModInfo {
    std::string name;
    std::filesystem::path path;
    std::string state; // "running", "failed", "off"
    std::string lastError;
    std::vector<std::string> panels;
    std::vector<std::string> commands;
    std::filesystem::file_time_type mtime{};
};

/// Embedded Python 3.14 mod host with dynamic loading (`dlopen` / `LoadLibraryExW`),
/// `PyInitConfig` isolation, watchdog interrupts, and atomic hot reload.
class ModHost {
public:
    using OperationCaller = std::function<Json(const std::string& name, const Json& params)>;
    using LogCallback = std::function<void(const std::string& level, const std::string& text)>;

    ModHost() = default;
    ~ModHost();

    ModHost(const ModHost&) = delete;
    ModHost& operator=(const ModHost&) = delete;

    void Configure(const std::filesystem::path& modsDir,
                   const std::filesystem::path& sdkDir,
                   OperationCaller caller,
                   LogCallback logger,
                   const std::filesystem::path& globalModsDir = {},
                   const std::filesystem::path& runtimeDir = {});

    bool Start(std::string& error);
    void Stop();
    bool IsReady() const { return m_ready; }

    /// Polls `workspace/mods/*.py` for changes every 0.5s and hot-reloads modified mods.
    void Tick();
    /// Draws every active mod panel directly on the GPU via Dear ImGui.
    void DrawPanels(bool frameless = false);
    /// Lists all mod panels (title + open flag) for the Panels menu so none can ever be lost.
    std::vector<std::pair<std::string, bool*>> PanelToggles();
    /// Lists the exact ImGui window IDs (`title###mod_<name>_<title>`) for DockBuilder.
    std::vector<std::string> PanelWindowIds() const;
    /// Applies persisted panel open/closed state (title -> open) to newly loaded and active mod panels.
    void SetPanelStates(const Json& states);
    Json GetPanelStates() const;
    /// Dispatches an event to all subscribed Python mod handlers (`aui.on(event, fn)`).
    void EmitEvent(const std::string& event, const Json& payload = Json::object());
    /// Persisted VS Code-style mod settings (`modName -> key -> value`) rendered inside Settings panel.
    void SetModSettings(const Json& settings);
    Json GetModSettings() const;
    bool DrawModSettingsSections(std::string& selectedCategory, bool& changed);
    /// Forces a reload of all mods or a single named mod.
    void ReloadAll();
    bool ReloadMod(const std::string& name, std::string& error);
    bool WriteMod(const std::string& name, const std::string& code, std::string& error);
    bool RemoveMod(const std::string& name, std::string& error);

    Json DescribeMods() const;
    /// Returns live screen rects of widgets drawn by Python mods during the last frame (`ui.inspect`).
    Json InspectWidgets(const std::string& filter = "") const;
    const std::string& LoadError() const { return m_loadError; }

private:
    std::filesystem::path m_modsDir;
    std::filesystem::path m_globalModsDir;
    std::filesystem::path m_runtimeDir;
    std::filesystem::path m_sdkDir;
    OperationCaller m_caller;
    LogCallback m_logger;
    std::string m_loadError;
    std::chrono::steady_clock::time_point m_lastScan{};
    bool m_ready = false;
};

} // namespace aui
