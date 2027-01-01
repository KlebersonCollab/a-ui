# A-UI

Native, GPU-rendered, malleable agent workbench built from scratch in **C++23 + Zig + Dear ImGui (docking) + SDL3**, targeting **Linux, Windows, and macOS**.

## Phase 1 Status
- GPU-rendered dockable UI (`SDL3 + OpenGL 3` behind `platform/gpu.h`)
- Agnostic `AgentLink` interface ready for ACP (`agy acp --stdio`, Kimi, OpenCode, Gemini), Claude, and HTTP (9Router)
- Single `OperationRegistry` (`--operations`) exposed to UI, mods, CLI, and future MCP server
- Cross-platform `ChildProcess` wrapper (`POSIX` ready; `Win32` pipe backend in Phase 2)
- CLI ergonomics: `aui --register`, `aui --operations`, `aui --safe`, `aui [workspace]`

## Build
```bash
zig build
./zig-out/bin/aui --operations
./zig-out/bin/aui --register
aui
```

## Roadmap
1. **Phase 1 (done):** GPU kernel, dockspace, chat UI, operation registry, CLI
2. **Phase 2:** `AcpLink` (JSON-RPC 2.0 over stdio) connecting Antigravity (`agy acp --stdio`)
3. **Phase 3:** `python/aui_mcp.py` auto-injected into ACP sessions
4. **Phase 4:** Embedded Python 3.14 (`PyInitConfig`) mods with hot reload + watchdog
5. **Phase 5:** Isolated background services supervisor (crons, backends, watchers)
6. **Phase 6:** Additional providers (Claude, Kimi, OpenCode, 9Router)
