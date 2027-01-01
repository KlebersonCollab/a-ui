# Publishing to the A-UI Marketplace

A-UI's Marketplace reads `marketplace/registry.json` directly from GitHub (`raw.githubusercontent.com`), so new entries appear immediately without needing a new binary release.

## 1. Export your workspace

Inside A-UI, open **Workspace -> Export to Marketplace...** (or call `workspace.export_marketplace` via MCP). It generates:

- `<id>.zip` — clean bundle (`mods/`, `services/`, custom Python packages; skips `.git`, `.agents`, `.specs`, `chats`, `tests`, `dist`, `data/`, `__pycache__`, `*.pyc`, and `antigravity_quota*`).
- `registry-entry.json` — ready to append to the JSON array in `marketplace/registry.json`.

## 2. Host the bundle & icon

- Upload `<id>.zip` to a GitHub Release (recommended) or place it in `marketplace/<id>.zip`.
- Optionally place a 256×256 PNG icon in `marketplace/icons/<id>.png`.

## 3. Add your entry to `marketplace/registry.json`

Append (do **not** replace) the object from `registry-entry.json` into the JSON array:

```json
{
  "id": "my_app",
  "name": "My App",
  "version": "1.0.0",
  "author": "YourName",
  "category": "Apps",
  "icon": "MA",
  "iconUrl": "https://raw.githubusercontent.com/KlebersonCollab/a-ui/master/marketplace/icons/my_app.png",
  "accent": "#3b82f6",
  "tags": ["bundle", "app"],
  "description": "Short description.",
  "bundleUrl": "https://github.com/OWNER/REPO/releases/latest/download/my_app.zip",
  "sha256": "<optional sha256 hex of the zip>",
  "services": []
}
```

- Single-file `.py` mods continue to use `"url"` instead of `"bundleUrl"`.
- Remote `iconUrl` PNGs are downloaded and cached automatically in `~/.cache/a-ui/marketplace-icons/` (Windows: `%LOCALAPPDATA%\A-UI\marketplace-icons\`).
- If `"sha256"` is provided, A-UI verifies the archive before extracting.
- Background services using `"command": "python3"` automatically resolve to the bundled `python/runtime/python.exe` on Windows.
