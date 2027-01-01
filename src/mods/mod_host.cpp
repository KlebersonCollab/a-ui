#include "mods/mod_host.h"
#include "mods/python_api.h"
#include "platform/gpu.h"
#include "ui/viewport3d.h"
#include "ui/code_view.h"
#include "ui/theme.h"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <csignal>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#if !defined(_WIN32)
#include <dlfcn.h>
#else
#include <windows.h>
#endif

namespace aui {
namespace {

using Clock = std::chrono::steady_clock;

#define AUI_DEFINE_FN(ret, name, args) ret (*p_##name) args = nullptr;
AUI_PYTHON_FUNCTIONS(AUI_DEFINE_FN)
#undef AUI_DEFINE_FN

PyObject* p_None = nullptr;
PyThreadState* g_mainThread = nullptr;
void* g_libHandle = nullptr;

// Watchdog shared state
std::mutex g_watchMutex;
bool g_watchActive = false;
Clock::time_point g_watchDeadline{};
std::atomic<bool> g_watchStop{false};
std::thread g_watchThread;

struct LivePanel {
    std::string modName;
    std::string title;
    PyObject* drawFn = nullptr; // owned reference
    bool open = true;
    std::string error;
};

struct LiveCommand {
    std::string modName;
    std::string id;
    std::string title;
    PyObject* runFn = nullptr; // owned reference
};

struct LiveEventHandler {
    std::string event;
    PyObject* fn = nullptr; // owned reference
};

struct ModSettingDef {
    std::string modName;
    std::string key;
    std::string label;
    std::string kind; // "text", "bool", "number", "choice"
    Json defaultValue;
    std::vector<std::string> choices;
};

struct LiveMod {
    std::string name;
    std::filesystem::path path;
    std::string state = "running";
    std::string lastError;
    std::filesystem::file_time_type mtime{};
    PyObject* namespaceDict = nullptr; // owned reference
    PyObject* stateDict = nullptr;     // preserved across reloads
    std::vector<LivePanel> panels;
    std::vector<LiveCommand> commands;
    std::vector<LiveEventHandler> handlers;
    std::vector<ModSettingDef> settings;
};

ModHost::OperationCaller g_caller;
ModHost::LogCallback g_logger;
std::vector<LiveMod> g_mods;
std::string g_loadingMod;
std::map<std::string, bool> g_savedPanelStates;
Json g_modSettingValues = Json::object();
std::vector<LivePanel> g_stagingPanels;
std::vector<LiveCommand> g_stagingCommands;
std::vector<LiveEventHandler> g_stagingHandlers;
std::vector<ModSettingDef> g_stagingSettings;
bool g_inPanel = false;
std::string g_panelTitle;

struct InspectedWidget {
    std::string panel;
    std::string kind;
    std::string label;
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;
};
std::vector<InspectedWidget> g_inspectedWidgets;

void RecordWidget(const char* kind, const std::string& label) {
    if (!g_inPanel) return;
    const ImVec2 mn = ImGui::GetItemRectMin();
    const ImVec2 mx = ImGui::GetItemRectMax();
    const float w = mx.x - mn.x;
    const float h = mx.y - mn.y;
    if (w <= 0.0f || h <= 0.0f) return;
    if (g_inspectedWidgets.size() >= 1024) return;
    g_inspectedWidgets.push_back({g_panelTitle, kind, label, mn.x, mn.y, w, h});
}

// Helper to safely read/convert Python objects
PyObject* IncNone() {
    p_Py_IncRef(p_None);
    return p_None;
}

std::string PyToStr(PyObject* obj) {
    if (!obj || obj == p_None) return {};
    PyObject* s = p_PyObject_Str(obj);
    if (!s) {
        p_PyErr_Clear();
        return {};
    }
    const char* utf8 = p_PyUnicode_AsUTF8(s);
    std::string out = utf8 ? utf8 : "";
    p_Py_DecRef(s);
    return out;
}

std::string TakePyError() {
    PyObject* exc = p_PyErr_GetRaisedException();
    if (!exc) return "Unknown Python error";
    const std::string text = PyToStr(exc);
    p_Py_DecRef(exc);
    return text.empty() ? "Python exception" : text;
}

void BeginWatch(double seconds = 2.0) {
    std::lock_guard<std::mutex> lock(g_watchMutex);
    g_watchActive = true;
    g_watchDeadline = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
}

void EndWatch() {
    std::lock_guard<std::mutex> lock(g_watchMutex);
    g_watchActive = false;
}

void WatchLoop() {
    while (!g_watchStop.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        bool shouldInterrupt = false;
        {
            std::lock_guard<std::mutex> lock(g_watchMutex);
            if (g_watchActive && Clock::now() >= g_watchDeadline) {
                shouldInterrupt = true;
                g_watchDeadline = Clock::now() + std::chrono::milliseconds(300);
            }
        }
        if (shouldInterrupt && p_PyErr_SetInterruptEx) {
            p_PyErr_SetInterruptEx(SIGINT);
        }
    }
}

void ReleaseModResources(LiveMod& mod) {
    for (LivePanel& panel : mod.panels) {
        if (panel.drawFn) p_Py_DecRef(panel.drawFn);
    }
    mod.panels.clear();
    for (LiveCommand& cmd : mod.commands) {
        if (cmd.runFn) p_Py_DecRef(cmd.runFn);
    }
    mod.commands.clear();
    for (LiveEventHandler& h : mod.handlers) {
        if (h.fn) p_Py_DecRef(h.fn);
    }
    mod.handlers.clear();
    if (mod.namespaceDict) {
        p_Py_DecRef(mod.namespaceDict);
        mod.namespaceDict = nullptr;
    }
}

// ─── Native `_aui` module functions ─────────────────────────────────────────

PyObject* NativePanel(PyObject*, PyObject* args) {
    if (p_PyTuple_Size(args) < 2) return IncNone();
    const std::string title = PyToStr(p_PyTuple_GetItem(args, 0));
    PyObject* fn = p_PyTuple_GetItem(args, 1);
    if (title.empty() || !fn || fn == p_None) return IncNone();
    p_Py_IncRef(fn);
    g_stagingPanels.push_back({g_loadingMod, title, fn, true, ""});
    return IncNone();
}

PyObject* NativeCommand(PyObject*, PyObject* args) {
    if (p_PyTuple_Size(args) < 3) return IncNone();
    const std::string id = PyToStr(p_PyTuple_GetItem(args, 0));
    const std::string title = PyToStr(p_PyTuple_GetItem(args, 1));
    PyObject* fn = p_PyTuple_GetItem(args, 2);
    if (id.empty() || !fn || fn == p_None) return IncNone();
    p_Py_IncRef(fn);
    g_stagingCommands.push_back({g_loadingMod, id, title, fn});
    return IncNone();
}

PyObject* NativeOn(PyObject*, PyObject* args) {
    if (p_PyTuple_Size(args) < 2) return IncNone();
    const std::string event = PyToStr(p_PyTuple_GetItem(args, 0));
    PyObject* fn = p_PyTuple_GetItem(args, 1);
    if (event.empty() || !fn || fn == p_None) return IncNone();
    p_Py_IncRef(fn);
    g_stagingHandlers.push_back({event, fn});
    return IncNone();
}

PyObject* NativeSetting(PyObject*, PyObject* args) {
    if (p_PyTuple_Size(args) < 5) return p_PyUnicode_FromString("{}");
    const std::string key = PyToStr(p_PyTuple_GetItem(args, 0));
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 1));
    const std::string kind = PyToStr(p_PyTuple_GetItem(args, 2));
    const std::string rawDefault = PyToStr(p_PyTuple_GetItem(args, 3));
    const std::string rawChoices = PyToStr(p_PyTuple_GetItem(args, 4));
    Json defVal = Json::object();
    try { defVal = Json::parse(rawDefault); } catch (...) { defVal = rawDefault; }
    std::vector<std::string> choices;
    std::istringstream iss(rawChoices);
    std::string c;
    while (std::getline(iss, c)) if (!c.empty()) choices.push_back(c);

    g_stagingSettings.push_back({g_loadingMod, key, label, kind, defVal, std::move(choices)});
    if (!g_modSettingValues.contains(g_loadingMod) || !g_modSettingValues[g_loadingMod].is_object()) {
        g_modSettingValues[g_loadingMod] = Json::object();
    }
    if (!g_modSettingValues[g_loadingMod].contains(key)) {
        g_modSettingValues[g_loadingMod][key] = defVal;
    }
    return p_PyUnicode_FromString(g_modSettingValues[g_loadingMod][key].dump().c_str());
}

PyObject* NativeGetSetting(PyObject*, PyObject* args) {
    if (p_PyTuple_Size(args) < 2) return p_PyUnicode_FromString("null");
    const std::string modName = PyToStr(p_PyTuple_GetItem(args, 0));
    const std::string key = PyToStr(p_PyTuple_GetItem(args, 1));
    if (g_modSettingValues.contains(modName) && g_modSettingValues[modName].contains(key)) {
        return p_PyUnicode_FromString(g_modSettingValues[modName][key].dump().c_str());
    }
    return p_PyUnicode_FromString("null");
}

PyObject* NativeLog(PyObject*, PyObject* args) {
    if (p_PyTuple_Size(args) < 2) return IncNone();
    const std::string level = PyToStr(p_PyTuple_GetItem(args, 0));
    const std::string text = PyToStr(p_PyTuple_GetItem(args, 1));
    if (g_logger) g_logger(level, text);
    return IncNone();
}

PyObject* NativeCall(PyObject*, PyObject* args) {
    if (p_PyTuple_Size(args) < 2 || !g_caller) return p_PyUnicode_FromString("{}");
    const std::string op = PyToStr(p_PyTuple_GetItem(args, 0));
    const std::string paramsStr = PyToStr(p_PyTuple_GetItem(args, 1));
    try {
        const Json params = paramsStr.empty() ? Json::object() : Json::parse(paramsStr);
        const Json res = g_caller(op, params);
        return p_PyUnicode_FromString(res.dump().c_str());
    } catch (const std::exception& e) {
        if (g_logger) g_logger("error", "Mod call '" + op + "' failed: " + e.what());
        return p_PyUnicode_FromString(Json({{"error", e.what()}}).dump().c_str());
    }
}

PyObject* NativeUiText(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return IncNone();
    const std::string text = PyToStr(p_PyTuple_GetItem(args, 0));
    ImGui::TextWrapped("%s", text.c_str());
    return IncNone();
}

PyObject* NativeUiValue(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 2) return IncNone();
    const std::string name = PyToStr(p_PyTuple_GetItem(args, 0));
    const std::string val = PyToStr(p_PyTuple_GetItem(args, 1));
    ImGui::TextDisabled("%s:", name.c_str());
    ImGui::SameLine();
    ImGui::TextUnformatted(val.c_str());
    return IncNone();
}

PyObject* NativeUiButton(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return p_PyBool_FromLong(0);
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    const float width = p_PyTuple_Size(args) >= 2 ? static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1))) : 0.0f;
    const bool pressed = ImGui::Button(label.c_str(), ImVec2(width, 0.0f));
    RecordWidget("button", label);
    return p_PyBool_FromLong(pressed ? 1 : 0);
}

PyObject* NativeUiCheckbox(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 2) return p_PyBool_FromLong(0);
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    bool on = p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 1)) != 0;
    ImGui::Checkbox(label.c_str(), &on);
    RecordWidget("checkbox", label);
    return p_PyBool_FromLong(on ? 1 : 0);
}

PyObject* NativeUiSlider(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 4) return p_PyFloat_FromDouble(0.0);
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    float val = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const float minV = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    const float maxV = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3)));
    ImGui::SliderFloat(label.c_str(), &val, minV, maxV);
    RecordWidget("slider", label);
    return p_PyFloat_FromDouble(static_cast<double>(val));
}

PyObject* NativeUiInput(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 2) return p_PyUnicode_FromString("");
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    std::string text = PyToStr(p_PyTuple_GetItem(args, 1));
    const std::string hint = p_PyTuple_Size(args) >= 3 ? PyToStr(p_PyTuple_GetItem(args, 2)) : "";
    if (!hint.empty()) {
        ImGui::InputTextWithHint(label.c_str(), hint.c_str(), &text);
    } else {
        ImGui::InputText(label.c_str(), &text);
    }
    RecordWidget("input", label.empty() ? hint : label);
    return p_PyUnicode_FromString(text.c_str());
}

PyObject* NativeUiSameLine(PyObject*, PyObject* args) {
    if (!g_inPanel) return IncNone();
    const float offsetX = p_PyTuple_Size(args) >= 1 ? static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0))) : 0.0f;
    const float spacing = p_PyTuple_Size(args) >= 2 ? static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1))) : -1.0f;
    ImGui::SameLine(offsetX, spacing);
    return IncNone();
}

PyObject* NativeUiSeparator(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::Separator();
    return IncNone();
}

PyObject* NativeUiProgress(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return IncNone();
    const float fraction = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0)));
    const std::string overlay = p_PyTuple_Size(args) >= 2 ? PyToStr(p_PyTuple_GetItem(args, 1)) : "";
    ImGui::ProgressBar(std::clamp(fraction, 0.0f, 1.0f), ImVec2(-1.0f, 0.0f), overlay.empty() ? nullptr : overlay.c_str());
    return IncNone();
}

unsigned int ParseModColor(const std::string& hex) {
    unsigned int r = 59, g = 130, b = 246, a = 255;
    if (hex.size() == 7 && hex[0] == '#') {
        std::sscanf(hex.c_str() + 1, "%02x%02x%02x", &r, &g, &b);
    } else if (hex.size() == 9 && hex[0] == '#') {
        std::sscanf(hex.c_str() + 1, "%02x%02x%02x%02x", &r, &g, &b, &a);
    }
    return IM_COL32(r, g, b, a);
}

PyObject* NativeUiCombo(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 3) return p_PyUnicode_FromString("");
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    std::string chosen = PyToStr(p_PyTuple_GetItem(args, 1));
    const std::string rawOpts = PyToStr(p_PyTuple_GetItem(args, 2));
    std::vector<std::string> opts;
    std::istringstream iss(rawOpts);
    std::string opt;
    while (std::getline(iss, opt)) {
        if (!opt.empty()) opts.push_back(opt);
    }
    if (ImGui::BeginCombo(label.c_str(), chosen.c_str())) {
        for (const std::string& o : opts) {
            const bool selected = (o == chosen);
            if (ImGui::Selectable(o.c_str(), selected)) chosen = o;
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    RecordWidget("combo", label);
    return p_PyUnicode_FromString(chosen.c_str());
}

PyObject* NativeUiLine(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 6) return IncNone();
    const float x1 = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0)));
    const float y1 = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const float x2 = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    const float y2 = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3)));
    const unsigned int col = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 4)));
    const float width = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 5)));
    ImGui::GetWindowDrawList()->AddLine(ImVec2(x1, y1), ImVec2(x2, y2), col, width);
    return IncNone();
}

PyObject* NativeUiRect(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 7) return IncNone();
    const float x = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0)));
    const float y = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const float w = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    const float h = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3)));
    const unsigned int col = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 4)));
    const float border = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 5)));
    const float corner = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 6)));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (border > 0.0f) dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), col, corner, 0, border);
    else dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), col, corner);
    return IncNone();
}

PyObject* NativeUiCircle(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 5) return IncNone();
    const float x = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0)));
    const float y = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const float r = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    const unsigned int col = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 3)));
    const float border = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 4)));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (border > 0.0f) dl->AddCircle(ImVec2(x, y), r, col, 0, border);
    else dl->AddCircleFilled(ImVec2(x, y), r, col);
    return IncNone();
}

PyObject* NativeUiTextAt(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 4) return IncNone();
    const float x = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0)));
    const float y = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const std::string text = PyToStr(p_PyTuple_GetItem(args, 2));
    const unsigned int col = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 3)));
    ImGui::GetWindowDrawList()->AddText(ImVec2(x, y), col, text.c_str());
    return IncNone();
}

PyObject* NativeUiBeginChild(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 3) return IncNone();
    const std::string name = PyToStr(p_PyTuple_GetItem(args, 0));
    const float w = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const float h = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    const bool border = p_PyTuple_Size(args) >= 4 ? (p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 3)) != 0) : true;
    ImGui::BeginChild(name.c_str(), ImVec2(w, h), border ? ImGuiChildFlags_Borders : ImGuiChildFlags_None);
    return IncNone();
}

PyObject* NativeUiEndChild(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::EndChild();
    return IncNone();
}

PyObject* NativeUiHovered(PyObject*, PyObject*) {
    return p_PyBool_FromLong((g_inPanel && ImGui::IsItemHovered()) ? 1 : 0);
}

PyObject* NativeUiClicked(PyObject*, PyObject*) {
    return p_PyBool_FromLong((g_inPanel && ImGui::IsItemClicked()) ? 1 : 0);
}

PyObject* NativeUiArea(PyObject*, PyObject*) {
    const ImVec2 pos = g_inPanel ? ImGui::GetCursorScreenPos() : ImVec2(0, 0);
    const ImVec2 avail = g_inPanel ? ImGui::GetContentRegionAvail() : ImGui::GetIO().DisplaySize;
    return p_PyUnicode_FromString(Json::array({pos.x, pos.y, avail.x, avail.y}).dump().c_str());
}

PyObject* NativeUiMouse(PyObject*, PyObject*) {
    const ImVec2 m = ImGui::GetIO().MousePos;
    return p_PyUnicode_FromString(Json::array({m.x, m.y}).dump().c_str());
}

PyObject* NativeUiTextSize(PyObject*, PyObject* args) {
    const std::string t = p_PyTuple_Size(args) >= 1 ? PyToStr(p_PyTuple_GetItem(args, 0)) : "";
    const ImVec2 sz = ImGui::CalcTextSize(t.c_str());
    return p_PyUnicode_FromString(Json::array({sz.x, sz.y}).dump().c_str());
}

PyObject* NativeUiTriangle(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 8) return IncNone();
    const ImVec2 p1(static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0))),
                    static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1))));
    const ImVec2 p2(static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2))),
                    static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3))));
    const ImVec2 p3(static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 4))),
                    static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 5))));
    const unsigned int col = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 6)));
    const float border = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 7)));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (border > 0.0f) dl->AddTriangle(p1, p2, p3, col, border);
    else dl->AddTriangleFilled(p1, p2, p3, col);
    return IncNone();
}

PyObject* NativeUiBezier(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 10) return IncNone();
    const ImVec2 p1(static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0))),
                    static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1))));
    const ImVec2 p2(static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2))),
                    static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3))));
    const ImVec2 p3(static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 4))),
                    static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 5))));
    const ImVec2 p4(static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 6))),
                    static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 7))));
    const unsigned int col = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 8)));
    const float width = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 9)));
    ImGui::GetWindowDrawList()->AddBezierCubic(p1, p2, p3, p4, col, width);
    return IncNone();
}

PyObject* NativeUiPlot(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 4) return IncNone();
    const std::string kind = PyToStr(p_PyTuple_GetItem(args, 0));
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 1));
    const std::string rawVals = PyToStr(p_PyTuple_GetItem(args, 2));
    const float height = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3)));
    std::vector<float> vals;
    try {
        const Json arr = Json::parse(rawVals);
        if (arr.is_array()) {
            for (const Json& v : arr) {
                if (v.is_number()) vals.push_back(v.get<float>());
            }
        }
    } catch (...) {}
    if (!vals.empty()) {
        if (kind == "bar") ImGui::PlotHistogram(label.c_str(), vals.data(), static_cast<int>(vals.size()), 0, nullptr, FLT_MAX, FLT_MAX, ImVec2(0, height));
        else ImGui::PlotLines(label.c_str(), vals.data(), static_cast<int>(vals.size()), 0, nullptr, FLT_MAX, FLT_MAX, ImVec2(0, height));
    }
    return IncNone();
}

PyObject* NativeUiTable(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 3) return IncNone();
    const std::string id = PyToStr(p_PyTuple_GetItem(args, 0));
    const std::string rawHeaders = PyToStr(p_PyTuple_GetItem(args, 1));
    const std::string rawRows = PyToStr(p_PyTuple_GetItem(args, 2));
    try {
        const Json headers = Json::parse(rawHeaders);
        const Json rows = Json::parse(rawRows);
        if (!headers.is_array() || headers.empty()) return IncNone();
        const int cols = static_cast<int>(headers.size());
        if (ImGui::BeginTable(id.c_str(), cols, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable)) {
            for (const Json& h : headers) ImGui::TableSetupColumn(h.is_string() ? h.get<std::string>().c_str() : "");
            ImGui::TableHeadersRow();
            if (rows.is_array()) {
                for (const Json& r : rows) {
                    if (!r.is_array()) continue;
                    ImGui::TableNextRow();
                    for (int c = 0; c < cols && static_cast<size_t>(c) < r.size(); ++c) {
                        ImGui::TableSetColumnIndex(c);
                        ImGui::TextUnformatted(r[static_cast<size_t>(c)].is_string() ? r[static_cast<size_t>(c)].get<std::string>().c_str() : r[static_cast<size_t>(c)].dump().c_str());
                    }
                }
            }
            ImGui::EndTable();
        }
    } catch (...) {}
    return IncNone();
}

PyObject* NativeUiBeginTabs(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return p_PyBool_FromLong(0);
    return p_PyBool_FromLong(ImGui::BeginTabBar(PyToStr(p_PyTuple_GetItem(args, 0)).c_str()) ? 1 : 0);
}

PyObject* NativeUiEndTabs(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::EndTabBar();
    return IncNone();
}

PyObject* NativeUiBeginTab(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return p_PyBool_FromLong(0);
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    const bool open = ImGui::BeginTabItem(label.c_str());
    RecordWidget("tab", label);
    return p_PyBool_FromLong(open ? 1 : 0);
}

PyObject* NativeUiEndTab(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::EndTabItem();
    return IncNone();
}

PyObject* NativeUiImage(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 3) return IncNone();
    const std::string path = PyToStr(p_PyTuple_GetItem(args, 0));
    float w = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    float h = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    int tw = 0, th = 0;
    const uintptr_t tex = LoadGpuTexture(path, tw, th);
    if (tex != 0 && tw > 0 && th > 0) {
        if (w <= 0.0f && h <= 0.0f) {
            w = static_cast<float>(tw);
            h = static_cast<float>(th);
        } else if (w <= 0.0f) {
            w = h * (static_cast<float>(tw) / static_cast<float>(th));
        } else if (h <= 0.0f) {
            h = w * (static_cast<float>(th) / static_cast<float>(tw));
        }
        ImGui::Image(static_cast<ImTextureID>(tex), ImVec2(w, h));
    } else {
        ImGui::TextDisabled("[image not found: %s]", path.c_str());
    }
    return IncNone();
}

PyObject* NativeUiViewport3D(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 4) return p_PyUnicode_FromString("{}");
    const std::string id = PyToStr(p_PyTuple_GetItem(args, 0));
    const float w = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const float h = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    const std::string rawScene = PyToStr(p_PyTuple_GetItem(args, 3));
    Json scene = Json::object();
    try {
        if (!rawScene.empty()) scene = Json::parse(rawScene);
    } catch (...) {
        // Keep empty scene on invalid JSON
    }
    const Json res = DrawViewport3D(id, w, h, scene);
    return p_PyUnicode_FromString(res.dump().c_str());
}

PyObject* NativeUiTextColored(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 2) return IncNone();
    const std::string text = PyToStr(p_PyTuple_GetItem(args, 0));
    const ImVec4 col = ImGui::ColorConvertU32ToFloat4(ParseModColor(PyToStr(p_PyTuple_GetItem(args, 1))));
    ImGui::TextColored(col, "%s", text.c_str());
    return IncNone();
}

PyObject* NativeUiSelectable(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 2) return p_PyBool_FromLong(0);
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    const bool selected = p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 1)) != 0;
    const float w = p_PyTuple_Size(args) >= 3 ? static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2))) : 0.0f;
    const float h = p_PyTuple_Size(args) >= 4 ? static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3))) : 0.0f;
    const bool pressed = ImGui::Selectable(label.c_str(), selected, ImGuiSelectableFlags_None, ImVec2(w, h));
    RecordWidget("selectable", label);
    return p_PyBool_FromLong(pressed ? 1 : 0);
}

PyObject* NativeUiCursorScreenPos(PyObject*, PyObject*) {
    if (!g_inPanel) {
        PyObject* tup = p_PyTuple_New(2);
        p_PyTuple_SetItem(tup, 0, p_PyFloat_FromDouble(0.0));
        p_PyTuple_SetItem(tup, 1, p_PyFloat_FromDouble(0.0));
        return tup;
    }
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    PyObject* tup = p_PyTuple_New(2);
    p_PyTuple_SetItem(tup, 0, p_PyFloat_FromDouble(static_cast<double>(pos.x)));
    p_PyTuple_SetItem(tup, 1, p_PyFloat_FromDouble(static_cast<double>(pos.y)));
    return tup;
}

PyObject* NativeUiAvailSize(PyObject*, PyObject*) {
    if (!g_inPanel) {
        PyObject* tup = p_PyTuple_New(2);
        p_PyTuple_SetItem(tup, 0, p_PyFloat_FromDouble(0.0));
        p_PyTuple_SetItem(tup, 1, p_PyFloat_FromDouble(0.0));
        return tup;
    }
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    PyObject* tup = p_PyTuple_New(2);
    p_PyTuple_SetItem(tup, 0, p_PyFloat_FromDouble(static_cast<double>(avail.x)));
    p_PyTuple_SetItem(tup, 1, p_PyFloat_FromDouble(static_cast<double>(avail.y)));
    return tup;
}

PyObject* NativeUiDummy(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 2) return IncNone();
    const float w = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0)));
    const float h = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    ImGui::Dummy(ImVec2(w, h));
    return IncNone();
}

PyObject* NativeUiIsItemHovered(PyObject*, PyObject*) {
    if (!g_inPanel) return p_PyBool_FromLong(0);
    return p_PyBool_FromLong(ImGui::IsItemHovered() ? 1 : 0);
}

PyObject* NativeUiTooltip(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return IncNone();
    const std::string text = PyToStr(p_PyTuple_GetItem(args, 0));
    if (!text.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::SetTooltip("%s", text.c_str());
    }
    return IncNone();
}

int ParseStyleColorTarget(const std::string& name) {
    if (name == "text") return ImGuiCol_Text;
    if (name == "text_disabled") return ImGuiCol_TextDisabled;
    if (name == "bg") return ImGuiCol_WindowBg;
    if (name == "child_bg") return ImGuiCol_ChildBg;
    if (name == "border") return ImGuiCol_Border;
    if (name == "button") return ImGuiCol_Button;
    if (name == "button_hovered") return ImGuiCol_ButtonHovered;
    if (name == "button_active") return ImGuiCol_ButtonActive;
    if (name == "header") return ImGuiCol_Header;
    if (name == "header_hovered") return ImGuiCol_HeaderHovered;
    if (name == "header_active") return ImGuiCol_HeaderActive;
    if (name == "frame_bg") return ImGuiCol_FrameBg;
    return -1;
}

PyObject* NativeUiPushColor(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 2) return p_PyBool_FromLong(0);
    const int idx = ParseStyleColorTarget(PyToStr(p_PyTuple_GetItem(args, 0)));
    if (idx < 0) return p_PyBool_FromLong(0);
    const unsigned int col = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 1)));
    ImGui::PushStyleColor(idx, col);
    return p_PyBool_FromLong(1);
}

PyObject* NativeUiPopColor(PyObject*, PyObject* args) {
    if (!g_inPanel) return IncNone();
    const int count = p_PyTuple_Size(args) >= 1 ? static_cast<int>(p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 0))) : 1;
    if (count > 0) ImGui::PopStyleColor(count);
    return IncNone();
}

PyObject* NativeUiCodeView(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 6) return IncNone();
    const std::string id = PyToStr(p_PyTuple_GetItem(args, 0));
    const std::string code = PyToStr(p_PyTuple_GetItem(args, 1));
    const std::string lang = PyToStr(p_PyTuple_GetItem(args, 2));
    const float w = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3)));
    const float h = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 4)));
    const int activeLine = static_cast<int>(p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 5)));
    DrawCodeView(id, code, lang, w, h, activeLine);
    return IncNone();
}

PyObject* NativeUiDiffView(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 4) return IncNone();
    const std::string id = PyToStr(p_PyTuple_GetItem(args, 0));
    const std::string diffText = PyToStr(p_PyTuple_GetItem(args, 1));
    const float w = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    const float h = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3)));
    DrawDiffView(id, diffText, w, h);
    return IncNone();
}

PyObject* NativeUiCodeEditor(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 4) {
        PyObject* tup = p_PyTuple_New(2);
        p_PyTuple_SetItem(tup, 0, p_PyUnicode_FromString(""));
        p_PyTuple_SetItem(tup, 1, p_PyBool_FromLong(0));
        return tup;
    }
    const std::string id = PyToStr(p_PyTuple_GetItem(args, 0));
    std::string text = PyToStr(p_PyTuple_GetItem(args, 1));
    const float w = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    const float h = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3)));

    ImFont* mono = GetFonts().mono;
    if (mono) ImGui::PushFont(mono);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(20, 21, 23, 255));
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(212, 216, 224, 255));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f, 8.0f));
    const ImGuiInputTextFlags flags = ImGuiInputTextFlags_AllowTabInput;
    const bool changed = ImGui::InputTextMultiline(id.c_str(), &text, ImVec2(w, h), flags);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    if (mono) ImGui::PopFont();

    PyObject* tup = p_PyTuple_New(2);
    p_PyTuple_SetItem(tup, 0, p_PyUnicode_FromString(text.c_str()));
    p_PyTuple_SetItem(tup, 1, p_PyBool_FromLong(changed ? 1 : 0));
    return tup;
}

// ─── Extended UI layout, popups, inputs, interactivity & style ──────────────

PyObject* NativeUiBeginGroup(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::BeginGroup();
    return IncNone();
}

PyObject* NativeUiEndGroup(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::EndGroup();
    return IncNone();
}

PyObject* NativeUiColumns(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return IncNone();
    const int count = std::max(1, static_cast<int>(p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 0))));
    const std::string id = p_PyTuple_Size(args) >= 2 ? PyToStr(p_PyTuple_GetItem(args, 1)) : "";
    const bool border = p_PyTuple_Size(args) >= 3 ? (p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 2)) != 0) : true;
    ImGui::Columns(count, id.empty() ? nullptr : id.c_str(), border);
    return IncNone();
}

PyObject* NativeUiNextColumn(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::NextColumn();
    return IncNone();
}

PyObject* NativeUiSpacing(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::Spacing();
    return IncNone();
}

PyObject* NativeUiIndent(PyObject*, PyObject* args) {
    if (!g_inPanel) return IncNone();
    const float w = p_PyTuple_Size(args) >= 1 ? static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0))) : 0.0f;
    ImGui::Indent(w);
    return IncNone();
}

PyObject* NativeUiUnindent(PyObject*, PyObject* args) {
    if (!g_inPanel) return IncNone();
    const float w = p_PyTuple_Size(args) >= 1 ? static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0))) : 0.0f;
    ImGui::Unindent(w);
    return IncNone();
}

PyObject* NativeUiAlignText(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::AlignTextToFramePadding();
    return IncNone();
}

PyObject* NativeUiCollapsingHeader(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return p_PyBool_FromLong(0);
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    const bool defaultOpen = p_PyTuple_Size(args) >= 2 ? (p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 1)) != 0) : false;
    const ImGuiTreeNodeFlags flags = defaultOpen ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None;
    return p_PyBool_FromLong(ImGui::CollapsingHeader(label.c_str(), flags) ? 1 : 0);
}

PyObject* NativeUiTreeNode(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return p_PyBool_FromLong(0);
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    const bool defaultOpen = p_PyTuple_Size(args) >= 2 ? (p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 1)) != 0) : false;
    const bool leaf = p_PyTuple_Size(args) >= 3 ? (p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 2)) != 0) : false;
    const bool selected = p_PyTuple_Size(args) >= 4 ? (p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 3)) != 0) : false;
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (defaultOpen) flags |= ImGuiTreeNodeFlags_DefaultOpen;
    if (leaf) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (selected) flags |= ImGuiTreeNodeFlags_Selected;
    const bool open = ImGui::TreeNodeEx(label.c_str(), flags);
    if (leaf) return p_PyBool_FromLong(0);
    return p_PyBool_FromLong(open ? 1 : 0);
}

PyObject* NativeUiTreePop(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::TreePop();
    return IncNone();
}

PyObject* NativeUiBeginDisabled(PyObject*, PyObject* args) {
    if (!g_inPanel) return IncNone();
    const bool cond = p_PyTuple_Size(args) >= 1 ? (p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 0)) != 0) : true;
    ImGui::BeginDisabled(cond);
    return IncNone();
}

PyObject* NativeUiEndDisabled(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::EndDisabled();
    return IncNone();
}

PyObject* NativeUiOpenPopup(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return IncNone();
    const std::string id = PyToStr(p_PyTuple_GetItem(args, 0));
    ImGui::OpenPopup(id.c_str());
    return IncNone();
}

PyObject* NativeUiClosePopup(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::CloseCurrentPopup();
    return IncNone();
}

PyObject* NativeUiBeginPopup(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return p_PyBool_FromLong(0);
    const std::string id = PyToStr(p_PyTuple_GetItem(args, 0));
    return p_PyBool_FromLong(ImGui::BeginPopup(id.c_str()) ? 1 : 0);
}

PyObject* NativeUiBeginContextMenu(PyObject*, PyObject* args) {
    if (!g_inPanel) return p_PyBool_FromLong(0);
    const std::string id = p_PyTuple_Size(args) >= 1 ? PyToStr(p_PyTuple_GetItem(args, 0)) : "";
    return p_PyBool_FromLong(ImGui::BeginPopupContextItem(id.empty() ? nullptr : id.c_str()) ? 1 : 0);
}

PyObject* NativeUiBeginModal(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return p_PyBool_FromLong(0);
    const std::string title = PyToStr(p_PyTuple_GetItem(args, 0));
    const bool hasClose = p_PyTuple_Size(args) >= 2 ? (p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 1)) != 0) : false;
    bool open = true;
    const bool shown = ImGui::BeginPopupModal(title.c_str(), hasClose ? &open : nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    if (shown && hasClose && !open) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return p_PyBool_FromLong(0);
    }
    return p_PyBool_FromLong(shown ? 1 : 0);
}

PyObject* NativeUiEndPopup(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::EndPopup();
    return IncNone();
}

PyObject* NativeUiMenuItem(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return p_PyBool_FromLong(0);
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    const std::string shortcut = p_PyTuple_Size(args) >= 2 ? PyToStr(p_PyTuple_GetItem(args, 1)) : "";
    const bool selected = p_PyTuple_Size(args) >= 3 ? (p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 2)) != 0) : false;
    const bool enabled = p_PyTuple_Size(args) >= 4 ? (p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 3)) != 0) : true;
    return p_PyBool_FromLong(ImGui::MenuItem(label.c_str(), shortcut.empty() ? nullptr : shortcut.c_str(), selected, enabled) ? 1 : 0);
}

PyObject* NativeUiInputMultiline(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 2) return p_PyUnicode_FromString("");
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    std::string text = PyToStr(p_PyTuple_GetItem(args, 1));
    const float w = p_PyTuple_Size(args) >= 3 ? static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2))) : 0.0f;
    const float h = p_PyTuple_Size(args) >= 4 ? static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3))) : 100.0f;
    ImGui::InputTextMultiline(label.c_str(), &text, ImVec2(w, h));
    return p_PyUnicode_FromString(text.c_str());
}

PyObject* NativeUiInputInt(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 2) return p_PyLong_FromLongLong(0);
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    int val = static_cast<int>(p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 1)));
    const int step = p_PyTuple_Size(args) >= 3 ? static_cast<int>(p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 2))) : 1;
    ImGui::InputInt(label.c_str(), &val, step);
    return p_PyLong_FromLongLong(static_cast<long long>(val));
}

PyObject* NativeUiInputFloat(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 2) return p_PyFloat_FromDouble(0.0);
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    float val = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const float step = p_PyTuple_Size(args) >= 3 ? static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2))) : 0.0f;
    ImGui::InputFloat(label.c_str(), &val, step);
    return p_PyFloat_FromDouble(static_cast<double>(val));
}

PyObject* NativeUiSliderInt(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 4) return p_PyLong_FromLongLong(0);
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    int val = static_cast<int>(p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 1)));
    const int minV = static_cast<int>(p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 2)));
    const int maxV = static_cast<int>(p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 3)));
    ImGui::SliderInt(label.c_str(), &val, minV, maxV);
    return p_PyLong_FromLongLong(static_cast<long long>(val));
}

PyObject* NativeUiDragFloat(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 2) return p_PyFloat_FromDouble(0.0);
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    float val = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const float speed = p_PyTuple_Size(args) >= 3 ? static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2))) : 0.1f;
    const float minV = p_PyTuple_Size(args) >= 4 ? static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3))) : 0.0f;
    const float maxV = p_PyTuple_Size(args) >= 5 ? static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 4))) : 0.0f;
    ImGui::DragFloat(label.c_str(), &val, speed, minV, maxV);
    return p_PyFloat_FromDouble(static_cast<double>(val));
}

PyObject* NativeUiColorEdit(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 2) return p_PyUnicode_FromString("#ffffff");
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    const std::string hex = PyToStr(p_PyTuple_GetItem(args, 1));
    const bool hasAlpha = (hex.size() == 9 && hex[0] == '#');
    ImVec4 col = ImGui::ColorConvertU32ToFloat4(ParseModColor(hex));
    float arr[4] = {col.x, col.y, col.z, col.w};
    if (hasAlpha) {
        ImGui::ColorEdit4(label.c_str(), arr);
    } else {
        ImGui::ColorEdit3(label.c_str(), arr);
    }
    char out[12] = {};
    const auto toByte = [](float v) { return static_cast<unsigned int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    if (hasAlpha) {
        std::snprintf(out, sizeof(out), "#%02x%02x%02x%02x", toByte(arr[0]), toByte(arr[1]), toByte(arr[2]), toByte(arr[3]));
    } else {
        std::snprintf(out, sizeof(out), "#%02x%02x%02x", toByte(arr[0]), toByte(arr[1]), toByte(arr[2]));
    }
    return p_PyUnicode_FromString(out);
}

PyObject* NativeUiRadioButton(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 2) return p_PyBool_FromLong(0);
    const std::string label = PyToStr(p_PyTuple_GetItem(args, 0));
    const bool active = p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 1)) != 0;
    return p_PyBool_FromLong(ImGui::RadioButton(label.c_str(), active) ? 1 : 0);
}

PyObject* NativeUiInvisibleButton(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 3) return p_PyBool_FromLong(0);
    const std::string id = PyToStr(p_PyTuple_GetItem(args, 0));
    const float w = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const float h = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    return p_PyBool_FromLong(ImGui::InvisibleButton(id.c_str(), ImVec2(w, h)) ? 1 : 0);
}

PyObject* NativeUiMouseDown(PyObject*, PyObject* args) {
    const int btn = p_PyTuple_Size(args) >= 1 ? static_cast<int>(p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 0))) : 0;
    return p_PyBool_FromLong(ImGui::IsMouseDown(std::clamp(btn, 0, 4)) ? 1 : 0);
}

PyObject* NativeUiMouseClicked(PyObject*, PyObject* args) {
    const int btn = p_PyTuple_Size(args) >= 1 ? static_cast<int>(p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 0))) : 0;
    return p_PyBool_FromLong(ImGui::IsMouseClicked(std::clamp(btn, 0, 4)) ? 1 : 0);
}

PyObject* NativeUiMouseWheel(PyObject*, PyObject*) {
    return p_PyFloat_FromDouble(static_cast<double>(ImGui::GetIO().MouseWheel));
}

ImGuiKey ParseModKey(const std::string& name) {
    if (name == "enter" || name == "return") return ImGuiKey_Enter;
    if (name == "escape" || name == "esc") return ImGuiKey_Escape;
    if (name == "tab") return ImGuiKey_Tab;
    if (name == "space") return ImGuiKey_Space;
    if (name == "backspace") return ImGuiKey_Backspace;
    if (name == "delete" || name == "del") return ImGuiKey_Delete;
    if (name == "up") return ImGuiKey_UpArrow;
    if (name == "down") return ImGuiKey_DownArrow;
    if (name == "left") return ImGuiKey_LeftArrow;
    if (name == "right") return ImGuiKey_RightArrow;
    if (name == "home") return ImGuiKey_Home;
    if (name == "end") return ImGuiKey_End;
    if (name == "page_up") return ImGuiKey_PageUp;
    if (name == "page_down") return ImGuiKey_PageDown;
    if (name.size() == 1) {
        const char c = name[0];
        if (c >= 'a' && c <= 'z') return static_cast<ImGuiKey>(ImGuiKey_A + (c - 'a'));
        if (c >= 'A' && c <= 'Z') return static_cast<ImGuiKey>(ImGuiKey_A + (c - 'A'));
        if (c >= '0' && c <= '9') return static_cast<ImGuiKey>(ImGuiKey_0 + (c - '0'));
    }
    return ImGuiKey_None;
}

PyObject* NativeUiKeyPressed(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return p_PyBool_FromLong(0);
    std::string raw = PyToStr(p_PyTuple_GetItem(args, 0));
    std::transform(raw.begin(), raw.end(), raw.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    bool needCtrl = false, needShift = false, needAlt = false;
    while (true) {
        if (raw.starts_with("ctrl+")) { needCtrl = true; raw.erase(0, 5); }
        else if (raw.starts_with("shift+")) { needShift = true; raw.erase(0, 6); }
        else if (raw.starts_with("alt+")) { needAlt = true; raw.erase(0, 4); }
        else break;
    }
    const ImGuiKey key = ParseModKey(raw);
    if (key == ImGuiKey_None) return p_PyBool_FromLong(0);
    const ImGuiIO& io = ImGui::GetIO();
    if (needCtrl && !io.KeyCtrl) return p_PyBool_FromLong(0);
    if (needShift && !io.KeyShift) return p_PyBool_FromLong(0);
    if (needAlt && !io.KeyAlt) return p_PyBool_FromLong(0);
    return p_PyBool_FromLong(ImGui::IsKeyPressed(key) ? 1 : 0);
}

PyObject* NativeUiPushStyleVar(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 2) return p_PyBool_FromLong(0);
    const std::string name = PyToStr(p_PyTuple_GetItem(args, 0));
    const float v1 = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const bool hasV2 = p_PyTuple_Size(args) >= 3 && p_PyTuple_GetItem(args, 2) != p_None;
    const float v2 = hasV2 ? static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2))) : v1;
    if (name == "window_padding") { ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(v1, v2)); return p_PyBool_FromLong(1); }
    if (name == "frame_padding") { ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(v1, v2)); return p_PyBool_FromLong(1); }
    if (name == "item_spacing") { ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(v1, v2)); return p_PyBool_FromLong(1); }
    if (name == "window_rounding") { ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, v1); return p_PyBool_FromLong(1); }
    if (name == "frame_rounding") { ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, v1); return p_PyBool_FromLong(1); }
    if (name == "child_rounding") { ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, v1); return p_PyBool_FromLong(1); }
    if (name == "popup_rounding") { ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, v1); return p_PyBool_FromLong(1); }
    if (name == "grab_rounding") { ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, v1); return p_PyBool_FromLong(1); }
    if (name == "tab_rounding") { ImGui::PushStyleVar(ImGuiStyleVar_TabRounding, v1); return p_PyBool_FromLong(1); }
    if (name == "frame_border") { ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, v1); return p_PyBool_FromLong(1); }
    if (name == "child_border") { ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, v1); return p_PyBool_FromLong(1); }
    if (name == "window_border") { ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, v1); return p_PyBool_FromLong(1); }
    return p_PyBool_FromLong(0);
}

PyObject* NativeUiPopStyleVar(PyObject*, PyObject* args) {
    if (!g_inPanel) return IncNone();
    const int count = p_PyTuple_Size(args) >= 1 ? static_cast<int>(p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 0))) : 1;
    if (count > 0) ImGui::PopStyleVar(count);
    return IncNone();
}

PyObject* NativeUiPushFont(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return p_PyBool_FromLong(0);
    const std::string kind = PyToStr(p_PyTuple_GetItem(args, 0));
    const float size = p_PyTuple_Size(args) >= 2 ? static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1))) : 0.0f;
    const UiFonts& f = GetFonts();
    ImFont* chosen = nullptr;
    if (kind == "mono") chosen = f.mono;
    else if (kind == "bold") chosen = f.bold;
    else if (kind == "regular") chosen = f.regular;
    if (!chosen && size <= 0.0f) return p_PyBool_FromLong(0);
    ImGui::PushFont(chosen, size > 0.0f ? size : 0.0f);
    return p_PyBool_FromLong(1);
}

PyObject* NativeUiDragDropSource(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 2) return p_PyBool_FromLong(0);
    const std::string tag = PyToStr(p_PyTuple_GetItem(args, 0));
    const std::string payload = PyToStr(p_PyTuple_GetItem(args, 1));
    const std::string preview = p_PyTuple_Size(args) >= 3 ? PyToStr(p_PyTuple_GetItem(args, 2)) : payload;
    if (tag.empty()) return p_PyBool_FromLong(0);
    bool active = false;
    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
        ImGui::SetDragDropPayload(tag.c_str(), payload.c_str(), payload.size() + 1);
        ImGui::TextUnformatted(preview.c_str());
        ImGui::EndDragDropSource();
        active = true;
    }
    return p_PyBool_FromLong(active ? 1 : 0);
}

PyObject* NativeUiDragDropTarget(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return IncNone();
    const std::string tag = PyToStr(p_PyTuple_GetItem(args, 0));
    if (tag.empty()) return IncNone();
    PyObject* result = nullptr;
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(tag.c_str())) {
            if (p->Data && p->DataSize > 0) {
                result = p_PyUnicode_FromString(static_cast<const char*>(p->Data));
            }
        }
        ImGui::EndDragDropTarget();
    }
    return result ? result : IncNone();
}

// ─── Extended 2D primitives & clip rect ─────────────────────────────────────

std::vector<ImVec2> ParsePointsJson(const std::string& raw) {
    std::vector<ImVec2> pts;
    try {
        const Json arr = Json::parse(raw);
        if (arr.is_array()) {
            for (const Json& p : arr) {
                if (p.is_array() && p.size() >= 2 && p[0].is_number() && p[1].is_number()) {
                    pts.emplace_back(p[0].get<float>(), p[1].get<float>());
                }
            }
        }
    } catch (...) {}
    return pts;
}

PyObject* NativeUiPolyline(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 4) return IncNone();
    const std::vector<ImVec2> pts = ParsePointsJson(PyToStr(p_PyTuple_GetItem(args, 0)));
    if (pts.size() < 2) return IncNone();
    const unsigned int col = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 1)));
    const float width = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    const bool closed = p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 3)) != 0;
    ImGui::GetWindowDrawList()->AddPolyline(pts.data(), static_cast<int>(pts.size()), col, closed ? ImDrawFlags_Closed : ImDrawFlags_None, width);
    return IncNone();
}

PyObject* NativeUiPolygon(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 3) return IncNone();
    const std::vector<ImVec2> pts = ParsePointsJson(PyToStr(p_PyTuple_GetItem(args, 0)));
    if (pts.size() < 3) return IncNone();
    const unsigned int col = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 1)));
    const float border = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (border > 0.0f) dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), col, ImDrawFlags_Closed, border);
    else dl->AddConvexPolyFilled(pts.data(), static_cast<int>(pts.size()), col);
    return IncNone();
}

PyObject* NativeUiEllipse(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 6) return IncNone();
    const float x = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0)));
    const float y = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const float rx = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    const float ry = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3)));
    const unsigned int col = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 4)));
    const float border = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 5)));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (border > 0.0f) dl->AddEllipse(ImVec2(x, y), ImVec2(rx, ry), col, 0.0f, 0, border);
    else dl->AddEllipseFilled(ImVec2(x, y), ImVec2(rx, ry), col, 0.0f, 0);
    return IncNone();
}

PyObject* NativeUiArc(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 8) return IncNone();
    const float x = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0)));
    const float y = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const float r = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    const float a0 = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3)));
    const float a1 = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 4)));
    const unsigned int col = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 5)));
    const float width = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 6)));
    const int segments = std::max(3, static_cast<int>(p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 7))));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PathArcTo(ImVec2(x, y), r, a0, a1, segments);
    dl->PathStroke(col, ImDrawFlags_None, width);
    return IncNone();
}

PyObject* NativeUiPie(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 8) return IncNone();
    const float x = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0)));
    const float y = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const float r = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    const float a0 = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3)));
    const float a1 = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 4)));
    const unsigned int col = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 5)));
    const float border = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 6)));
    const int segments = std::max(3, static_cast<int>(p_PyLong_AsLongLong(p_PyTuple_GetItem(args, 7))));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PathLineTo(ImVec2(x, y));
    dl->PathArcTo(ImVec2(x, y), r, a0, a1, segments);
    if (border > 0.0f) dl->PathStroke(col, ImDrawFlags_Closed, border);
    else dl->PathFillConvex(col);
    return IncNone();
}

PyObject* NativeUiRectGradient(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 8) return IncNone();
    const float x = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0)));
    const float y = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const float w = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    const float h = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3)));
    const unsigned int cTL = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 4)));
    const unsigned int cTR = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 5)));
    const unsigned int cBR = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 6)));
    const unsigned int cBL = ParseModColor(PyToStr(p_PyTuple_GetItem(args, 7)));
    ImGui::GetWindowDrawList()->AddRectFilledMultiColor(ImVec2(x, y), ImVec2(x + w, y + h), cTL, cTR, cBR, cBL);
    return IncNone();
}

PyObject* NativeUiPushClip(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 4) return IncNone();
    const float x = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 0)));
    const float y = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 1)));
    const float w = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 2)));
    const float h = static_cast<float>(p_PyFloat_AsDouble(p_PyTuple_GetItem(args, 3)));
    ImGui::GetWindowDrawList()->PushClipRect(ImVec2(x, y), ImVec2(x + w, y + h), true);
    return IncNone();
}

PyObject* NativeUiPopClip(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::GetWindowDrawList()->PopClipRect();
    return IncNone();
}

PyObject* NativeUiPopFont(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::PopFont();
    return IncNone();
}

PyObject* NativeUiPushId(PyObject*, PyObject* args) {
    if (!g_inPanel || p_PyTuple_Size(args) < 1) return IncNone();
    const std::string id = PyToStr(p_PyTuple_GetItem(args, 0));
    ImGui::PushID(id.c_str());
    return IncNone();
}

PyObject* NativeUiPopId(PyObject*, PyObject*) {
    if (g_inPanel) ImGui::PopID();
    return IncNone();
}

PyMethodDef g_nativeMethods[] = {
    {"panel", NativePanel, kPyMethVarArgs, nullptr},
    {"command", NativeCommand, kPyMethVarArgs, nullptr},
    {"on", NativeOn, kPyMethVarArgs, nullptr},
    {"setting", NativeSetting, kPyMethVarArgs, nullptr},
    {"get_setting", NativeGetSetting, kPyMethVarArgs, nullptr},
    {"log", NativeLog, kPyMethVarArgs, nullptr},
    {"call", NativeCall, kPyMethVarArgs, nullptr},
    {"ui_text", NativeUiText, kPyMethVarArgs, nullptr},
    {"ui_value", NativeUiValue, kPyMethVarArgs, nullptr},
    {"ui_button", NativeUiButton, kPyMethVarArgs, nullptr},
    {"ui_checkbox", NativeUiCheckbox, kPyMethVarArgs, nullptr},
    {"ui_slider", NativeUiSlider, kPyMethVarArgs, nullptr},
    {"ui_input", NativeUiInput, kPyMethVarArgs, nullptr},
    {"ui_combo", NativeUiCombo, kPyMethVarArgs, nullptr},
    {"ui_same_line", NativeUiSameLine, kPyMethVarArgs, nullptr},
    {"ui_separator", NativeUiSeparator, kPyMethVarArgs, nullptr},
    {"ui_progress", NativeUiProgress, kPyMethVarArgs, nullptr},
    {"ui_line", NativeUiLine, kPyMethVarArgs, nullptr},
    {"ui_rect", NativeUiRect, kPyMethVarArgs, nullptr},
    {"ui_circle", NativeUiCircle, kPyMethVarArgs, nullptr},
    {"ui_text_at", NativeUiTextAt, kPyMethVarArgs, nullptr},
    {"ui_image", NativeUiImage, kPyMethVarArgs, nullptr},
    {"ui_viewport_3d", NativeUiViewport3D, kPyMethVarArgs, nullptr},
    {"ui_text_colored", NativeUiTextColored, kPyMethVarArgs, nullptr},
    {"ui_selectable", NativeUiSelectable, kPyMethVarArgs, nullptr},
    {"ui_cursor_screen_pos", NativeUiCursorScreenPos, kPyMethVarArgs, nullptr},
    {"ui_avail_size", NativeUiAvailSize, kPyMethVarArgs, nullptr},
    {"ui_dummy", NativeUiDummy, kPyMethVarArgs, nullptr},
    {"ui_is_item_hovered", NativeUiIsItemHovered, kPyMethVarArgs, nullptr},
    {"ui_tooltip", NativeUiTooltip, kPyMethVarArgs, nullptr},
    {"ui_push_color", NativeUiPushColor, kPyMethVarArgs, nullptr},
    {"ui_pop_color", NativeUiPopColor, kPyMethVarArgs, nullptr},
    {"ui_code_view", NativeUiCodeView, kPyMethVarArgs, nullptr},
    {"ui_diff_view", NativeUiDiffView, kPyMethVarArgs, nullptr},
    {"ui_code_editor", NativeUiCodeEditor, kPyMethVarArgs, nullptr},
    {"ui_begin_child", NativeUiBeginChild, kPyMethVarArgs, nullptr},
    {"ui_end_child", NativeUiEndChild, kPyMethVarArgs, nullptr},
    {"ui_hovered", NativeUiHovered, kPyMethVarArgs, nullptr},
    {"ui_clicked", NativeUiClicked, kPyMethVarArgs, nullptr},
    {"ui_area", NativeUiArea, kPyMethVarArgs, nullptr},
    {"ui_mouse", NativeUiMouse, kPyMethVarArgs, nullptr},
    {"ui_text_size", NativeUiTextSize, kPyMethVarArgs, nullptr},
    {"ui_triangle", NativeUiTriangle, kPyMethVarArgs, nullptr},
    {"ui_bezier", NativeUiBezier, kPyMethVarArgs, nullptr},
    {"ui_plot", NativeUiPlot, kPyMethVarArgs, nullptr},
    {"ui_table", NativeUiTable, kPyMethVarArgs, nullptr},
    {"ui_begin_tabs", NativeUiBeginTabs, kPyMethVarArgs, nullptr},
    {"ui_end_tabs", NativeUiEndTabs, kPyMethVarArgs, nullptr},
    {"ui_begin_tab", NativeUiBeginTab, kPyMethVarArgs, nullptr},
    {"ui_end_tab", NativeUiEndTab, kPyMethVarArgs, nullptr},
    {"ui_begin_group", NativeUiBeginGroup, kPyMethVarArgs, nullptr},
    {"ui_end_group", NativeUiEndGroup, kPyMethVarArgs, nullptr},
    {"ui_columns", NativeUiColumns, kPyMethVarArgs, nullptr},
    {"ui_next_column", NativeUiNextColumn, kPyMethVarArgs, nullptr},
    {"ui_spacing", NativeUiSpacing, kPyMethVarArgs, nullptr},
    {"ui_indent", NativeUiIndent, kPyMethVarArgs, nullptr},
    {"ui_unindent", NativeUiUnindent, kPyMethVarArgs, nullptr},
    {"ui_align_text", NativeUiAlignText, kPyMethVarArgs, nullptr},
    {"ui_collapsing_header", NativeUiCollapsingHeader, kPyMethVarArgs, nullptr},
    {"ui_tree_node", NativeUiTreeNode, kPyMethVarArgs, nullptr},
    {"ui_tree_pop", NativeUiTreePop, kPyMethVarArgs, nullptr},
    {"ui_begin_disabled", NativeUiBeginDisabled, kPyMethVarArgs, nullptr},
    {"ui_end_disabled", NativeUiEndDisabled, kPyMethVarArgs, nullptr},
    {"ui_open_popup", NativeUiOpenPopup, kPyMethVarArgs, nullptr},
    {"ui_close_popup", NativeUiClosePopup, kPyMethVarArgs, nullptr},
    {"ui_begin_popup", NativeUiBeginPopup, kPyMethVarArgs, nullptr},
    {"ui_begin_context_menu", NativeUiBeginContextMenu, kPyMethVarArgs, nullptr},
    {"ui_begin_modal", NativeUiBeginModal, kPyMethVarArgs, nullptr},
    {"ui_end_popup", NativeUiEndPopup, kPyMethVarArgs, nullptr},
    {"ui_menu_item", NativeUiMenuItem, kPyMethVarArgs, nullptr},
    {"ui_input_multiline", NativeUiInputMultiline, kPyMethVarArgs, nullptr},
    {"ui_input_int", NativeUiInputInt, kPyMethVarArgs, nullptr},
    {"ui_input_float", NativeUiInputFloat, kPyMethVarArgs, nullptr},
    {"ui_slider_int", NativeUiSliderInt, kPyMethVarArgs, nullptr},
    {"ui_drag_float", NativeUiDragFloat, kPyMethVarArgs, nullptr},
    {"ui_color_edit", NativeUiColorEdit, kPyMethVarArgs, nullptr},
    {"ui_radio_button", NativeUiRadioButton, kPyMethVarArgs, nullptr},
    {"ui_invisible_button", NativeUiInvisibleButton, kPyMethVarArgs, nullptr},
    {"ui_mouse_down", NativeUiMouseDown, kPyMethVarArgs, nullptr},
    {"ui_mouse_clicked", NativeUiMouseClicked, kPyMethVarArgs, nullptr},
    {"ui_mouse_wheel", NativeUiMouseWheel, kPyMethVarArgs, nullptr},
    {"ui_key_pressed", NativeUiKeyPressed, kPyMethVarArgs, nullptr},
    {"ui_push_style_var", NativeUiPushStyleVar, kPyMethVarArgs, nullptr},
    {"ui_pop_style_var", NativeUiPopStyleVar, kPyMethVarArgs, nullptr},
    {"ui_push_font", NativeUiPushFont, kPyMethVarArgs, nullptr},
    {"ui_pop_font", NativeUiPopFont, kPyMethVarArgs, nullptr},
    {"ui_push_id", NativeUiPushId, kPyMethVarArgs, nullptr},
    {"ui_pop_id", NativeUiPopId, kPyMethVarArgs, nullptr},
    {"ui_drag_drop_source", NativeUiDragDropSource, kPyMethVarArgs, nullptr},
    {"ui_drag_drop_target", NativeUiDragDropTarget, kPyMethVarArgs, nullptr},
    {"ui_polyline", NativeUiPolyline, kPyMethVarArgs, nullptr},
    {"ui_polygon", NativeUiPolygon, kPyMethVarArgs, nullptr},
    {"ui_ellipse", NativeUiEllipse, kPyMethVarArgs, nullptr},
    {"ui_arc", NativeUiArc, kPyMethVarArgs, nullptr},
    {"ui_pie", NativeUiPie, kPyMethVarArgs, nullptr},
    {"ui_rect_gradient", NativeUiRectGradient, kPyMethVarArgs, nullptr},
    {"ui_push_clip", NativeUiPushClip, kPyMethVarArgs, nullptr},
    {"ui_pop_clip", NativeUiPopClip, kPyMethVarArgs, nullptr},
};

std::filesystem::path g_runtimeDir;

bool LoadLibrarySymbols(std::string& error) {
#if !defined(_WIN32)
    std::vector<std::string> candidates;
    if (!g_runtimeDir.empty()) {
        candidates.push_back((g_runtimeDir / "libpython3.14.dylib").string());
        candidates.push_back((g_runtimeDir / "libpython3.14.so.1.0").string());
        candidates.push_back((g_runtimeDir / "libpython3.14.so").string());
        candidates.push_back((g_runtimeDir / "libpython3.13.so.1.0").string());
        candidates.push_back((g_runtimeDir / "libpython3.12.so.1.0").string());
    }
#if defined(__APPLE__)
    candidates.push_back("libpython3.14.dylib");
    candidates.push_back("/opt/homebrew/opt/python@3.14/Frameworks/Python.framework/Versions/3.14/Python");
    candidates.push_back("/usr/local/lib/libpython3.14.dylib");
#else
    candidates.push_back("libpython3.14.so.1.0");
    candidates.push_back("libpython3.14.so");
    candidates.push_back("libpython3.13.so.1.0");
    candidates.push_back("libpython3.12.so.1.0");
#endif
    for (const std::string& name : candidates) {
        g_libHandle = dlopen(name.c_str(), RTLD_NOW | RTLD_GLOBAL);
        if (g_libHandle) break;
    }
    if (!g_libHandle) {
        error = std::string("Could not load Python runtime library: ") + dlerror();
        return false;
    }
    auto find = [&](auto& ptr, const char* name) {
        ptr = reinterpret_cast<std::remove_reference_t<decltype(ptr)>>(dlsym(g_libHandle, name));
        return ptr != nullptr;
    };
#else
    HMODULE mod = nullptr;
    if (!g_runtimeDir.empty()) {
        for (const wchar_t* dll : {L"python314.dll", L"python313.dll", L"python312.dll"}) {
            const std::filesystem::path bundled = g_runtimeDir / dll;
            mod = LoadLibraryExW(bundled.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
            if (mod) break;
        }
    }
    if (!mod) mod = LoadLibraryW(L"python314.dll");
    if (!mod) mod = LoadLibraryW(L"python313.dll");
    if (!mod) {
        error = "Could not load python314.dll or python313.dll (checked python/runtime/ and PATH)";
        return false;
    }
    g_libHandle = mod;
    auto find = [&](auto& ptr, const char* name) {
        ptr = reinterpret_cast<std::remove_reference_t<decltype(ptr)>>(reinterpret_cast<void (*)()>(GetProcAddress(mod, name)));
        return ptr != nullptr;
    };
#endif

    std::string missing;
#define AUI_LOAD_FN(ret, name, args) \
    if (!find(p_##name, #name)) missing += " " #name;
    AUI_PYTHON_FUNCTIONS(AUI_LOAD_FN)
#undef AUI_LOAD_FN
    if (!find(p_None, "_Py_NoneStruct")) missing += " _Py_NoneStruct";
    if (!missing.empty()) {
        error = "Missing Python symbols:" + missing;
        return false;
    }
    return true;
}

std::string ReadFileText(const std::filesystem::path& path) {
    std::ifstream in(path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void RegisterNativeModule() {
    PyObject* mod = p_PyImport_AddModule("_aui");
    for (size_t i = 0; i < sizeof(g_nativeMethods) / sizeof(g_nativeMethods[0]); ++i) {
        PyObject* fn = p_PyCFunction_NewEx(&g_nativeMethods[i], p_None, nullptr);
        p_PyObject_SetAttrString(mod, g_nativeMethods[i].ml_name, fn);
        p_Py_DecRef(fn);
    }
}

LiveMod* FindMod(const std::string& name) {
    for (LiveMod& mod : g_mods) {
        if (mod.name == name) return &mod;
    }
    return nullptr;
}

bool LoadModFile(const std::filesystem::path& path, std::string& error) {
    const std::string modName = path.stem().string();
    if (modName.empty() || modName[0] == '_') return true;

    std::error_code ec;
    const auto mtime = std::filesystem::last_write_time(path, ec);

    // Ensure mod record exists so we can preserve stateDict across reloads.
    LiveMod* existing = FindMod(modName);
    PyObject* stateDict = existing && existing->stateDict ? existing->stateDict : p_PyDict_New();
    if (!existing) {
        LiveMod fresh;
        fresh.name = modName;
        fresh.path = path;
        fresh.stateDict = stateDict;
        fresh.state = "failed";
        g_mods.push_back(std::move(fresh));
        existing = &g_mods.back();
    }
    if (existing->stateDict) {
        PyObject* pyModName = p_PyUnicode_FromString(modName.c_str());
        p_PyDict_SetItemString(existing->stateDict, "__mod_name__", pyModName);
        p_Py_DecRef(pyModName);
    }

    const std::string source = ReadFileText(path);
    g_loadingMod = modName;
    g_stagingPanels.clear();
    g_stagingCommands.clear();
    g_stagingHandlers.clear();
    g_stagingSettings.clear();

    // Execute inside a fresh module dict using exec(compile(src, path, 'exec'), ns)
    PyObject* builtins = p_PyImport_ImportModule("builtins");
    PyObject* execFn = p_PyObject_GetAttrString(builtins, "exec");
    PyObject* compileFn = p_PyObject_GetAttrString(builtins, "compile");
    PyObject* ns = p_PyDict_New();
    p_PyDict_SetItemString(ns, "__name__", p_PyUnicode_FromString(("aui_mod_" + modName).c_str()));
    p_PyDict_SetItemString(ns, "__file__", p_PyUnicode_FromString(path.string().c_str()));

    // Inject mod state via aui._set_state(stateDict)
    PyObject* auiMod = p_PyImport_ImportModule("aui");
    if (auiMod) {
        PyObject* setState = p_PyObject_GetAttrString(auiMod, "_set_state");
        if (setState) {
            PyObject* arg = p_PyTuple_New(1);
            p_Py_IncRef(stateDict);
            p_PyTuple_SetItem(arg, 0, stateDict);
            PyObject* res = p_PyObject_CallObject(setState, arg);
            if (res) p_Py_DecRef(res);
            else p_PyErr_Clear();
            p_Py_DecRef(arg);
            p_Py_DecRef(setState);
        }
        p_Py_DecRef(auiMod);
    }

    PyObject* compileArgs = p_PyTuple_New(3);
    p_PyTuple_SetItem(compileArgs, 0, p_PyUnicode_FromString(source.c_str()));
    p_PyTuple_SetItem(compileArgs, 1, p_PyUnicode_FromString(path.string().c_str()));
    p_PyTuple_SetItem(compileArgs, 2, p_PyUnicode_FromString("exec"));

    PyObject* codeObj = p_PyObject_CallObject(compileFn, compileArgs);
    p_Py_DecRef(compileArgs);

    bool ok = false;
    if (codeObj) {
        PyObject* execArgs = p_PyTuple_New(2);
        p_PyTuple_SetItem(execArgs, 0, codeObj);
        p_Py_IncRef(ns);
        p_PyTuple_SetItem(execArgs, 1, ns);

        BeginWatch(2.0);
        PyObject* execRes = p_PyObject_CallObject(execFn, execArgs);
        EndWatch();
        p_Py_DecRef(execArgs);

        if (execRes) {
            p_Py_DecRef(execRes);
            ok = true;
        } else {
            error = TakePyError();
        }
    } else {
        error = TakePyError();
    }

    p_Py_DecRef(compileFn);
    p_Py_DecRef(execFn);
    p_Py_DecRef(builtins);

    existing->mtime = mtime;
    existing->path = path;
    if (!ok) {
        // Atomic rollback: keep previous live panels/commands running if any.
        for (LivePanel& p : g_stagingPanels) p_Py_DecRef(p.drawFn);
        for (LiveCommand& c : g_stagingCommands) p_Py_DecRef(c.runFn);
        for (LiveEventHandler& h : g_stagingHandlers) p_Py_DecRef(h.fn);
        g_stagingPanels.clear();
        g_stagingCommands.clear();
        g_stagingHandlers.clear();
        p_Py_DecRef(ns);
        existing->state = existing->panels.empty() ? "failed" : "running";
        existing->lastError = error;
        if (g_logger) g_logger("error", "Mod '" + modName + "' failed: " + error);
        return false;
    }

    ReleaseModResources(*existing);
    existing->namespaceDict = ns;
    existing->panels = std::move(g_stagingPanels);
    for (LivePanel& p : existing->panels) {
        if (const auto it = g_savedPanelStates.find(p.title); it != g_savedPanelStates.end()) {
            p.open = it->second;
        }
    }
    existing->commands = std::move(g_stagingCommands);
    existing->handlers = std::move(g_stagingHandlers);
    existing->settings = std::move(g_stagingSettings);
    existing->state = "running";
    existing->lastError.clear();
    if (g_logger) g_logger("info", "Loaded mod '" + modName + "' (" + std::to_string(existing->panels.size()) + " panel(s))");
    return true;
}

} // namespace

ModHost::~ModHost() { Stop(); }

void ModHost::Configure(const std::filesystem::path& modsDir,
                        const std::filesystem::path& sdkDir,
                        OperationCaller caller,
                        LogCallback logger,
                        const std::filesystem::path& globalModsDir,
                        const std::filesystem::path& runtimeDir) {
    m_modsDir = modsDir;
    m_globalModsDir = globalModsDir;
    m_runtimeDir = runtimeDir;
    m_sdkDir = sdkDir;
    m_caller = std::move(caller);
    m_logger = std::move(logger);
    g_caller = m_caller;
    g_logger = m_logger;
    g_runtimeDir = m_runtimeDir;
}

bool ModHost::Start(std::string& error) {
    if (m_ready) return true;
    if (!LoadLibrarySymbols(error)) {
        m_loadError = error;
        return false;
    }

    PyInitConfig* cfg = p_PyInitConfig_Create();
    if (!cfg) {
        error = "PyInitConfig_Create failed";
        m_loadError = error;
        return false;
    }
    p_PyInitConfig_SetInt(cfg, "isolated", 1);
    p_PyInitConfig_SetInt(cfg, "use_environment", 0);
    p_PyInitConfig_SetInt(cfg, "write_bytecode", 0);
    p_PyInitConfig_SetInt(cfg, "utf8_mode", 1);
    p_PyInitConfig_SetInt(cfg, "install_signal_handlers", 0);

    const int initRes = p_Py_InitializeFromInitConfig(cfg);
    p_PyInitConfig_Free(cfg);
    if (initRes < 0) {
        error = "Py_InitializeFromInitConfig failed";
        m_loadError = error;
        return false;
    }

    RegisterNativeModule();

    // Add SDK directory (`python/mods`) to sys.path so `import aui` works.
    if (!m_sdkDir.empty()) {
        std::error_code ec;
        const std::string sdkPath = std::filesystem::absolute(m_sdkDir, ec).string();
        std::string stmt = "import sys; sys.path.insert(0, " + Json(sdkPath).dump() + ")";
        p_PyRun_SimpleStringFlags(stmt.c_str(), nullptr);
    }

    g_watchStop.store(false);
    g_watchThread = std::thread(WatchLoop);
    g_mainThread = p_PyEval_SaveThread();
    m_ready = true;
    ReloadAll();
    return true;
}

void ModHost::Stop() {
    if (!m_ready) return;
    g_watchStop.store(true);
    if (g_watchThread.joinable()) g_watchThread.join();

    p_PyEval_RestoreThread(g_mainThread);
    for (LiveMod& mod : g_mods) {
        ReleaseModResources(mod);
        if (mod.stateDict) p_Py_DecRef(mod.stateDict);
    }
    g_mods.clear();
    p_Py_FinalizeEx();
    m_ready = false;
}

void ModHost::Tick() {
    if (!m_ready) return;
    const auto now = Clock::now();
    if (now - m_lastScan < std::chrono::milliseconds(500)) return;
    m_lastScan = now;

    std::error_code ec;
    // Local mods take precedence over global mods with the same name (prevents ping-pong reloads).
    std::set<std::string> seenNames;
    auto scanDir = [&](const std::filesystem::path& dir) {
        if (dir.empty() || !std::filesystem::is_directory(dir, ec)) return;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file() || entry.path().extension() != ".py") continue;
            const std::string name = entry.path().stem().string();
            if (name.empty() || name[0] == '_') continue;
            if (!seenNames.insert(name).second) continue;
            const auto mtime = entry.last_write_time(ec);
            LiveMod* existing = FindMod(name);
            if (!existing || existing->path != entry.path() || existing->mtime != mtime) {
                std::string err;
                p_PyEval_RestoreThread(g_mainThread);
                LoadModFile(entry.path(), err);
                g_mainThread = p_PyEval_SaveThread();
            }
        }
    };
    scanDir(m_modsDir);
    scanDir(m_globalModsDir);
}

void ModHost::DrawPanels(bool frameless) {
    g_inspectedWidgets.clear();
    if (!m_ready || g_mods.empty()) return;

    p_PyEval_RestoreThread(g_mainThread);
    for (LiveMod& mod : g_mods) {
        for (LivePanel& panel : mod.panels) {
            if (frameless) panel.open = true;
            if (!panel.open) continue;
            const std::string winTitle = panel.title + "###mod_" + mod.name + "_" + panel.title;
            if (frameless) {
                ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
            }
            ImGui::Begin(winTitle.c_str(), frameless ? nullptr : &panel.open);
            if (frameless) {
                ImGui::PopStyleVar(2);
            }
            if (!panel.error.empty()) {
                ImGui::TextColored(ImVec4(0.95f, 0.38f, 0.38f, 1.0f), "Mod error: %s", panel.error.c_str());
                if (ImGui::Button("Retry")) {
                    panel.error.clear();
                }
            } else {
                // Inject preserved state before drawing
                PyObject* auiMod = p_PyImport_ImportModule("aui");
                if (auiMod && mod.stateDict) {
                    PyObject* setState = p_PyObject_GetAttrString(auiMod, "_set_state");
                    if (setState) {
                        PyObject* arg = p_PyTuple_New(1);
                        p_Py_IncRef(mod.stateDict);
                        p_PyTuple_SetItem(arg, 0, mod.stateDict);
                        PyObject* res = p_PyObject_CallObject(setState, arg);
                        if (res) p_Py_DecRef(res);
                        else p_PyErr_Clear();
                        p_Py_DecRef(arg);
                        p_Py_DecRef(setState);
                    }
                    p_Py_DecRef(auiMod);
                }
                g_inPanel = true;
                g_panelTitle = panel.title;
                BeginWatch(1.5);
                PyObject* res = p_PyObject_CallObject(panel.drawFn, nullptr);
                EndWatch();
                g_inPanel = false;
                if (res) {
                    p_Py_DecRef(res);
                } else {
                    panel.error = TakePyError();
                }
            }
            ImGui::End();
        }
    }
    g_mainThread = p_PyEval_SaveThread();
}

std::vector<std::pair<std::string, bool*>> ModHost::PanelToggles() {
    std::vector<std::pair<std::string, bool*>> out;
    for (LiveMod& mod : g_mods) {
        for (LivePanel& panel : mod.panels) {
            out.emplace_back(panel.title, &panel.open);
        }
    }
    return out;
}

std::vector<std::string> ModHost::PanelWindowIds() const {
    std::vector<std::string> out;
    for (const LiveMod& mod : g_mods) {
        for (const LivePanel& panel : mod.panels) {
            out.push_back(panel.title + "###mod_" + mod.name + "_" + panel.title);
        }
    }
    return out;
}

void ModHost::SetPanelStates(const Json& states) {
    if (!states.is_object()) return;
    for (const auto& [title, val] : states.items()) {
        if (val.is_boolean()) g_savedPanelStates[title] = val.get<bool>();
    }
    for (LiveMod& mod : g_mods) {
        for (LivePanel& panel : mod.panels) {
            if (const auto it = g_savedPanelStates.find(panel.title); it != g_savedPanelStates.end()) {
                panel.open = it->second;
            }
        }
    }
}

Json ModHost::GetPanelStates() const {
    Json out = Json::object();
    for (const auto& [title, open] : g_savedPanelStates) out[title] = open;
    for (const LiveMod& mod : g_mods) {
        for (const LivePanel& panel : mod.panels) out[panel.title] = panel.open;
    }
    return out;
}

void ModHost::SetModSettings(const Json& settings) {
    if (settings.is_object()) g_modSettingValues = settings;
}

Json ModHost::GetModSettings() const {
    return g_modSettingValues;
}

bool ModHost::DrawModSettingsSections(std::string& selectedCategory, bool& changed) {
    bool drewSelected = false;
    for (const LiveMod& mod : g_mods) {
        if (mod.settings.empty()) continue;
        const std::string cat = "mod:" + mod.name;
        if (selectedCategory != cat) continue;
        drewSelected = true;
        ImGui::TextDisabled("Mod Settings — %s", mod.name.c_str());
        ImGui::Separator();
        for (const ModSettingDef& def : mod.settings) {
            Json& val = g_modSettingValues[mod.name][def.key];
            if (def.kind == "bool") {
                bool b = val.is_boolean() ? val.get<bool>() : false;
                if (ImGui::Checkbox(def.label.c_str(), &b)) {
                    val = b;
                    changed = true;
                }
            } else if (def.kind == "number") {
                float num = val.is_number() ? val.get<float>() : 0.0f;
                if (ImGui::InputFloat(def.label.c_str(), &num)) {
                    val = num;
                    changed = true;
                }
            } else if (def.kind == "choice" && !def.choices.empty()) {
                std::string cur = val.is_string() ? val.get<std::string>() : def.choices.front();
                if (ImGui::BeginCombo(def.label.c_str(), cur.c_str())) {
                    for (const std::string& ch : def.choices) {
                        if (ImGui::Selectable(ch.c_str(), ch == cur)) {
                            val = ch;
                            changed = true;
                        }
                    }
                    ImGui::EndCombo();
                }
            } else {
                std::string str = val.is_string() ? val.get<std::string>() : def.defaultValue.dump();
                if (ImGui::InputText(def.label.c_str(), &str)) {
                    val = str;
                    changed = true;
                }
            }
        }
    }
    return drewSelected;
}

void ModHost::EmitEvent(const std::string& event, const Json& payload) {
    if (!m_ready || g_mods.empty()) return;
    p_PyEval_RestoreThread(g_mainThread);
    const std::string payloadStr = payload.dump();
    for (LiveMod& mod : g_mods) {
        for (LiveEventHandler& h : mod.handlers) {
            if (h.event != event) continue;
            PyObject* arg = p_PyTuple_New(1);
            p_PyTuple_SetItem(arg, 0, p_PyUnicode_FromString(payloadStr.c_str()));
            BeginWatch(1.5);
            PyObject* res = p_PyObject_CallObject(h.fn, arg);
            EndWatch();
            p_Py_DecRef(arg);
            if (res) {
                p_Py_DecRef(res);
            } else {
                const std::string err = TakePyError();
                if (g_logger) g_logger("error", "Mod '" + mod.name + "' event '" + event + "' error: " + err);
            }
        }
    }
    g_mainThread = p_PyEval_SaveThread();
}

void ModHost::ReloadAll() {
    if (!m_ready) return;
    std::error_code ec;
    std::set<std::string> seenNames;
    p_PyEval_RestoreThread(g_mainThread);
    for (const std::filesystem::path& dir : {m_modsDir, m_globalModsDir}) {
        if (dir.empty() || !std::filesystem::is_directory(dir, ec)) continue;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file() || entry.path().extension() != ".py") continue;
            const std::string name = entry.path().stem().string();
            if (name.empty() || name[0] == '_') continue;
            if (!seenNames.insert(name).second) continue;
            std::string err;
            LoadModFile(entry.path(), err);
        }
    }
    g_mainThread = p_PyEval_SaveThread();
}

bool ModHost::ReloadMod(const std::string& name, std::string& error) {
    if (!m_ready) {
        error = m_loadError.empty() ? "Python runtime not initialized" : m_loadError;
        return false;
    }
    std::filesystem::path path = m_modsDir / (name + ".py");
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) && !m_globalModsDir.empty()) {
        const std::filesystem::path globalPath = m_globalModsDir / (name + ".py");
        if (std::filesystem::is_regular_file(globalPath, ec)) path = globalPath;
    }
    if (!std::filesystem::is_regular_file(path, ec)) {
        error = "Mod file not found: " + path.string();
        return false;
    }
    p_PyEval_RestoreThread(g_mainThread);
    const bool ok = LoadModFile(path, error);
    g_mainThread = p_PyEval_SaveThread();
    return ok;
}

bool ModHost::WriteMod(const std::string& name, const std::string& code, std::string& error) {
    if (name.empty() || name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos) {
        error = "Invalid mod name (use letters, numbers, _, -)";
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(m_modsDir, ec);
    const std::filesystem::path path = m_modsDir / (name + ".py");
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        error = "Could not write mod file: " + path.string();
        return false;
    }
    out << code;
    out.close();
    return ReloadMod(name, error);
}

bool ModHost::RemoveMod(const std::string& name, std::string& error) {
    const std::filesystem::path path = m_modsDir / (name + ".py");
    std::error_code ec;
    std::filesystem::remove(path, ec);
    if (m_ready) {
        p_PyEval_RestoreThread(g_mainThread);
        g_mods.erase(std::remove_if(g_mods.begin(), g_mods.end(), [&](LiveMod& m) {
            if (m.name == name) {
                ReleaseModResources(m);
                if (m.stateDict) p_Py_DecRef(m.stateDict);
                return true;
            }
            return false;
        }), g_mods.end());
        g_mainThread = p_PyEval_SaveThread();
    }
    (void)error;
    return true;
}

Json ModHost::DescribeMods() const {
    Json list = Json::array();
    for (const LiveMod& mod : g_mods) {
        Json panels = Json::array();
        for (const LivePanel& p : mod.panels) panels.push_back(p.title);
        Json cmds = Json::array();
        for (const LiveCommand& c : mod.commands) cmds.push_back(c.id);
        list.push_back({
            {"name", mod.name},
            {"path", mod.path.string()},
            {"state", mod.state},
            {"error", mod.lastError},
            {"panels", panels},
            {"commands", cmds},
        });
    }
    return list;
}

Json ModHost::InspectWidgets(const std::string& filter) const {
    std::string lowFilter = filter;
    std::transform(lowFilter.begin(), lowFilter.end(), lowFilter.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    Json out = Json::array();
    for (const InspectedWidget& w : g_inspectedWidgets) {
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

} // namespace aui
