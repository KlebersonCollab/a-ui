#include "agent/acp_link.h"
#include <algorithm>
#include <cstdlib>

namespace aui {
namespace {

std::string TextOf(const Json& obj, const char* key) {
    if (!obj.is_object()) return {};
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return {};
    return it->get<std::string>();
}

Json PartOf(const Json& obj, const char* key) {
    if (!obj.is_object()) return Json();
    const auto it = obj.find(key);
    return it == obj.end() ? Json() : *it;
}

std::string RpcKey(const Json& id) {
    if (id.is_number_integer()) return std::to_string(id.get<int64_t>());
    if (id.is_string()) return id.get<std::string>();
    return id.dump();
}

std::string ErrorOf(const Json& msg) {
    const Json err = PartOf(msg, "error");
    if (err.is_object()) {
        if (const std::string m = TextOf(err, "message"); !m.empty()) return m;
        return err.dump();
    }
    if (err.is_string()) return err.get<std::string>();
    return "Unknown ACP error";
}

std::string ToolOutputText(const Json& update) {
    const Json content = PartOf(update, "content");
    if (content.is_string()) return content.get<std::string>();
    std::string out;
    if (content.is_array()) {
        for (const Json& item : content) {
            const std::string type = TextOf(item, "type");
            if (type == "text") {
                if (const std::string t = TextOf(item, "text"); !t.empty()) {
                    out += (out.empty() ? "" : "\n") + t;
                }
            } else if (type == "content") {
                const Json inner = PartOf(item, "content");
                if (const std::string t = TextOf(inner, "text"); !t.empty()) {
                    out += (out.empty() ? "" : "\n") + t;
                }
            }
        }
    }
    if (out.empty()) {
        const Json raw = PartOf(update, "rawOutput");
        if (raw.is_string()) out = raw.get<std::string>();
        else if (!raw.is_null()) out = raw.dump();
    }
    return out;
}

} // namespace

bool AcpLink::Start(const ProviderConfig& config, std::string& error) {
    Stop();

    const std::string command = config.command.empty() ? "agy" : config.command;
    const std::vector<std::string> args = config.args.empty()
        ? std::vector<std::string>{"acp", "--stdio"}
        : config.args;

    if (!m_process.Start(command, args, m_cwd)) {
        error = "Could not start ACP agent: " + command;
        m_status = "error";
        return false;
    }

    m_status = "initializing";
    m_pendingEvents.push_back({"status", "Connecting to " + command + " via ACP..."});

    SendRpc("initialize",
            {
                {"protocolVersion", 1},
                {"clientCapabilities", {
                    {"fs", {{"readTextFile", false}, {"writeTextFile", false}}},
                    {"terminal", false},
                }},
                {"clientInfo", {{"name", "a-ui"}, {"version", "0.1.0"}}},
            },
            [this](const Json& msg) {
                if (msg.contains("error")) {
                    m_status = "error";
                    m_pendingEvents.push_back({"error", "ACP initialize failed: " + ErrorOf(msg)});
                    return;
                }
                OpenSession(m_pendingEvents);
            });
    return true;
}

void AcpLink::OpenSession(std::vector<TimelineEvent>& out) {
    m_status = "opening session";
    std::error_code ec;
    const std::string cwd = std::filesystem::absolute(m_cwd, ec).string();

    Json mcpServers = Json::array();
    if (!m_mcpScript.empty() && !m_ipcSocket.empty() && std::filesystem::is_regular_file(m_mcpScript)) {
        std::error_code sec;
        const std::string absScript = std::filesystem::absolute(m_mcpScript, sec).string();
        mcpServers.push_back({
            {"name", "a-ui"},
            {"command", "python3"},
            {"args", Json::array({absScript})},
            {"env", Json::array({{{"name", "AUI_SOCKET"}, {"value", m_ipcSocket}}})},
        });
    }

    Json params = {
        {"cwd", cwd.empty() ? m_cwd.string() : cwd},
        {"mcpServers", std::move(mcpServers)},
        {"_meta", {
            {"antigravity", {
                {"systemPrompt", {
                    {"append",
                     "You are running inside A-UI, a live malleable GPU-rendered workbench (C++23 + Dear ImGui + embedded Python 3.14). "
                     "You have the `a-ui` MCP server connected with ALL operations (`registry_list` lists them all). "
                     "To build live GPU UI panels, call `mod_write(name, code)` using `import aui` and `from aui import ui`: "
                     "`aui.panel(title, draw)`, `aui.command(id, title, fn)`, `aui.on(event, fn)`, `aui.emit(event, **payload)`, `aui.state`, `aui.call(op, **params)`, "
                     "`ui.text`, `ui.text_colored`, `ui.value`, `ui.button`, `ui.invisible_button`, `ui.checkbox`, `ui.radio_button`, `ui.slider`, `ui.slider_int`, `ui.drag_float`, `ui.input(label, value, hint='')`, `ui.input_multiline`, `ui.input_int`, `ui.input_float`, `ui.color_edit`, `ui.progress`, `ui.combo`, `ui.selectable`, `ui.table`, `ui.plot_line`, `ui.plot_bar`, "
                     "`with ui.tabs(name): with ui.tab(label) as open:`, `with ui.group():`, `with ui.disabled(cond):`, `with ui.tree_node(label, default_open, leaf, selected) as open:`, `ui.collapsing_header`, `ui.columns`/`ui.next_column`, `ui.spacing`, `ui.indent`/`ui.unindent`, `ui.align_text`, "
                     "`ui.open_popup`/`ui.close_current_popup`, `with ui.popup(id) as open:`, `with ui.context_menu(id) as open:`, `with ui.modal(title, close_button) as open:`, `ui.menu_item`, "
                     "`ui.tooltip`, `ui.drag_drop_source`/`ui.drag_drop_target`, `ui.hovered`/`ui.is_item_hovered`, `ui.clicked`, `ui.area`, `ui.avail_size`, `ui.cursor_screen_pos`, `ui.mouse`, `ui.mouse_down`, `ui.mouse_clicked`, `ui.mouse_wheel`, `ui.key_pressed`, `ui.text_size`, "
                     "`ui.push_color`/`ui.pop_color`, `ui.push_style_var`/`ui.pop_style_var`, `ui.push_font('regular'|'bold'|'mono', size=0)`/`ui.pop_font`, `ui.push_id`/`ui.pop_id`, "
                     "`ui.same_line`, `ui.separator`, `ui.dummy`, `with ui.child(name, w, h):`, `ui.rect`, `ui.rect_gradient`, `ui.line`, `ui.circle`, `ui.ellipse`, `ui.arc`, `ui.pie`, `ui.triangle`, `ui.bezier`, `ui.polyline`, `ui.polygon`, `ui.text_at`, `ui.push_clip`/`ui.pop_clip`, `with ui.clip_rect(x,y,w,h):`, `with ui.canvas(name,w,h,pan_zoom=True) as c:`, `ui.image(path, w, h)`, "
                     "`ui.code_view`, `ui.diff_view`, `ui.code_editor`, `ui.load_obj(path, scale, offset, color)`, `ui.viewport_3d(name, w, h, cubes=..., spheres=..., cylinders=..., cones=..., planes=..., triangles=..., lines=..., points=..., labels=..., wireframe=False, camera=..., grid=True, axes=True)` (returns `{'hovered','picked','camera'}`). "
                     "NEVER run blocking I/O, sleep, or subprocesses inside `draw()` (watchdog timeout is 1.5s). "
                     "For crons, quotas, polling, watchers, or backends, ALWAYS call `service_create` (writes the required `<name>.json` manifest; dropping only a `.py` file in `services/` won't register it) so work runs in an isolated process and writes output to a JSON file read by the mod. "
                     "Global dirs: `~/.config/a-ui/{mods,services,config.json}` (Windows: `%APPDATA%/A-UI/`); local `workspace/{mods,services}/` override globals, and `githubRepo`/`autoCheckUpdates`/`dismissedRegister` persist globally. "
                     "Standalone packaging: optional `app.json` beside the executable (`name`, `icon`, `workspace`, `width`, `height`, `accent`, `githubRepo`, `showChat`, `showWorkbench`, `showMenuBar`, `showSidebar`, `includeGlobals`, `enableAgent`, `offerRegister`; exposed in `app.status`). Use `workspace_build(targetOs='current'|'linux-x64'|'windows-x64'|'macos-arm64', iconPath=..., showSidebar=..., mods=[...], ...)` (or Workspace -> Build Standalone App...) to package a workspace into a distributable folder/archive (auto-downloads & caches release runtime templates for non-host OSes). "
                     "App scaffolding: use `workspace_new_app(id, title, withService, withManifest)` (or Workspace -> New App / Mod...). "
                     "Marketplace export: use `workspace_export_marketplace` (or Workspace -> Export to Marketplace...) to generate `<id>.zip` + `registry-entry.json`; Marketplace supports `bundleUrl` (with optional `sha256`) for multi-file bundles and caches remote `iconUrl` PNGs. "
                     "MCP defaults to Programmatic Tool Calling (3 compact tools): `aui_search(query?)` to discover operations & schemas on demand, `aui_exec(code)` to chain/filter multi-step calls in Python via `aui(op_name, **params)` with `result = ...`, and `aui_call(method, params)` for single calls. (Set `AUI_MCP_MODE=full` for all 43 tools directly.) "
                     "FAST UI TESTING RULE: NEVER ping-pong `aui_call` + `ui.screenshot` between every click. Batch the entire UI test inside ONE `aui_exec(code)` call with `time.sleep(0.35)` between clicks, verify state via `aui('ui.inspect')`, and take at most 1 screenshot at the end if visual confirmation is needed. "
                     "Use `ui.click_label` to click live mod or core widgets by name in one turn, or `ui.inspect` + `ui.move`/`ui.click`/`ui.drag`/`ui.scroll`/`ui.type`/`ui.key` (each supports optional `agent` name & `color` `#RRGGBB` for multi-agent cursors), and `ui.screenshot` to visually confirm. "
                     "Use `workspace_snapshot` / `workspace_rollback` for safe git backups, "
                     "`providers_detect` to discover CLIs, `event_emit` to wake mods, `terminal_run` / `terminal_read`, `settings_get` / `settings_set`, "
                     "`panel_toggle`, `fs_list` / `fs_read`, `git_status` / `git_diff` / `git_repos` / `git_push_all`, `chat_list` / `chat_delete` / `chat_send_to`, and `mod_install(name, url, scope)`. "
                     "For marketplace-compatible mods, put `name`, `id`, `version`, `description`, `author` in the top docstring and use `aui.setting(...)` for config. "
                     "Always verify with `mod_list` and `service_list`."},
                }},
            }},
        }},
    };

    const bool resume = !m_resumeSessionId.empty();
    if (resume) params["sessionId"] = m_resumeSessionId;
    m_isLoadingHistory = resume && m_skipHistoryReplay;
    const std::string method = resume ? "session/load" : "session/new";

    SendRpc(method, std::move(params),
            [this, resume](const Json& msg) {
                m_isLoadingHistory = false;
                if (msg.contains("error")) {
                    if (resume) {
                        m_resumeSessionId.clear();
                        OpenSession(m_pendingEvents);
                        return;
                    }
                    m_status = "error";
                    m_pendingEvents.push_back({"error", "ACP session/new failed: " + ErrorOf(msg)});
                    return;
                }
                const Json result = PartOf(msg, "result");
                m_sessionId = TextOf(result, "sessionId");
                if (m_sessionId.empty() && resume) m_sessionId = m_resumeSessionId;
                m_resumeSessionId.clear();
                m_modes.clear();
                m_models.clear();
                m_currentMode.clear();
                m_currentModel.clear();
                m_modeConfigId.clear();
                m_modelConfigId.clear();

                // Legacy/Antigravity ACP schema: result.models & result.modes
                if (const Json modelsObj = PartOf(result, "models"); modelsObj.is_object()) {
                    m_currentModel = TextOf(modelsObj, "currentModelId");
                    if (const Json list = PartOf(modelsObj, "availableModels"); list.is_array()) {
                        for (const Json& m : list) {
                            const std::string id = TextOf(m, "modelId");
                            const std::string name = TextOf(m, "name");
                            if (!id.empty()) {
                                m_models.push_back({id, name.empty() ? id : name});
                            }
                        }
                    }
                }
                if (const Json modesObj = PartOf(result, "modes"); modesObj.is_object()) {
                    m_currentMode = TextOf(modesObj, "currentModeId");
                    if (const Json list = PartOf(modesObj, "availableModes"); list.is_array()) {
                        for (const Json& m : list) {
                            const std::string id = TextOf(m, "id");
                            const std::string name = TextOf(m, "name");
                            if (!id.empty()) {
                                m_modes.push_back({id, name.empty() ? id : name, TextOf(m, "description")});
                            }
                        }
                    }
                }

                // Standard ACP v1 schema: result.configOptions
                if (const Json configs = PartOf(result, "configOptions"); configs.is_array()) {
                    for (const Json& opt : configs) {
                        const std::string cat = TextOf(opt, "category");
                        const std::string cfgId = TextOf(opt, "id");
                        if (cat == "mode" || cfgId == "mode") {
                            m_modeConfigId = cfgId;
                            if (m_currentMode.empty()) m_currentMode = TextOf(opt, "currentValue");
                            if (m_modes.empty()) {
                                for (const Json& choice : PartOf(opt, "options")) {
                                    const std::string id = TextOf(choice, "value");
                                    const std::string name = TextOf(choice, "name");
                                    if (!id.empty()) m_modes.push_back({id, name.empty() ? id : name, TextOf(choice, "description")});
                                }
                            }
                        } else if (cat == "model" || cfgId == "model") {
                            m_modelConfigId = cfgId;
                            if (m_currentModel.empty()) m_currentModel = TextOf(opt, "currentValue");
                            if (m_models.empty()) {
                                for (const Json& choice : PartOf(opt, "options")) {
                                    const std::string id = TextOf(choice, "value");
                                    const std::string name = TextOf(choice, "name");
                                    if (!id.empty()) m_models.push_back({id, name.empty() ? id : name});
                                }
                            }
                        }
                    }
                }

                m_ready = true;
                m_status = "ready";
                m_pendingEvents.push_back({"status", "Connected via ACP (session " + m_sessionId.substr(0, std::min<size_t>(8, m_sessionId.size())) + ")"});
                if (!m_pendingModel.empty()) {
                    const std::string desired = m_pendingModel;
                    m_pendingModel.clear();
                    SetModel(desired);
                }
                if (!m_pendingMode.empty()) {
                    const std::string desired = m_pendingMode;
                    m_pendingMode.clear();
                    SetMode(desired);
                }
                FlushQueued();
            });
    (void)out;
}

void AcpLink::SendRpc(const std::string& method, Json params, std::function<void(const Json&)> onReply) {
    const int id = m_nextId++;
    if (onReply) m_callbacks[id] = std::move(onReply);
    const Json msg = {
        {"jsonrpc", "2.0"},
        {"id", id},
        {"method", method},
        {"params", std::move(params)},
    };
    m_process.SendLine(msg.dump());
}

void AcpLink::SendNotification(const std::string& method, Json params) {
    const Json msg = {
        {"jsonrpc", "2.0"},
        {"method", method},
        {"params", std::move(params)},
    };
    m_process.SendLine(msg.dump());
}

void AcpLink::FlushQueued() {
    if (!m_ready || m_turnActive || m_queuedPrompts.empty()) return;
    QueuedPrompt next = std::move(m_queuedPrompts.front());
    m_queuedPrompts.erase(m_queuedPrompts.begin());
    SendPromptWithMedia(next.text, next.media);
}

void AcpLink::SendPrompt(const std::string& text) {
    SendPromptWithMedia(text, {});
}

void AcpLink::SendPromptWithMedia(const std::string& text, const std::vector<MediaAttachment>& media) {
    if (!m_ready || m_turnActive) {
        m_queuedPrompts.push_back({text, media});
        return;
    }
    m_turnActive = true;
    m_status = "thinking";
    const int id = m_nextId++;
    m_activePromptId = id;

    Json blocks = Json::array();
    if (!text.empty()) {
        blocks.push_back({{"type", "text"}, {"text", text}});
    }
    for (const MediaAttachment& item : media) {
        if ((item.kind == "image" || item.kind == "audio") && !item.base64Data.empty()) {
            blocks.push_back({
                {"type", item.kind},
                {"data", item.base64Data},
                {"mimeType", item.mimeType},
            });
        } else if (!item.path.empty()) {
            blocks.push_back({
                {"type", "resource_link"},
                {"uri", "file://" + item.path},
                {"name", item.label.empty() ? item.path : item.label},
                {"mimeType", item.mimeType},
            });
        } else if (!item.base64Data.empty()) {
            blocks.push_back({
                {"type", "text"},
                {"text", "[Attached " + item.kind + " (" + item.mimeType + ", " + std::to_string(item.byteSize) + " bytes)]"},
            });
        }
    }

    const Json msg = {
        {"jsonrpc", "2.0"},
        {"id", id},
        {"method", "session/prompt"},
        {"params", {
            {"sessionId", m_sessionId},
            {"prompt", std::move(blocks)},
        }},
    };
    m_process.SendLine(msg.dump());
}

void AcpLink::Cancel() {
    if (!m_ready || !m_turnActive) return;
    SendNotification("session/cancel", {{"sessionId", m_sessionId}});
    m_status = "cancelling";
}

void AcpLink::SetBypassPermissions(bool bypass) {
    m_bypassPermissions = bypass;
    if (bypass) {
        // Auto-approve any already-pending permission prompts immediately.
        std::vector<std::string> ids;
        for (const auto& [id, _] : m_permissions) ids.push_back(id);
        for (const std::string& id : ids) AnswerPermission(id, true);
    }
}

void AcpLink::SetMode(const std::string& modeId) {
    if (modeId == "__bypass__") {
        SetBypassPermissions(true);
        m_pendingEvents.push_back({"status", "Permission mode: Bypass (auto-allow all tools)"});
        return;
    }
    SetBypassPermissions(false);
    m_currentMode = modeId;
    if (!m_ready) {
        m_pendingMode = modeId;
        return;
    }

    if (!m_modeConfigId.empty()) {
        SendRpc("session/set_config_option", {
            {"sessionId", m_sessionId},
            {"configId", m_modeConfigId},
            {"value", modeId},
        });
    } else {
        SendRpc("session/set_mode", {
            {"sessionId", m_sessionId},
            {"modeId", modeId},
        });
    }
    m_pendingEvents.push_back({"status", "Switched mode to: " + modeId});
}

void AcpLink::SetModel(const std::string& modelId) {
    m_currentModel = modelId;
    if (!m_ready) {
        m_pendingModel = modelId;
        return;
    }

    if (!m_modelConfigId.empty()) {
        SendRpc("session/set_config_option", {
            {"sessionId", m_sessionId},
            {"configId", m_modelConfigId},
            {"value", modelId},
        });
    } else {
        SendRpc("session/set_model", {
            {"sessionId", m_sessionId},
            {"modelId", modelId},
        });
    }
    m_pendingEvents.push_back({"status", "Switched model to: " + modelId});
}

void AcpLink::AnswerPermission(const std::string& requestId, bool allow, const std::string& optionId) {
    const auto it = m_permissions.find(requestId);
    if (it == m_permissions.end()) return;
    const PendingPermission pending = it->second;
    m_permissions.erase(it);

    std::string chosen = optionId;
    if (chosen.empty()) chosen = allow ? pending.allowOnce : pending.rejectOnce;

    Json outcome = chosen.empty()
        ? Json{{"outcome", "cancelled"}}
        : Json{{"outcome", "selected"}, {"optionId", chosen}};

    const Json reply = {
        {"jsonrpc", "2.0"},
        {"id", pending.rpcId},
        {"result", {{"outcome", std::move(outcome)}}},
    };
    m_process.SendLine(reply.dump());
}

std::vector<TimelineEvent> AcpLink::Poll() {
    std::vector<TimelineEvent> out;
    out.swap(m_pendingEvents);

    for (const std::string& line : m_process.ReadLines()) {
        if (line.empty()) continue;
        Json msg;
        try {
            msg = Json::parse(line);
        } catch (...) {
            continue;
        }
        HandleMessage(msg, out);
    }

    if (!m_pendingEvents.empty()) {
        out.insert(out.end(), m_pendingEvents.begin(), m_pendingEvents.end());
        m_pendingEvents.clear();
    }

    if (!m_process.IsRunning() && m_ready) {
        m_ready = false;
        m_turnActive = false;
        m_status = "disconnected";
        out.push_back({"error", "ACP agent process exited (code " + std::to_string(m_process.ExitCode()) + ")."});
    }
    return out;
}

void AcpLink::HandleMessage(const Json& msg, std::vector<TimelineEvent>& out) {
    const std::string method = TextOf(msg, "method");

    // Response to one of our requests
    if (method.empty() && msg.contains("id")) {
        const Json idVal = PartOf(msg, "id");
        if (idVal.is_number_integer()) {
            const int id = idVal.get<int>();
            if (const auto it = m_callbacks.find(id); it != m_callbacks.end()) {
                auto cb = std::move(it->second);
                m_callbacks.erase(it);
                cb(msg);
                return;
            }
            if (m_turnActive && id == m_activePromptId) {
                m_turnActive = false;
                m_activePromptId = -1;
                m_status = "ready";
                if (msg.contains("error")) {
                    out.push_back({"error", ErrorOf(msg)});
                } else {
                    const Json res = PartOf(msg, "result");
                    out.push_back({"done", TextOf(res, "stopReason"), res});
                }
                FlushQueued();
            }
        }
        return;
    }

    if (method == "session/update") {
        const Json params = PartOf(msg, "params");
        HandleSessionUpdate(PartOf(params, "update"), out);
        return;
    }

    if (method == "session/request_permission" && msg.contains("id")) {
        HandlePermissionRequest(msg, out);
        return;
    }

    // Respond politely to any unknown server->client request so the agent doesn't hang.
    if (!method.empty() && msg.contains("id")) {
        const Json reply = {
            {"jsonrpc", "2.0"},
            {"id", PartOf(msg, "id")},
            {"error", {{"code", -32601}, {"message", "Unsupported method: " + method}}},
        };
        m_process.SendLine(reply.dump());
    }
}

void AcpLink::HandleSessionUpdate(const Json& update, std::vector<TimelineEvent>& out) {
    const std::string kind = TextOf(update, "sessionUpdate");
    // Avoid duplicating messages we already restored from workspace/chats/<id>.json during session/load.
    if (m_isLoadingHistory && (kind.ends_with("_chunk") || kind.starts_with("tool_call"))) return;

    if (kind == "agent_message_chunk") {
        const std::string text = TextOf(PartOf(update, "content"), "text");
        if (!text.empty()) out.push_back({"text", text});
        return;
    }
    if (kind == "agent_thought_chunk") {
        const std::string text = TextOf(PartOf(update, "content"), "text");
        if (!text.empty()) out.push_back({"thought", text});
        return;
    }
    if (kind == "tool_call") {
        const std::string title = TextOf(update, "title");
        const std::string name = title.empty() ? TextOf(update, "name") : title;
        out.push_back({"tool_call", name.empty() ? "Tool call" : name, update});
        return;
    }
    if (kind == "tool_call_update") {
        const std::string status = TextOf(update, "status");
        if (status == "completed" || status == "failed") {
            out.push_back({"tool_result", ToolOutputText(update), update});
        }
        return;
    }
    if (kind == "usage_update") {
        const Json u = PartOf(update, "usage").is_object() ? PartOf(update, "usage") : update;
        const int64_t used = u.value("used", int64_t(0));
        const int64_t size = u.value("size", int64_t(0));
        if (size > 0) {
            m_usageSummary = std::to_string(used) + "/" + std::to_string(size) + " tok";
        } else if (used > 0) {
            m_usageSummary = std::to_string(used) + " tok";
        }
        return;
    }
}

void AcpLink::HandlePermissionRequest(const Json& msg, std::vector<TimelineEvent>& out) {
    const Json id = PartOf(msg, "id");
    const std::string key = RpcKey(id);
    const Json params = PartOf(msg, "params");
    const Json toolCall = PartOf(params, "toolCall");

    PendingPermission pending;
    pending.rpcId = id;
    const Json options = PartOf(params, "options");
    if (options.is_array()) {
        for (const Json& opt : options) {
            const std::string optId = TextOf(opt, "optionId");
            const std::string optKind = TextOf(opt, "kind");
            if (optKind == "allow_once" && pending.allowOnce.empty()) pending.allowOnce = optId;
            if (optKind == "reject_once" && pending.rejectOnce.empty()) pending.rejectOnce = optId;
        }
    }

    if (m_bypassPermissions && !pending.allowOnce.empty()) {
        const Json reply = {
            {"jsonrpc", "2.0"},
            {"id", pending.rpcId},
            {"result", {{"outcome", {{"outcome", "selected"}, {"optionId", pending.allowOnce}}}}},
        };
        m_process.SendLine(reply.dump());
        return;
    }

    const std::string title = TextOf(toolCall, "title");
    const std::string name = title.empty() ? TextOf(toolCall, "kind") : title;
    m_permissions[key] = std::move(pending);

    out.push_back({
        "permission",
        name.empty() ? "Permission requested" : name,
        {{"requestId", key}, {"toolCall", toolCall}, {"options", options}},
    });
}

void AcpLink::Stop() {
    m_process.Stop();
    m_callbacks.clear();
    m_permissions.clear();
    m_queuedPrompts.clear();
    m_pendingEvents.clear();
    m_sessionId.clear();
    m_ready = false;
    m_turnActive = false;
    m_activePromptId = -1;
    m_status = "disconnected";
}

} // namespace aui
