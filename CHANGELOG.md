# Changelog

All notable changes to A-UI are documented here.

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
