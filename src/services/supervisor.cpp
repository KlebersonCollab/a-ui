#include "services/supervisor.h"
#include <fstream>
#include <sstream>

namespace aui {
namespace {

constexpr size_t kMaxLogLines = 120;

bool IsValidName(const std::string& name) {
    return !name.empty() &&
           name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == std::string::npos;
}

} // namespace

void ServiceSupervisor::Configure(const std::filesystem::path& servicesDir) {
    m_servicesDir = servicesDir;
    std::error_code ec;
    std::filesystem::create_directories(m_servicesDir, ec);
}

void ServiceSupervisor::LoadAll() {
    StopAll();
    m_services.clear();

    std::error_code ec;
    if (!std::filesystem::is_directory(m_servicesDir, ec)) return;

    for (const auto& entry : std::filesystem::directory_iterator(m_servicesDir, ec)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".json") continue;
        std::ifstream in(entry.path());
        if (!in) continue;
        try {
            const Json j = Json::parse(in);
            ServiceSpec spec;
            spec.name = j.value("name", entry.path().stem().string());
            spec.command = j.value("command", "");
            if (j.contains("args") && j["args"].is_array()) {
                for (const Json& a : j["args"]) {
                    if (a.is_string()) spec.args.push_back(a.get<std::string>());
                }
            }
            spec.cwd = j.value("cwd", "");
            spec.intervalSeconds = j.value("intervalSeconds", 0.0);
            spec.autoStart = j.value("autoStart", false);
            if (spec.name.empty() || spec.command.empty()) continue;

            ManagedService svc;
            svc.spec = std::move(spec);
            svc.process = std::make_unique<ChildProcess>();
            m_services.push_back(std::move(svc));
            if (m_services.back().spec.autoStart) {
                std::string err;
                StartService(m_services.back().spec.name, err);
            }
        } catch (...) {
            continue;
        }
    }
}

ManagedService* ServiceSupervisor::Find(const std::string& name) {
    for (ManagedService& s : m_services) {
        if (s.spec.name == name) return &s;
    }
    return nullptr;
}

const ManagedService* ServiceSupervisor::Find(const std::string& name) const {
    for (const ManagedService& s : m_services) {
        if (s.spec.name == name) return &s;
    }
    return nullptr;
}

void ServiceSupervisor::AppendLog(ManagedService& svc, const std::string& line) {
    svc.logs.push_back(line);
    if (svc.logs.size() > kMaxLogLines) {
        svc.logs.erase(svc.logs.begin(), svc.logs.begin() + static_cast<std::ptrdiff_t>(svc.logs.size() - kMaxLogLines));
    }
}

void ServiceSupervisor::Launch(ManagedService& svc) {
    const std::filesystem::path cwd = svc.spec.cwd.empty() ? m_servicesDir : std::filesystem::path(svc.spec.cwd);
    if (svc.process->Start(svc.spec.command, svc.spec.args, cwd)) {
        svc.state = "running";
        svc.lastRun = std::chrono::steady_clock::now();
        ++svc.runCount;
    } else {
        svc.state = "error";
        AppendLog(svc, "Failed to start: " + svc.spec.command);
    }
}

void ServiceSupervisor::SaveManifest(const ServiceSpec& spec) const {
    const std::filesystem::path manifest = m_servicesDir / (spec.name + ".json");
    std::ofstream out(manifest, std::ios::trunc);
    if (!out) return;
    Json j = {
        {"name", spec.name},
        {"command", spec.command},
        {"args", spec.args},
        {"cwd", spec.cwd},
        {"intervalSeconds", spec.intervalSeconds},
        {"autoStart", spec.autoStart},
    };
    out << j.dump(2) << "\n";
}

bool ServiceSupervisor::Create(const ServiceSpec& spec, const std::string& scriptContent, const std::string& scriptName, std::string& error) {
    if (!IsValidName(spec.name)) {
        error = "Invalid service name (use letters, numbers, _, -)";
        return false;
    }
    if (spec.command.empty()) {
        error = "Service command cannot be empty";
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(m_servicesDir, ec);

    if (!scriptContent.empty() && !scriptName.empty()) {
        const std::filesystem::path scriptPath = m_servicesDir / scriptName;
        std::ofstream out(scriptPath, std::ios::trunc);
        if (!out) {
            error = "Could not write service script: " + scriptPath.string();
            return false;
        }
        out << scriptContent;
    }

    SaveManifest(spec);

    ManagedService* existing = Find(spec.name);
    if (existing) {
        existing->process->Stop();
        existing->spec = spec;
        existing->enabled = false;
        existing->state = "stopped";
    } else {
        ManagedService svc;
        svc.spec = spec;
        svc.process = std::make_unique<ChildProcess>();
        m_services.push_back(std::move(svc));
    }

    if (spec.autoStart) {
        return StartService(spec.name, error);
    }
    return true;
}

bool ServiceSupervisor::StartService(const std::string& name, std::string& error) {
    ManagedService* svc = Find(name);
    if (!svc) {
        error = "Service not found: " + name;
        return false;
    }
    svc->enabled = true;
    Launch(*svc);
    return svc->state == "running";
}

bool ServiceSupervisor::StopService(const std::string& name, std::string& error) {
    ManagedService* svc = Find(name);
    if (!svc) {
        error = "Service not found: " + name;
        return false;
    }
    svc->enabled = false;
    svc->process->Stop();
    svc->state = "stopped";
    return true;
}

bool ServiceSupervisor::RemoveService(const std::string& name, std::string& error) {
    ManagedService* svc = Find(name);
    if (!svc) {
        error = "Service not found: " + name;
        return false;
    }
    svc->process->Stop();
    std::error_code ec;
    std::filesystem::remove(m_servicesDir / (name + ".json"), ec);
    m_services.erase(std::remove_if(m_services.begin(), m_services.end(), [&](const ManagedService& s) {
        return s.spec.name == name;
    }), m_services.end());
    return true;
}

void ServiceSupervisor::Tick() {
    const auto now = std::chrono::steady_clock::now();
    for (ManagedService& svc : m_services) {
        for (const std::string& line : svc.process->ReadLines()) {
            AppendLog(svc, line);
        }
        const bool running = svc.process->IsRunning();
        if (!svc.enabled) {
            if (!running && svc.state == "running") svc.state = "stopped";
            continue;
        }
        if (running) {
            svc.state = "running";
            continue;
        }
        if (svc.spec.intervalSeconds > 0.0) {
            svc.state = "scheduled";
            const double elapsed = std::chrono::duration<double>(now - svc.lastRun).count();
            if (elapsed >= svc.spec.intervalSeconds) {
                Launch(svc);
            }
        } else {
            svc.state = "stopped";
        }
    }
}

void ServiceSupervisor::StopAll() {
    for (ManagedService& svc : m_services) {
        svc.enabled = false;
        if (svc.process) svc.process->Stop();
        svc.state = "stopped";
    }
}

Json ServiceSupervisor::DescribeAll() const {
    Json list = Json::array();
    for (const ManagedService& svc : m_services) {
        list.push_back({
            {"name", svc.spec.name},
            {"command", svc.spec.command},
            {"args", svc.spec.args},
            {"intervalSeconds", svc.spec.intervalSeconds},
            {"state", svc.state},
            {"enabled", svc.enabled},
            {"runCount", svc.runCount},
            {"logCount", svc.logs.size()},
        });
    }
    return list;
}

Json ServiceSupervisor::LogsOf(const std::string& name) const {
    const ManagedService* svc = Find(name);
    if (!svc) return Json::array();
    Json out = Json::array();
    for (const std::string& line : svc->logs) out.push_back(line);
    return out;
}

} // namespace aui
