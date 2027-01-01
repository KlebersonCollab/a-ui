# Changelog

All notable changes to A-UI are documented here.

## [v0.2.12] - 2027-01-01
- fix(fs): fall back to `app.Options().workspace` when `fs.list` receives empty or missing `"workspace"` path (prevents error loops when opening projects via `aui .`)
- fix(marketplace): change `file_browser_git_diff.py` default root path from `"workspace"` to `"."`

## [v0.2.11] - 2027-01-01
- fix(standalone): prevent accidental closing/bricking of mod panels in standalone mode (`frameless` forces `panel.open = true` and hides close `×`)
- feat(pack): add `includeGlobals` flag in `app.json` (defaults to `false` when `showWorkbench: false`) so standalone apps don't load personal global mods/services
- feat(pack): add per-mod selection checkboxes in `Build Standalone App...` modal and `mods` array parameter in `workspace.build`

## [v0.2.10] - 2027-01-01
- feat(ui): add VS Code-style shell with vector Activity Bar, collapsible persistent Sidebar (`Ctrl+B`, Chats/Mods/Services/Registry with right-click delete), and Status Bar
- feat(ui): add unified borderless window (`SDL_WINDOW_BORDERLESS` + `SDL_SetWindowHitTest` drag/resize + custom minimize/maximize/close buttons)
- feat(ui): redesign top menu bar with centered Command Center (`Ctrl+K`) pill, zero redundancy (`A-UI View Workspace`), and clean title-only bar for standalone apps
- feat(chat): redesign Chat in Claude Code / VS Code style with borderless airy assistant replies, unified rounded composer card, responsive `Provider`/`Model`/`Mode` selector pills, and removed redundant GPU status footer
- feat(pack): add `showSidebar` option to `app.json`, `Build Standalone App...` modal, `workspace.build`, and `app.status`
- fix(ui): remove extra top gap under custom title bar, refine docking separator/preview polish, and pass `frameless` flag to `ModHost::DrawPanels()` in standalone mode

## [v0.2.9] - 2027-01-01
- feat(win32): enable Named Pipe IPC on Windows with 64-bit safe `intptr_t` handle storage in `RemoteChannel`
- feat(win32): auto-resolve `python3`/`python` service commands to bundled `python/runtime/python.exe` in `ServiceSupervisor`
- feat(marketplace): add cache-busting (`?t=<epoch>`) and Windows fetch support in `Refresh`, plus optional `sha256` verification for `bundleUrl` installs
- feat(pack): add optional `Icon PNG` field to `Build Standalone App...` (`iconPath` in `workspace.build`)
- feat(dev): add `Workspace -> New App / Mod...` scaffold wizard (`workspace.new_app`) and inline `Ask Agent to Fix` button for mod errors
- chore(ci): skip `CI` workflow on `chore(release):` commits and add `docs/marketplace.md`

## [v0.2.8] - 2027-01-01
- fix(marketplace): asynchronously download and cache remote `iconUrl` PNGs into `~/.cache/a-ui/marketplace-icons/` (Windows: `%LOCALAPPDATA%\A-UI\marketplace-icons\`) so newly published Marketplace icons render without rebuilding

## [v0.2.7] - 2027-01-01
- feat(marketplace): add `Workspace -> Export to Marketplace...` UI modal and `workspace.export_marketplace` operation (generates `<id>.zip` + `registry-entry.json`)
- feat(marketplace): support multi-file `bundleUrl` `.zip` installs in the Marketplace panel (reloads mods and services automatically)
- feat(marketplace): publish `Lista de Animes PT-BR` (`animelist`) bundle and icon to the official Marketplace catalog

## [v0.2.6] - 2027-01-01
- feat(pack): add standalone runtime manifest support (`app.json` beside the executable for name, icon, workspace, window size, accent, githubRepo, showChat, showWorkbench, showMenuBar, enableAgent, offerRegister)
- feat(pack): add `Workspace -> Build Standalone App...` UI modal and `workspace.build` OperationRegistry op with target OS selector (`current`, `linux-x64`, `windows-x64`, `macos-arm64`), cached GitHub Release runtime templates, smart filtering, and `.zip`/`.tar.gz` archiving
- fix(pack): resolve `options.workspace` with `weakly_canonical` on startup so `aui .` never emits an empty tar member name
- fix(layout): add `ModHost::PanelWindowIds()` and auto-dock mod panels full-screen with `AutoHideTabBar` in standalone app-only mode (`showChat: false && showWorkbench: false`)

## [v0.2.5] - 2027-01-01
- feat(update): implement full Windows self-update support (detached `CreateProcessA` updater launch, hidden download/extract via bundled Python or PowerShell, and `CheckForRemoteUpdateAsync` on Windows)
- fix(update): harden `aui-update` with `MoveFileExW` retry, restart-only path detection, and syncing of `marketplace/` and `SDL3.dll` (Windows)
- fix(win32): `#undef StartService` after `<windows.h>` to avoid MinGW macro collision with `ServiceSupervisor::StartService`

## [v0.2.4] - 2027-01-01
- feat(chat): redesign chat timeline with rounded message cards, left accent stripes, collapsible `Tool`/`Thinking` pills, rounded composer, and animated 3-dot loading indicator with elapsed timer
- feat(marketplace): redesign Marketplace cards with real generated PNG icons (`marketplace/icons/`), proper indentation, rounded category/`service` pills, case-insensitive tag search, and bundle `marketplace/` in `build.zig`

## [v0.2.3] - 2027-01-01
- fix(utf8): add `TruncateUtf8()` for all text truncations and use `json::error_handler_t::replace` in `SaveActiveChat()` to prevent crashes on multi-byte characters (`invalid UTF-8 byte ... 0x2E`)

## [v0.2.2] - 2027-01-01
- fix(mcp): auto-resolve underscore operation aliases (e.g. `mod_list` -> `mod.list`) in `aui_mcp.py`
- docs(mcp): add `FAST UI TESTING RULE` to `python/aui_mcp.py` and `src/agent/acp_link.cpp` to batch UI tests in a single `aui_exec` call

## [v0.2.1] - 2027-01-01
- fix(release): build GitHub Release binaries with `-Dcpu=baseline` to prevent `SIGILL` (illegal instruction) crashes on CPUs older/different from the Actions runner

## [v0.2.0] - 2027-01-01
- feat(mcp): adopt Programmatic Tool Calling (PTC) as default `AUI_MCP_MODE=compact`, reducing upfront MCP tools from 43 to 3 (`aui_search`, `aui_exec`, `aui_call`); keep `AUI_MCP_MODE=full` for compatibility
- feat(ui-automation): add `ui.click_label` one-turn clicking, `ui.inspect` support for core panels (`Chat`, `Mods`), and named/colored multi-agent cursors (43 total MCP operations)
- docs: document default PTC workflow in `AGENTS.md`, `python/aui_mcp.py`, and `src/agent/acp_link.cpp`

## [v0.1.11] - 2027-01-01
- feat(ui-automation): add `ui.inspect` live widget rect inspector and visible agent input automation (`ui.move`, `ui.click`, `ui.drag`, `ui.scroll`, `ui.type`, `ui.key`) with animated cursor & click ripple (42 total MCP operations)
- perf(chat): cache `ListChats` for 2s to eliminate per-frame JSON disk reads

## [v0.1.10] - 2027-01-01
- fix(updater): check GitHub latest release via redirect URL instead of rate-limited `api.github.com` endpoint (avoids HTTP 403)

## [v0.1.9] - 2027-01-01
- test: add comprehensive Python SDK (99.46% line coverage), MCP/HTTP bridge, CLI & updater integration tests, and C++ unit tests (`zig build test`) (918e7c2)
- fix(main): flush stdout on headless startup message so piped callers receive it immediately (918e7c2)

## [v0.1.8] - 2027-01-01
- fix(paths): resolve `lucide.ttf` beside executable via `SDL_GetBasePath()` and guard `marketplace/registry.json` check with `std::error_code` (438baf0)

## [v0.1.7] - 2027-01-01
- fix(layout): save and load ImGui `layout.ini` from the active workspace instead of hardcoded `workspace/layout.ini` (847cec6)

## [v0.1.6] - 2027-01-01
- feat(ui,2d,3d): add full UI widget suite (layout, popups/modals, advanced inputs, drag & drop, font sizing, style vars), 2D primitives + pan/zoom `ui.canvas`, and OpenGL 3 FBO + 24-bit Z-buffer 3D viewport with GLSL directional shading (ab87b44)
- fix: persist global config (`config.json`), fix updater restart (`getpid()` before `fork()`, absolute workspace), and add global services + on-demand rescanning (8124dc5)

## [v0.1.5] - 2027-01-01
- fix(mods): resolve real executable path via OS API (`/proc/self/exe`, `_NSGetExecutablePath`, `GetModuleFileNameW`) and fall back to global mods in `ReloadMod` (74ed564)

## [v0.1.4] - 2027-01-01
- fix(mods): deduplicate local vs global mods by name to stop reload spam loop (b8916f2)
- feat(git): add `git.repos` and `git.push_all` operations (35 total) (bd841c8)

## [v0.1.3] - 2027-01-01
- fix(ci): link macOS Metal/QuartzCore/UTType frameworks and use SDL3.dll on Windows (7d4badb)

## [v0.1.2] - 2027-01-01
- feat(marketplace): add antigravity_quota mod + cron service bundle to registry (0656383)
- feat(marketplace): install/update/uninstall bundled services alongside mods (e86167b)
- feat(marketplace): add file_browser_git_diff mod and register in registry.json (9abcc80)

## [v0.1.1] - 2027-01-01
- docs: enforce expose-to-agent rule in AGENTS.md and update systemPrompt with all UI/2D/3D APIs (85bba62)
- fix(ci): install Linux SDL3 dev deps, normalize Windows SDL3-static.lib, use Zig 0.17.1 (4a6a4b6)
- feat: add table, plots, tabs, tooltips, area/mouse/text_size, 2D triangle/bezier, and 3D triangles (9c865c8)
- feat: add visual Marketplace panel, registry.json, and multi-tab Chat bar (3fb5b37)

## [v0.1.0] - 2027-01-01
- docs: add AGENTS.md release tag guideline (fcb3597)
- docs: expose full 33-op guide and marketplace mod format to agent prompts (98d8ab6)
- feat: add first-run Register A-UI offer modal (89f7cc9)
- feat: add code_view widget and expose it to Python mods (295efa4)
- chore: expand .gitignore for runtime workspace data, backups, and OS files (f329c69)
- feat: add mod.install, chat.send_to, ANSI cleanup, --headless host mode, and updated README (33 ops) (e2f9cdb)
- feat: expose terminal.read, settings.get, settings.set, and panel.toggle (31 total ops) (bd9f5d2)
- feat: add integrated Terminal panel (bash/zsh/sh/powershell) and terminal.run op (a0c46d1)
- feat: VS Code-style 2-column Settings hub with per-mod settings API (f8dfbd9)
- feat: add Settings panel (Ctrl+,) and settings.open operation (6552f41)
- feat: add bundled python runtime fallback, global mods, GitHub release CI, and update check (39c13d6)
- feat: add native GPU 3D viewport (ui.viewport_3d) for Python mods (ab904f0)
- feat: add snippet selection/copy, HTML rendering, and fs/git operations (4a5527b)
- feat: add build.zig.zon, aui-update companion binary, and Restart to update (75525c9)
- feat: initial A-UI release (GPU UI, ACP, MCP, Python 3.14 mods, services, HttpLink, chat management) (a4ff081)
