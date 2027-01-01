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

INSTRUCTIONS = """Controls A-UI, a live malleable GPU-rendered workbench (C++23 + Dear ImGui + Python 3.14).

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
- For polling, crons, HTTP backends, or shell commands (like checking quotas), create an isolated background worker with `service_create`, write its result to a JSON file in workspace/, and read that file in the mod (throttled with time.time()).
- Use `registry_list` to discover all operations, `mod_list` to verify mods loaded without errors, and `service_list` / `service_logs` to verify services.
- Note: use exact MCP tool names with underscores (e.g. `mod_write`, `service_create`, `ui_theme_set_accent`)."""


def aui_call(method, params=None):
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
                    "serverInfo": {"name": "a-ui", "version": "0.1.0"},
                    "instructions": INSTRUCTIONS,
                },
            })
        elif method == "tools/list":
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
            aui_name = tool_map.get(name, name)
            if not tool_map:
                try:
                    tools = list_tools()
                    tool_map = {t["name"]: t["_aui_name"] for t in tools}
                    aui_name = tool_map.get(name, name)
                except Exception:
                    pass
            try:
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
