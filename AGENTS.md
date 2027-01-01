# A-UI Guidelines

## Always Expose Everything to the Agent
- Every new operation, widget, 2D/3D primitive, event, or setting added to A-UI **must** be exposed in:
  1. `OperationRegistry` (`src/app/app.cpp`) so `python/aui_mcp.py` exposes it automatically via MCP (`aui_search` / `aui_exec` / `aui_call` in default `compact` PTC mode, or directly in `AUI_MCP_MODE=full`).
  2. `python/aui_mcp.py` (`INSTRUCTIONS`) for all MCP/ACP agents.
  3. `src/agent/acp_link.cpp` (`systemPrompt.append`) for Antigravity.

## MCP Default Mode (Programmatic Tool Calling)
- `python/aui_mcp.py` defaults to `AUI_MCP_MODE=compact`, exposing only 3 meta-tools (`aui_search`, `aui_exec`, `aui_call`) to avoid context bloat and multi-turn ping-pong.
- Prefer chaining multi-step UI/mod/service workflows inside a single `aui_exec(code)` call and returning only the distilled `result`.

## Releases & Tags
- The GitHub Actions workflow (`.github/workflows/release.yml`) builds Linux, Windows (with bundled CPython embeddable), and macOS artifacts on `v*` tags or manual `workflow_dispatch`.
- After any `git push` that changes the app and needs a rebuild/release, **always ask the user if they want to create and push a new `v*` tag** (e.g., `git tag v0.1.1 && git push --tags`) to trigger the release workflow.
