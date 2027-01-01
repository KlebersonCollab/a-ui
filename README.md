<p align="center">
  <img src="assets/icon.png" alt="A-UI" width="96" />
</p>

<h1 align="center">A-UI</h1>

<p align="center">
  Native, GPU-rendered, malleable AI agent workbench built from scratch in <strong>C++23 + Zig + Dear ImGui (docking) + SDL3</strong>, targeting <strong>Linux, Windows, and macOS</strong>.
</p>

<p align="center">
  <a href="https://github.com/KlebersonCollab/a-ui/releases"><img src="https://img.shields.io/github/v/release/KlebersonCollab/a-ui?style=flat-square&color=3b82f6" alt="Release" /></a>
  <a href="https://github.com/KlebersonCollab/a-ui/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/KlebersonCollab/a-ui/ci.yml?branch=master&style=flat-square&label=CI" alt="CI" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-Apache--2.0-green?style=flat-square" alt="Apache-2.0 License" /></a>
  <img src="https://img.shields.io/badge/platforms-Linux%20%7C%20Windows%20%7C%20macOS-informational?style=flat-square" alt="Platforms" />
</p>

> **A symbiotic native GPU host for AI agents.**  
> Bring any agent (ACP, MCP, or OpenAI-compatible HTTP) — A-UI gives it:
> - **Hands:** build and hot-reload live Python UI/2D/3D mods, isolated background services, and run terminal/git ops.
> - **Eyes:** inspect exact live widget rects (`ui.inspect`) and capture GPU screenshots (`ui.screenshot`).
> - **Touch:** move a visible cursor, click with ripple feedback, drag, scroll, type, and test its own UI (`ui.move`, `ui.click`, `ui.drag`, `ui.scroll`, `ui.type`, `ui.key`).
> - **Memory:** workspace-isolated chats/layouts plus global mods, services, and config (`~/.config/a-ui/`).

## Features
- **100% GPU-rendered** (`SDL3 + OpenGL 3`, zero Electron, zero WebView)
- **Agnostic Agent Hub** (`AcpLink` for Antigravity, Kimi, OpenCode, Gemini + `HttpLink` for 9Router/Ollama/OpenRouter + custom `workspace/providers.json`)
- **Auto-injected MCP Server (`python/aui_mcp.py`)** exposing **43 operations** via **Programmatic Tool Calling** (`aui_search`, `aui_exec`, `aui_call` by default; `AUI_MCP_MODE=full` optional)
- **Embedded Python 3.14 Mods** (`PyInitConfig`, bundled `python/runtime/` fallback, watchdog, atomic hot reload, **global + local mods**)
- **Complete UI, 2D & 3D Python SDK (`aui.ui`):**
  - **UI:** inputs (`hint`, multiline, int, float, slider, drag, color picker, radio, combo), tables, plots, tabs, `code_view`, `diff_view`, `code_editor`, `group`, `columns`, `collapsing_header`, `tree_node`, `disabled`, `popup`, `context_menu`, `modal`, `menu_item`, `drag_drop_source`/`target`, `invisible_button`, mouse/key state, `push_style_var`, `push_font(kind, size)`, `push_id`
  - **2D:** `line`, `rect`, `rect_gradient`, `circle`, `ellipse`, `arc`, `pie`, `triangle`, `bezier`, `polyline`, `polygon`, `text_at`, `image`, `clip_rect`, and interactive pan/zoom `ui.canvas`
  - **3D:** OpenGL 3 **FBO + 24-bit Z-buffer + GLSL directional shading** (with portable `ImDrawList` fallback), `cubes`, `spheres`, `cylinders`, `cones`, `planes`, `triangles`, `lines`, `points`, `labels`, `wireframe`, alpha `#RRGGBBAA`, `.obj` loader (`ui.load_obj`), orbit/pan/zoom/reset camera presets, and object picking
- **Isolated Background Services Supervisor** (crons & continuous daemons, **global + local** with on-demand rescan)
- **VS Code-style Settings (`Ctrl+,`)** with per-mod settings pages and **global persistence** (`config.json`)
- **Integrated Terminal (`Ctrl+\``)** (`bash`/`zsh`/`sh`/`pwsh`/`powershell`/`cmd`) with ANSI cleanup
- **Chat Management** (auto-titles, persistent media thumbnails, delete chat + media cleanup, cross-chat `chat.send_to`)
- **Workspace-isolated Layout** (`<workspace>/layout.ini`)
- **Self-update (`aui-update`)** — local `Restart to update` + GitHub Releases check & safe atomic binary swap
- **Headless Host (`--headless`)** — run IPC, services, and agents without opening a window

## Quick Start
```bash
zig build
./zig-out/bin/aui --register
aui                    # opens current workspace (or `aui /path/to/project`)
aui --headless         # background host mode (no GPU window)
aui --operations       # lists all 43 exposed MCP operations as JSON
aui --safe             # safe kernel mode (no mods/services/agent)
```

## Global vs Local Directories
- **Global config:** `~/.config/a-ui/config.json` (Linux/macOS) or `%APPDATA%\A-UI\config.json` (Windows) — persists `githubRepo`, `autoCheckUpdates`, and `dismissedRegister`
- **Global mods:** `~/.config/a-ui/mods/` (or `%APPDATA%\A-UI\mods\`)
- **Global services:** `~/.config/a-ui/services/` (or `%APPDATA%\A-UI\services\`)
- **Local (takes precedence):** `<workspace>/mods/`, `<workspace>/services/`, `<workspace>/state.json`, `<workspace>/layout.ini`
- **Install third-party mod:** call `mod.install(name="...", url="https://.../mod.py", scope="local"|"global")`

## Tests
```bash
zig build test                               # C++ unit tests (registry, IPC, process, services, Python mod host)
python3 -m unittest discover -s tests -v     # Python SDK (UI/2D/3D), MCP/HTTP bridges, CLI & updater integration
```

## Release CI
Tagging `git tag v0.1.9 && git push --tags` triggers `.github/workflows/release.yml`, producing Linux, Windows (with bundled CPython embeddable), and macOS release archives automatically.
