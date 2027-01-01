#pragma once
#include "platform/process.h"
#include <chrono>
#include <filesystem>
#include <json.hpp>
#include <memory>
#include <string>
#include <vector>

namespace aui {

using Json = nlohmann::json;

struct ServiceSpec {
    std::string name;
    std::string command;
    std::vector<std::string> args;
    std::string cwd;
    double intervalSeconds = 0.0; // 0 = continuous daemon, >0 = periodic cron task
    bool autoStart = false;
};

struct ManagedService {
    ServiceSpec spec;
    std::filesystem::path originDir;
    std::unique_ptr<ChildProcess> process;
    std::vector<std::string> logs;
    std::string state = "stopped"; // "running", "scheduled", "stopped", "error"
    bool enabled = false;
    int runCount = 0;
    std::chrono::steady_clock::time_point lastRun{};
};

/// Supervises isolated background workers (crons, watchers, HTTP backends).
/// Services never run inside the GPU thread and never consume LLM tokens on their own.
class ServiceSupervisor {
public:
    void Configure(const std::filesystem::path& servicesDir,
                   const std::filesystem::path& globalServicesDir = {},
                   const std::filesystem::path& pythonExe = {});
    void LoadAll();
    void Tick();
    void StopAll();

    bool Create(const ServiceSpec& spec, const std::string& scriptContent, const std::string& scriptName, std::string& error);
    bool StartService(const std::string& name, std::string& error);
    bool StopService(const std::string& name, std::string& error);
    bool RemoveService(const std::string& name, std::string& error);

    Json DescribeAll() const;
    Json LogsOf(const std::string& name) const;
    const std::vector<ManagedService>& All() const { return m_services; }

private:
    ManagedService* Find(const std::string& name);
    const ManagedService* Find(const std::string& name) const;
    void LoadDir(const std::filesystem::path& dir, bool autoStartNew);
    void Launch(ManagedService& svc);
    void AppendLog(ManagedService& svc, const std::string& line);
    void SaveManifest(const ServiceSpec& spec) const;

    std::filesystem::path m_servicesDir;
    std::filesystem::path m_globalServicesDir;
    std::filesystem::path m_pythonExe;
    std::vector<ManagedService> m_services;
};

} // namespace aui
