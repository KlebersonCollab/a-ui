#!/usr/bin/env python3
"""MCP server for A-UI over stdio.

Connects to the running A-UI instance over the Unix domain socket specified
in the AUI_SOCKET environment variable and dynamically exposes every operation
registered in A-UI's OperationRegistry as an MCP tool.
"""
import json
import os
import socket
import sys

PROTOCOL_VERSIONS = ("2025-03-26", "2024-11-05")
SOCKET_PATH = os.environ.get("AUI_SOCKET", "")
MCP_MODE = os.environ.get("AUI_MCP_MODE", "compact").strip().lower()

INSTRUCTIONS = """Controls A-UI, a live malleable GPU-rendered workbench (C++23 + Dear ImGui + Python 3.14).

PROGRAMMATIC TOOL CALLING (DEFAULT — 3 COMPACT TOOLS):
By default A-UI exposes 3 meta-tools to avoid context bloat and multi-turn ping-pong:
  - `aui_search(query?)`: discover any of the 43+ operations & JSON schemas on demand.
  - `aui_exec(code)`: run a Python snippet with `aui(op_name, **params)`, `aui_call(op_name, params)`, `json`, `time`, and `re` pre-bound. Chain loops/filters/UI tests in ONE turn and set `result = ...` (or `print(...)`) to return only distilled output.
  - `aui_call(method, params?)`: single direct operation call (e.g. method='ui.click_label').
FAST UI TESTING RULE:
  - NEVER ping-pong `aui_call` + `ui_screenshot` between every click (each screenshot + round-trip is slow!).
  - Batch the entire UI test flow inside ONE `aui_exec(code)` call with `time.sleep(0.35)` between clicks, verify state via `aui('ui.inspect')`, and take at most 1 `ui.screenshot` at the end if visual confirmation is needed.
  Example:
    for lbl in ["Buscar", "+ Manual", "Stats", "Minha Lista"]:
        aui("ui.click_label", label=lbl, agent="tester")
        time.sleep(0.35)
    result = [w["label"] for w in aui("ui.inspect")["widgets"] if w["kind"] == "button"]
(Set env `AUI_MCP_MODE=full` to list all 43 tools individually.)

HOW TO MUTATE THE UI (Live Python Mods):
Call `mod_write(name="<id>", code="<python>")` to save `workspace/mods/<id>.py` and hot-reload it immediately.
Available SDK inside every mod:
  import aui
  from aui import ui

  aui.panel(title, draw_fn)        # Dockable GPU panel; draw_fn() runs every frame
  aui.command(id, title, run_fn)   # Register a command
  aui.call(op_name, **params)      # Call any OperationRegistry operation (returns dict)
  aui.state                        # Persistent dict preserved across hot reloads
  aui.log(*values) / aui.warn(...) # Log to the chat timeline

Available widgets in `aui.ui` (call only inside draw_fn):
  ui.text(text)
  ui.value(label, value)
  ui.button(label, width=0) -> bool
  ui.checkbox(label, on) -> bool
  ui.slider(label, val, min, max) -> float
  ui.input(label, text) -> str
  ui.progress(fraction, overlay="")
  ui.combo(label, chosen, options) -> str
  ui.same_line()
  ui.separator()
  with ui.child(name, width=0, height=160): ...
  ui.line(x1, y1, x2, y2, color="#3b82f6", width=1.0)
  ui.rect(x, y, width, height, color="#3b82f6", border=0.0, corner=0.0)
  ui.circle(x, y, radius, color="#3b82f6", border=0.0)
  ui.text_at(x, y, text, color="#e5e7eb")
  ui.image(path, width=0, height=0)
  ui.viewport_3d(name, width=0, height=280, cubes=None, triangles=None, lines=None, points=None, grid=True, axes=True, bg="#111214")
    # Native GPU 3D viewport (drag to orbit, scroll to zoom). triangles: [[x1,y1,z1,x2,y2,z2,x3,y3,z3,"#hex"]]
  ui.table(id, headers, rows)
  ui.plot_line(label, values, height=90) / ui.plot_bar(label, values, height=90)
  ui.tooltip(text) / ui.hovered() / ui.clicked()
  ui.area() -> (x, y, w, h) / ui.mouse() -> (x, y) / ui.text_size(text) -> (w, h)
  ui.triangle(x1, y1, x2, y2, x3, y3, color, border=0)
  ui.bezier(x1, y1, x2, y2, x3, y3, x4, y4, color, width=1.5)
  with ui.tabs(name): with ui.tab(label) as open: if open: ...

EVENTS (decoupled automation without burning tokens):
  aui.on(event, handler)           # handler receives a JSON string payload
  aui.emit(event, **payload)       # wake any mod subscribed to `event`
  aui.setting(key, label, default, kind="text", choices=None)  # register mod setting in Settings UI (kinds: text/bool/number/choice)
  Built-in events: "chat_message", "mod_loaded", "frame"

EXTRA TOOLS:
- `ui_screenshot(path?)`: capture the live GPU window to PNG so you can visually inspect your own mods!
- `workspace_snapshot(message?)` / `workspace_rollback()`: safe git backup/restore of workspace/ before big edits.
- `providers_detect()`: discover installed agent CLIs (agy, claude, kimi, opencode, gemini, codex).
- `event_emit(event, payload)`: emit an event to wake subscribed Python mods.
- `terminal_run(command)` / `terminal_read(limit?)`: run commands and read output from the integrated Terminal.
- `settings_get()` / `settings_set(...)`: read/update accent, githubRepo, bypassPermissions, and modSettings.
- `panel_toggle(name, open)`: open or close any core or mod panel.
- `fs_list(path?)` / `fs_read(path)` / `git_status(path?)` / `git_diff(path?)` / `git_repos(path?)` / `git_push_all(path?)`: explore files, diffs, and monorepo submodules.
- `chat_list()` / `chat_delete(id)` / `chat_send_to(chatId, text, role?)`: manage chats and message other chats.
- `mod_install(name, url, scope?)`: install a third-party `.py` mod from an HTTPS URL (`local` or `global`).
- `ui_inspect(filter?)`: list live Python mod AND core panel widgets (Chat, Mods) with exact screen rects & centers `(cx, cy)`. Prefer this over guessing pixel coordinates from screenshots!
- `ui_click_label(label, panel?, button?, agent?, color?)`: find a live widget by label in one turn and click it with a visible named/colored agent cursor.
- `ui_move(x, y, agent?, color?)` / `ui_click(x, y, button?, agent?, color?)` / `ui_drag(x1, y1, x2, y2, button?, steps?, agent?, color?)` / `ui_scroll(dy, x?, y?)` / `ui_type(text)` / `ui_key(key)`: interact live with A-UI (multi-agent cursors supported with unique `agent` names & `#RRGGBB` colors), then confirm visually with `ui_screenshot`.

PYTHON MOD `aui.ui` WIDGETS:
- Basic: `text`, `text_colored`, `value`, `button`, `checkbox`, `radio_button`, `slider`, `slider_int`, `drag_float`, `input(label, value, hint='')`, `input_multiline`, `input_int`, `input_float`, `combo`, `color_edit`, `selectable`, `progress`, `table`, `plot_line`, `plot_bar`, `image`, `code_view`, `diff_view`, `code_editor`.
- Layout: `same_line`, `separator`, `spacing`, `dummy`, `indent`/`unindent`, `align_text`, `columns(count, id, border)`/`next_column()`, `collapsing_header`, `with ui.group():`, `with ui.child(name, w, h, border):`, `with ui.tabs(name): with ui.tab(label) as open:`, `with ui.tree_node(label, default_open, leaf, selected) as open:`, `with ui.disabled(cond):`.
- Popups/menus: `open_popup(id)`, `close_current_popup()`, `with ui.popup(id) as open:`, `with ui.context_menu(id) as open:`, `with ui.modal(title, close_button) as open:`, `menu_item(label, shortcut, selected, enabled)`, `tooltip(text)`.
- Interactivity/style: `invisible_button(id, w, h)`, `drag_drop_source(tag, payload, preview='')`, `drag_drop_target(tag)`, `hovered`/`is_item_hovered`, `clicked`, `area`, `avail_size`, `cursor_screen_pos`, `text_size`, `mouse`, `mouse_down(btn)`, `mouse_clicked(btn)`, `mouse_wheel()`, `key_pressed('enter'|'ctrl+s'|...)`, `push_color`/`pop_color`, `push_style_var`/`pop_style_var`, `push_font('regular'|'bold'|'mono', size=0)`/`pop_font`, `push_id`/`pop_id`.
- 2D: `line`, `rect`, `rect_gradient`, `circle`, `ellipse`, `arc`, `pie`, `triangle`, `bezier`, `polyline(points, color, width, closed)`, `polygon(points, color, border)`, `text_at`, `push_clip`/`pop_clip`, `with ui.clip_rect(x, y, w, h):`, `with ui.canvas(name, w, h, bg, border, pan_zoom=True) as c:` (local coords + pan/zoom + `c.line/rect/circle/ellipse/arc/pie/polygon/polyline/bezier/triangle/rect_gradient/text/to_screen/to_world`).
- 3D: `viewport_3d(name, w, h, cubes=, spheres=, cylinders=, cones=, planes=, triangles=, lines=, points=, labels=, grid=True, axes=True, wireframe=False, bg=, camera=)` (returns `{"hovered", "picked", "camera"}`; orbit/pan/zoom/R-reset; directional shading; `#RRGGBBAA` alpha) and `load_obj(path, scale, offset, color)`.

MARKETPLACE-COMPATIBLE MOD FORMAT:
When creating a shareable/marketplace mod, include module docstring metadata at the top:
  '''
  name: My Mod
  id: my_mod
  version: 0.1.0
  description: Short description
  author: Author Name
  '''
Use `aui.setting(...)` for user-configurable values so they appear in Settings automatically.

RULES:
- NEVER block inside draw_fn() (no subprocess.run, no network I/O, no time.sleep). The watchdog interrupts calls >1.5s.
- For polling, crons, HTTP backends, or shell commands (like checking quotas), ALWAYS register the worker with `service_create` (which writes the required `<name>.json` manifest in `workspace/services/` — dropping only a `.py` file will NOT be discovered). Write its result to a JSON file in workspace/, and read that file in the mod (throttled with time.time()).
- Global directories: `~/.config/a-ui/{mods,services,config.json}` (Windows: `%APPDATA%/A-UI/`). Local `workspace/{mods,services}/` take precedence; `githubRepo`, `autoCheckUpdates`, and `dismissedRegister` persist globally in `config.json`.
- Standalone packaging (`app.json` beside the `aui` executable): optional manifest fields `name`, `icon`, `workspace`, `width`, `height`, `accent`, `githubRepo`, `showChat`, `showWorkbench`, `showMenuBar`, `showSidebar`, `includeGlobals`, `enableAgent`, `offerRegister` (reported via `app.status` -> `manifest`). Use `workspace_build(targetOs="current"|"linux-x64"|"windows-x64"|"macos-arm64", iconPath=..., showSidebar=..., mods=[...], ...)` (or Workspace -> Build Standalone App...) to package the current workspace + runtime template + `app.json` into a distributable folder and optional `.zip`/`.tar.gz` archive.
- App scaffolding: use `workspace_new_app(id, title, withService=False, withManifest=True)` (or Workspace -> New App / Mod...) to create a clean marketplace-compatible mod with optional worker service and `app.json`.
- Marketplace export: use `workspace_export_marketplace(id, name, version, author, category, description, bundleUrl, outDir)` (or Workspace -> Export to Marketplace...) to emit `<id>.zip` + `registry-entry.json`. Marketplace entries with `bundleUrl` (optional `sha256`) install directly as multi-file bundles into `workspace/` (or global config dir), and remote `iconUrl` PNGs are downloaded & cached automatically.
- Use `registry_list` to discover all operations, `mod_list` to verify mods loaded without errors, and `service_list` / `service_logs` to verify services.
- Note: use exact MCP tool names with underscores (e.g. `mod_write`, `service_create`, `ui_theme_set_accent`)."""


_OP_ALIASES = {}


def _resolve_method(method):
    if "." in method or not method:
        return method
    if not _OP_ALIASES:
        try:
            res = _raw_aui_call("registry.list")
            ops = res.get("operations", []) if isinstance(res, dict) else []
            for op in ops:
                name = op.get("name", "")
                if name:
                    _OP_ALIASES[name.replace(".", "_")] = name
        except Exception:
            pass
    return _OP_ALIASES.get(method, method)


def _raw_aui_call(method, params=None):
    if not SOCKET_PATH:
        raise RuntimeError("AUI_SOCKET is not set")
    payload = json.dumps({"method": method, "params": params or {}}) + "\n"
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as sock:
        sock.settimeout(10.0)
        sock.connect(SOCKET_PATH)
        sock.sendall(payload.encode("utf-8"))
        chunks = []
        while True:
            data = sock.recv(65536)
            if not data:
                break
            chunks.append(data)
            if b"\n" in data:
                break
    raw = b"".join(chunks).decode("utf-8", "replace").strip()
    if not raw:
        raise RuntimeError("Empty response from A-UI")
    reply = json.loads(raw)
    if not reply.get("ok"):
        raise RuntimeError(reply.get("error", "Unknown A-UI error"))
    return reply.get("result")


def aui_call(method, params=None):
    return _raw_aui_call(_resolve_method(method), params)


def search_ops(query=""):
    res = aui_call("registry.list")
    ops = res.get("operations", []) if isinstance(res, dict) else []
    q = (query or "").strip().lower()
    if not q:
        return [{"name": op["name"], "description": op.get("description", ""), "readOnly": bool(op.get("readOnly", False))} for op in ops]
    tokens = q.split()
    hits = []
    for op in ops:
        hay = (op.get("name", "") + " " + op.get("description", "")).lower()
        if all(t in hay for t in tokens):
            hits.append({
                "name": op["name"],
                "description": op.get("description", ""),
                "inputSchema": op.get("inputSchema", {"type": "object", "properties": {}}),
                "readOnly": bool(op.get("readOnly", False)),
            })
    return hits


def exec_programmatic(code):
    """Execute a Python snippet with `aui(method, **params)`, `json`, `time`, `re` pre-bound."""
    import io
    import re
    import time
    from contextlib import redirect_stdout

    def call_helper(method, **params):
        return aui_call(method, params)

    ns = {
        "aui": call_helper,
        "aui_call": aui_call,
        "json": json,
        "time": time,
        "re": re,
        "result": None,
    }
    buf = io.StringIO()
    with redirect_stdout(buf):
        exec(compile(code, "<aui_exec>", "exec"), ns, ns)
    out = buf.getvalue().strip()
    if ns.get("result") is not None:
        return {"result": ns["result"], "stdout": out} if out else ns["result"]
    return out if out else {"ok": True}


COMPACT_TOOLS = [
    {
        "name": "aui_search",
        "description": "Search A-UI's 43+ operations on demand (Tool Search). Empty query returns compact name/description index; pass keywords (e.g. 'ui click', 'mod', 'service', 'git') to get full JSON schemas.",
        "inputSchema": {
            "type": "object",
            "properties": {"query": {"type": "string", "description": "Optional space-separated keywords."}},
            "additionalProperties": False,
        },
        "annotations": {"readOnlyHint": True},
    },
    {
        "name": "aui_exec",
        "description": "Programmatic Tool Calling (PTC): run a Python snippet with `aui(op_name, **params)`, `aui_call(op_name, params)`, `json`, `time`, and `re` pre-bound. Loop, filter, wait, and chain multi-step UI/mod/service workflows in ONE turn; set `result = ...` or `print(...)` to return only distilled output.",
        "inputSchema": {
            "type": "object",
            "properties": {"code": {"type": "string", "description": "Python code to execute."}},
            "required": ["code"],
            "additionalProperties": False,
        },
        "annotations": {"readOnlyHint": False},
    },
    {
        "name": "aui_call",
        "description": "Call a single A-UI operation directly (e.g. method='ui.click_label' or 'mod.list', params={...}). Use `aui_search` first if unsure of params.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "method": {"type": "string"},
                "params": {"type": "object"},
            },
            "required": ["method"],
            "additionalProperties": False,
        },
        "annotations": {"readOnlyHint": False},
    },
]


def list_tools():
    res = aui_call("registry.list")
    ops = res.get("operations", []) if isinstance(res, dict) else []
    tools = []
    for op in ops:
        tools.append({
            "name": op["name"].replace(".", "_"),
            "description": op.get("description", ""),
            "inputSchema": op.get("inputSchema", {"type": "object", "properties": {}}),
            "annotations": {"readOnlyHint": bool(op.get("readOnly", False))},
            "_aui_name": op["name"],
        })
    return tools


def send(msg):
    sys.stdout.write(json.dumps(msg) + "\n")
    sys.stdout.flush()


def main():
    tool_map = {}

    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            req = json.loads(line)
        except Exception:
            continue

        msg_id = req.get("id")
        method = req.get("method", "")
        params = req.get("params") or {}

        if msg_id is None:
            continue

        if method == "initialize":
            client_ver = params.get("protocolVersion", PROTOCOL_VERSIONS[0])
            ver = client_ver if client_ver in PROTOCOL_VERSIONS else PROTOCOL_VERSIONS[0]
            send({
                "jsonrpc": "2.0",
                "id": msg_id,
                "result": {
                    "protocolVersion": ver,
                    "capabilities": {"tools": {"listChanged": True}},
                    "serverInfo": {"name": "a-ui", "version": "0.1.11"},
                    "instructions": INSTRUCTIONS,
                },
            })
        elif method == "tools/list":
            if MCP_MODE != "full":
                send({"jsonrpc": "2.0", "id": msg_id, "result": {"tools": COMPACT_TOOLS}})
            else:
                try:
                    tools = list_tools()
                    tool_map = {t["name"]: t["_aui_name"] for t in tools}
                    public = [{k: v for k, v in t.items() if k != "_aui_name"} for t in tools]
                    send({"jsonrpc": "2.0", "id": msg_id, "result": {"tools": public}})
                except Exception as exc:
                    send({"jsonrpc": "2.0", "id": msg_id, "error": {"code": -32000, "message": str(exc)}})
        elif method == "tools/call":
            name = params.get("name", "")
            args = params.get("arguments") or {}
            try:
                if name == "aui_search":
                    result = search_ops(args.get("query", ""))
                elif name == "aui_exec":
                    result = exec_programmatic(args.get("code", ""))
                elif name == "aui_call":
                    target = str(args.get("method", "")).strip()
                    result = aui_call(target, args.get("params") or {})
                else:
                    aui_name = tool_map.get(name, name)
                    if not tool_map:
                        try:
                            tools = list_tools()
                            tool_map = {t["name"]: t["_aui_name"] for t in tools}
                            aui_name = tool_map.get(name, name)
                        except Exception:
                            pass
                    result = aui_call(aui_name, args)
                send({
                    "jsonrpc": "2.0",
                    "id": msg_id,
                    "result": {
                        "content": [{"type": "text", "text": json.dumps(result, indent=2, ensure_ascii=False)}],
                        "isError": False,
                    },
                })
            except Exception as exc:
                send({
                    "jsonrpc": "2.0",
                    "id": msg_id,
                    "result": {
                        "content": [{"type": "text", "text": f"Error: {exc}"}],
                        "isError": True,
                    },
                })
        elif method == "ping":
            send({"jsonrpc": "2.0", "id": msg_id, "result": {}})
        else:
            send({"jsonrpc": "2.0", "id": msg_id, "error": {"code": -32601, "message": f"Method not found: {method}"}})


if __name__ == "__main__":
    main()
