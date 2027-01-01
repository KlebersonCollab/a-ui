# A-UI

Native, GPU-rendered, malleable AI agent workbench built from scratch in **C++23 + Zig + Dear ImGui (docking) + SDL3**, targeting **Linux, Windows, and macOS**.

## Features
- **100% GPU-rendered** (`SDL3 + OpenGL 3`, zero Electron, zero WebView)
- **Agnostic Agent Hub** (`AcpLink` for Antigravity, Kimi, OpenCode, Gemini + `HttpLink` for 9Router/Ollama/OpenRouter + custom `workspace/providers.json`)
- **Auto-injected MCP Server (`python/aui_mcp.py`)** exposing **33 operations**
- **Embedded Python 3.14 Mods** (`PyInitConfig`, bundled `python/runtime/` fallback, watchdog, atomic hot reload, **global + local mods**)
- **2D & Native 3D UI SDK** (`ui.text`, `ui.value`, `ui.button`, `ui.checkbox`, `ui.slider`, `ui.input`, `ui.combo`, `ui.progress`, `ui.child`, `ui.rect`, `ui.line`, `ui.circle`, `ui.text_at`, `ui.image`, `ui.viewport_3d`, `aui.on`, `aui.emit`, `aui.setting`)
- **Isolated Background Services Supervisor** (crons & continuous daemons)
- **VS Code-style Settings (`Ctrl+,`)** with per-mod settings pages
- **Integrated Terminal (`Ctrl+\``)** (`bash`/`zsh`/`sh`/`pwsh`/`powershell`/`cmd`) with ANSI cleanup
- **Chat Management** (auto-titles, persistent media thumbnails, delete chat + media cleanup, cross-chat `chat.send_to`)
- **Self-update (`aui-update`)** — local `Restart to update` + GitHub Releases check
- **Headless Host (`--headless`)** — run IPC, services, and agents without opening a window

## Quick Start
```bash
zig build
./zig-out/bin/aui --register
aui                    # opens current workspace (or `aui /path/to/project`)
aui --headless         # background host mode (no GPU window)
aui --operations       # lists all 33 exposed MCP operations as JSON
aui --safe             # safe kernel mode (no mods/services/agent)
```

## Mods: Global vs Local
- **Global:** `~/.config/a-ui/mods/` (Linux/macOS) or `%APPDATA%\A-UI\mods\` (Windows)
- **Local:** `<workspace>/mods/`
- **Install third-party mod:** call `mod.install(name="...", url="https://.../mod.py", scope="local"|"global")`

## Release CI
Tagging `git tag v0.1.0 && git push --tags` triggers `.github/workflows/release.yml`, producing Linux, Windows (with bundled CPython embeddable), and macOS release archives automatically.
