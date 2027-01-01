# Contributing to A-UI

Thank you for helping improve A-UI!

## Prerequisites
- **Zig** `0.15.0+` (CI uses `0.17.1`)
- **Python 3** (3.12+ / 3.14 recommended for embedded mods)
- **CMake** (to build SDL3 into `thirdparty/sdl3-install` on first setup)
- On Linux: X11/Wayland/OpenGL dev libraries (`libgl1-mesa-dev`, `libx11-dev`, etc.)

## Build & Test
```bash
zig build                                    # Build zig-out/bin/aui & aui-update
zig build test                               # Run C++ unit tests
python3 -m unittest discover -s tests -v     # Run Python SDK, bridge, CLI & updater tests
```

## Guidelines
- Follow the rule in `AGENTS.md`: every new operation, widget, 2D/3D primitive, event, or setting **must** be exposed in:
  1. `OperationRegistry` (`src/app/app.cpp`)
  2. `python/aui_mcp.py` (`INSTRUCTIONS`)
  3. `src/agent/acp_link.cpp` (`systemPrompt.append`)
- Keep compiler flags warning-free (`-Wall -Wextra -Werror`).
- Add or update tests in `tests/` when changing SDK, services, IPC, or CLI behavior.

## Submitting a Pull Request
1. Fork the repository and create a branch from `master`.
2. Make focused, clean commits using conventional prefixes (`feat:`, `fix:`, `docs:`, `test:`, `chore:`).
3. Ensure `zig build`, `zig build test`, and `python3 -m unittest discover -s tests -v` pass.
4. Open a pull request describing what changed and why.
