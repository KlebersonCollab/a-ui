#include "mods/mod_host.h"
#include "platform/process.h"
#include "remote/channel.h"
#include "remote/registry.h"
#include "services/supervisor.h"
#include "ui/theme.h"
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

#if !defined(_WIN32)
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

int g_passed = 0;

void Check(bool cond, const char* msg, int line) {
    if (!cond) {
        std::cerr << "FAIL line " << line << ": " << msg << "\n";
        std::exit(1);
    }
    ++g_passed;
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

void TestParseHexColor() {
    float c[4] = {};
    CHECK(aui::ParseHexColor("#3b82f6", c));
    CHECK(std::fabs(c[0] - (0x3b / 255.0f)) < 0.01f);
    CHECK(std::fabs(c[1] - (0x82 / 255.0f)) < 0.01f);
    CHECK(std::fabs(c[2] - (0xf6 / 255.0f)) < 0.01f);
    CHECK(!aui::ParseHexColor("not-a-color", c));
    CHECK(!aui::ParseHexColor("#123", c));
}

void TestOperationRegistry() {
    aui::OperationRegistry reg;
    alignas(16) unsigned char fakeStorage[16]{};
    auto& fakeApp = *reinterpret_cast<aui::App*>(fakeStorage);
    reg.Register({
        "math.add",
        "Adds two integers",
        {{"type", "object"}},
        aui::OperationEffect::Reads,
        [](aui::App&, const aui::Json& p) -> aui::Json {
            return {{"sum", p.value("a", 0) + p.value("b", 0)}};
        },
    });
    CHECK(reg.All().size() == 1);
    CHECK(reg.Find("math.add") != nullptr);
    CHECK(reg.Find("missing") == nullptr);

    const aui::Json desc = reg.DescribeAll();
    CHECK(desc.is_array() && desc.size() == 1);
    CHECK(desc[0]["name"] == "math.add");

    const aui::Json res = reg.Call(fakeApp, "math.add", {{"a", 3}, {"b", 4}});
    CHECK(res["sum"] == 7);

    bool threw = false;
    try {
        (void)reg.Call(fakeApp, "missing", aui::Json::object());
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw);
}

void TestRemoteChannel() {
#if !defined(_WIN32)
    const std::string sockPath = "/tmp/aui-cpp-test-" + std::to_string(getpid()) + ".sock";
    aui::RemoteChannel ch;
    std::string err;
    CHECK(ch.Start(sockPath, err));
    CHECK(ch.IsOpen());
    CHECK(ch.SocketPath() == sockPath);

    std::atomic<bool> done{false};
    std::string reply;
    std::thread client([&]() {
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sockPath.c_str());
        if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            const std::string msg = "{\"method\":\"ping\",\"params\":{\"x\":1}}\n";
            (void)write(fd, msg.data(), msg.size());
            char buf[1024] = {};
            const ssize_t n = read(fd, buf, sizeof(buf) - 1);
            if (n > 0) reply.assign(buf, static_cast<size_t>(n));
        }
        close(fd);
        done.store(true);
    });

    for (int i = 0; i < 100 && !done.load(); ++i) {
        ch.Poll([](const std::string& method, const aui::Json& params) -> aui::Json {
            return {{"echo", method}, {"x", params.value("x", 0)}};
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    client.join();
    ch.Stop();
    CHECK(!ch.IsOpen());
    const aui::Json parsed = aui::Json::parse(reply);
    CHECK(parsed["ok"] == true);
    CHECK(parsed["result"]["echo"] == "ping");
    CHECK(parsed["result"]["x"] == 1);
#endif
}

void TestChildProcess() {
#if !defined(_WIN32)
    aui::ChildProcess proc;
    CHECK(!proc.IsRunning());
    CHECK(proc.Start("sh", {"-c", "echo hello_aui && sleep 0.1"}, "."));
    std::string combined;
    for (int i = 0; i < 40; ++i) {
        for (const std::string& line : proc.ReadLines()) combined += line + "\n";
        if (!proc.IsRunning() && !combined.empty()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK(combined.find("hello_aui") != std::string::npos);
    proc.Stop();
    CHECK(!proc.IsRunning());
#endif
}

void TestServiceSupervisor() {
    const fs::path tmp = fs::temp_directory_path() / ("aui-svc-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const fs::path localDir = tmp / "local";
    const fs::path globalDir = tmp / "global";
    std::error_code ec;

    aui::ServiceSupervisor sup;
    sup.Configure(localDir, globalDir);
    CHECK(fs::is_directory(localDir, ec));
    CHECK(fs::is_directory(globalDir, ec));

    // Invalid name & empty command
    std::string err;
    aui::ServiceSpec bad;
    bad.name = "bad name!";
    bad.command = "echo";
    CHECK(!sup.Create(bad, "", "", err));
    bad.name = "ok";
    bad.command = "";
    CHECK(!sup.Create(bad, "", "", err));

    // Write a global service manifest directly on disk (tests global loading & precedence)
    {
        std::ofstream out(globalDir / "shared-svc.json");
        out << aui::Json({{"name", "shared-svc"}, {"command", "sh"}, {"args", aui::Json::array({"-c", "echo global_svc"})}, {"autoStart", false}}).dump();
    }
    {
        std::ofstream out(globalDir / "global-only.json");
        out << aui::Json({{"name", "global-only"}, {"command", "sh"}, {"args", aui::Json::array({"-c", "echo only_global"})}, {"autoStart", false}}).dump();
    }

    // Create local override with same name "shared-svc"
    aui::ServiceSpec localSpec;
    localSpec.name = "shared-svc";
    localSpec.command = "sh";
    localSpec.args = {"-c", "echo local_svc"};
    localSpec.autoStart = false;
    CHECK(sup.Create(localSpec, "print('ok')", "helper.py", err));
    CHECK(fs::is_regular_file(localDir / "helper.py", ec));

    sup.LoadAll();
    const aui::Json all = sup.DescribeAll();
    CHECK(all.size() == 2); // shared-svc (local overrides global) + global-only

    CHECK(sup.StartService("shared-svc", err));
    for (int i = 0; i < 30; ++i) {
        sup.Tick();
        if (!sup.LogsOf("shared-svc").empty()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    CHECK(sup.LogsOf("shared-svc").size() >= 1);
    CHECK(sup.LogsOf("shared-svc")[0] == "local_svc");
    CHECK(sup.StopService("shared-svc", err));

    // Test rescan on StartService for manifest dropped after LoadAll()
    {
        std::ofstream out(globalDir / "late-svc.json");
        out << aui::Json({{"name", "late-svc"}, {"command", "sh"}, {"args", aui::Json::array({"-c", "echo late"})}, {"autoStart", false}}).dump();
    }
    CHECK(sup.StartService("late-svc", err));
    CHECK(!sup.StartService("nonexistent-svc", err));
    CHECK(sup.RemoveService("shared-svc", err));
    CHECK(!sup.StopService("shared-svc", err));
    CHECK(!sup.RemoveService("shared-svc", err));
    sup.StopAll();
    fs::remove_all(tmp, ec);
}

void TestModHost() {
    const fs::path tmp = fs::temp_directory_path() / ("aui-mod-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const fs::path localMods = tmp / "mods";
    const fs::path globalMods = tmp / "global_mods";
    std::error_code ec;
    fs::create_directories(localMods, ec);
    fs::create_directories(globalMods, ec);

    // Write a global mod
    {
        std::ofstream out(globalMods / "gmod.py");
        out << "import aui\naui.state['seen'] = 0\ndef on_evt(p):\n    aui.state['seen'] += 1\naui.on('ping', on_evt)\n";
    }

    aui::ModHost host;
    host.Configure(
        localMods,
        fs::path("python/mods"),
        [](const std::string& op, const aui::Json& p) -> aui::Json { return {{"op", op}, {"p", p}}; },
        [](const std::string&, const std::string&) {},
        globalMods);

    std::string err;
    CHECK(host.Start(err));
    CHECK(host.IsReady());

    // Global mod loaded and responds to ReloadMod fallback + EmitEvent
    CHECK(host.DescribeMods().size() == 1);
    CHECK(host.ReloadMod("gmod", err));
    host.EmitEvent("ping", {{"v", 1}});

    // Panel state & mod settings persistence
    host.SetPanelStates({{"Demo", false}});
    CHECK(host.GetPanelStates()["Demo"] == false);
    host.SetModSettings({{"gmod", {{"k", "v"}}}});
    CHECK(host.GetModSettings()["gmod"]["k"] == "v");

    // Write local mod & test invalid syntax rollback
    CHECK(host.WriteMod("lmod", "import aui\naui.setting('s', 'S', 'abc', 'text', [])\n", err));
    CHECK(!host.WriteMod("bad/name", "x=1", err));
    CHECK(!host.WriteMod("lmod", "def broken(:\n", err));
    CHECK(!host.ReloadMod("does_not_exist", err));
    CHECK(host.RemoveMod("lmod", err));
    host.Stop();
    CHECK(!host.IsReady());
    fs::remove_all(tmp, ec);
}

} // namespace

int main() {
    TestParseHexColor();
    TestOperationRegistry();
    TestRemoteChannel();
    TestChildProcess();
    TestServiceSupervisor();
    TestModHost();
    std::cout << "All C++ unit tests passed (" << g_passed << " assertions).\n";
    return 0;
}
