import os
from datetime import datetime
import aui
from aui import ui

PANEL_TITLE = "Navegador de Arquivos & Git Diff"
MOD_NAME = "file_browser_git_diff"
MAX_OPEN_TABS = 10
MAX_TREE_DEPTH = 6

# ── Configurações registradas na janela Settings (Ctrl+,) ──────────────────
_DEFAULTS = {
    "default_root": "workspace",
    "default_mode": "explorer",
    "sidebar_width": 240.0,
    "max_open_tabs": 10,
    "max_tree_depth": 6,
    "show_status_bar": True,
    "show_breadcrumbs": True,
    "show_indent_guides": True,
    "show_git_badges": True,
}

if hasattr(aui, "setting"):
    _DEFAULTS["default_root"] = str(aui.setting("default_root", "Pasta inicial padrão", "workspace", kind="text"))
    _DEFAULTS["default_mode"] = str(aui.setting("default_mode", "Modo inicial", "explorer", kind="choice", choices=["explorer", "diff"]))
    _DEFAULTS["sidebar_width"] = float(aui.setting("sidebar_width", "Largura da barra lateral (px)", 240.0, kind="number"))
    _DEFAULTS["max_open_tabs"] = int(aui.setting("max_open_tabs", "Máximo de abas abertas", 10, kind="number"))
    _DEFAULTS["max_tree_depth"] = int(aui.setting("max_tree_depth", "Profundidade máxima da árvore", 6, kind="number"))
    _DEFAULTS["show_status_bar"] = bool(aui.setting("show_status_bar", "Mostrar barra de status", True, kind="bool"))
    _DEFAULTS["show_breadcrumbs"] = bool(aui.setting("show_breadcrumbs", "Mostrar breadcrumbs", True, kind="bool"))
    _DEFAULTS["show_indent_guides"] = bool(aui.setting("show_indent_guides", "Mostrar guias de indentação", True, kind="bool"))
    _DEFAULTS["show_git_badges"] = bool(aui.setting("show_git_badges", "Mostrar indicadores Git na árvore", True, kind="bool"))


def _cfg(key):
    fallback = _DEFAULTS.get(key)
    if hasattr(aui, "get_setting"):
        try:
            aui.state["__mod_name__"] = MOD_NAME
            val = aui.get_setting(key, fallback)
            return fallback if val is None else val
        except Exception:
            return fallback
    return fallback

# Paleta VS Code Dark+ / One Dark (casando exatamente com o tema do A-UI)
BG_SIDEBAR = "#161719"
BG_EDITOR = "#131416"
BG_TABBAR = "#18191c"
BG_TAB_ACTIVE = "#131416"
BG_TAB_INACTIVE = "#18191c"
BG_TAB_HOVER = "#202227"
BG_ROW_SELECTED = "#282c34"
BG_ROW_HOVER = "#1f2228"
BG_STATUSBAR = "#161719"
BG_BADGE = "#2b3a55"
BORDER_SUBTLE = "#23262c"
INDENT_GUIDE = "#24272d"
ACCENT_BLUE = "#3b82f6"
ACCENT_GREEN = "#3fb950"
ACCENT_RED = "#f85149"

TEXT_PRIMARY = "#e2e5ec"
TEXT_SECONDARY = "#c9d1d9"
TEXT_MUTED = "#8b949e"
TEXT_DIM = "#666e7a"

GIT_MOD_COLOR = "#e2c08d"     # âmbar VS Code
GIT_ADD_COLOR = "#73c991"     # verde VS Code
GIT_DEL_COLOR = "#e06c75"     # vermelho suave
GIT_DIR_DOT = "#e2c08d"

ICON_COLORS = {
    ".py": "#4c9eff",
    ".pyi": "#4c9eff",
    ".ts": "#3178c6",
    ".tsx": "#3178c6",
    ".js": "#e5c07b",
    ".jsx": "#61afef",
    ".json": "#e5c07b",
    ".md": "#61afef",
    ".cpp": "#569cd6",
    ".cc": "#569cd6",
    ".hpp": "#c678dd",
    ".h": "#c678dd",
    ".c": "#569cd6",
    ".zig": "#f7a41d",
    ".rs": "#e06c75",
    ".go": "#56b6c2",
    ".sh": "#98c379",
    ".ini": "#9198a1",
    ".toml": "#9198a1",
    ".yaml": "#e06c75",
    ".yml": "#e06c75",
    ".gitignore": "#f05032",
    ".png": "#c678dd",
    ".jpg": "#c678dd",
    ".jpeg": "#c678dd",
    ".webp": "#c678dd",
}

EXT_TO_LANG = {
    ".py": "python",
    ".pyi": "python",
    ".js": "js",
    ".mjs": "js",
    ".ts": "ts",
    ".tsx": "tsx",
    ".jsx": "jsx",
    ".json": "json",
    ".md": "markdown",
    ".cpp": "cpp",
    ".cc": "cpp",
    ".hpp": "cpp",
    ".h": "c",
    ".c": "c",
    ".zig": "zig",
    ".rs": "rust",
    ".go": "go",
    ".sh": "sh",
    ".bash": "sh",
    ".ini": "ini",
    ".toml": "toml",
    ".yaml": "yaml",
    ".yml": "yaml",
    ".css": "css",
}

LANG_LABELS = {
    "python": "Python",
    "js": "JavaScript",
    "ts": "TypeScript",
    "tsx": "TypeScript React",
    "jsx": "JavaScript React",
    "json": "JSON",
    "markdown": "Markdown",
    "cpp": "C++",
    "c": "C",
    "zig": "Zig",
    "rust": "Rust",
    "go": "Go",
    "sh": "Shell",
    "ini": "INI",
    "toml": "TOML",
    "yaml": "YAML",
    "css": "CSS",
}

IMAGE_EXTS = {".png", ".jpg", ".jpeg", ".webp", ".bmp"}

HAS_IDE_SDK = all(
    hasattr(ui, fn)
    for fn in ("code_view", "diff_view", "avail_size", "cursor_screen_pos", "selectable", "text_colored", "push_color", "pop_color")
)


def _init_state():
    st = aui.state
    st.setdefault("initialized", False)
    st.setdefault("cwd", str(_cfg("default_root") or "workspace"))
    st.setdefault("mode", str(_cfg("default_mode") or "explorer"))  # explorer | diff
    st.setdefault("tree_cache", {})
    st.setdefault("expanded_dirs", set())
    st.setdefault("open_tabs", [])
    st.setdefault("file_cache", {})
    st.setdefault("selected_file", "")
    st.setdefault("git_status", "")
    st.setdefault("git_status_items", [])
    st.setdefault("git_status_map", {})
    st.setdefault("git_diff", "")
    st.setdefault("git_diff_files", [])
    st.setdefault("diff_selected", "Todos os arquivos")
    st.setdefault("diff_tabs", None)
    st.setdefault("git_path", "workspace")
    st.setdefault("last_error", "")
    st.setdefault("last_refresh_str", "--:--:--")
    st.setdefault("active_line", 1)
    st.setdefault("edit_mode", False)
    st.setdefault("dirty_files", set())
    st.setdefault("save_msg", "")

    if st.get("mode") == "scm":
        st["mode"] = "diff"
    if not isinstance(st.get("expanded_dirs"), set):
        st["expanded_dirs"] = set(st.get("expanded_dirs") or [])
    if not isinstance(st.get("dirty_files"), set):
        st["dirty_files"] = set(st.get("dirty_files") or [])
    if not isinstance(st.get("open_tabs"), list):
        st["open_tabs"] = []
    if not isinstance(st.get("tree_cache"), dict):
        st["tree_cache"] = {}
    if not isinstance(st.get("file_cache"), dict):
        st["file_cache"] = {}


def _norm_path(path):
    return (path or "").replace("\\", "/").strip().rstrip("/")


def _display_root_name(cwd):
    n = _norm_path(cwd)
    if not n or n == ".":
        base = os.path.basename(os.getcwd())
        return base if base else "projeto"
    return os.path.basename(n) or n


def _ext_of(path):
    base = os.path.basename(path or "").lower()
    if base == ".gitignore":
        return ".gitignore"
    return os.path.splitext(base)[1].lower()


def _lang_of(path):
    return EXT_TO_LANG.get(_ext_of(path), "")


def _lang_label(path):
    code = _lang_of(path)
    return LANG_LABELS.get(code, "Plain Text")


def _parent_path(path):
    p = _norm_path(path)
    if not p or p == ".":
        return "."
    parent = os.path.dirname(p)
    return parent if parent else "."


def _mark_refreshed():
    aui.state["last_refresh_str"] = datetime.now().strftime("%H:%M:%S")


def _fetch_dir(path, set_as_cwd=False):
    target = (path or "").strip() or "workspace"
    try:
        res = aui.call("fs.list", path=target)
        if not isinstance(res, dict) or res.get("error"):
            aui.state["last_error"] = str(res.get("error") if isinstance(res, dict) else res)
            return False
        entries = list(res.get("entries") or [])
        entries.sort(key=lambda e: (0 if e.get("isDir") else 1, str(e.get("name", "")).lower()))
        resolved = res.get("path") or target
        aui.state["tree_cache"][resolved] = entries
        aui.state["tree_cache"][target] = entries
        if set_as_cwd:
            aui.state["cwd"] = resolved
        aui.state["last_error"] = ""
        _mark_refreshed()
        return True
    except Exception as exc:
        aui.state["last_error"] = f"Erro em fs.list: {exc}"
        return False


def _open_file(path, size=0):
    target = (path or "").strip()
    if not target:
        return
    ext = _ext_of(target)
    if ext in IMAGE_EXTS:
        aui.state["file_cache"][target] = {"content": "", "error": "", "size": size, "is_image": True}
    else:
        try:
            res = aui.call("fs.read", path=target)
            if not isinstance(res, dict) or res.get("error"):
                aui.state["file_cache"][target] = {
                    "content": "",
                    "error": str(res.get("error") if isinstance(res, dict) else res),
                    "size": size,
                    "is_image": False,
                }
            else:
                resolved = res.get("path") or target
                content = str(res.get("content") or "")
                aui.state["file_cache"][resolved] = {
                    "content": content,
                    "error": "",
                    "size": len(content),
                    "is_image": False,
                }
                target = resolved
        except Exception as exc:
            aui.state["file_cache"][target] = {"content": "", "error": f"Erro em fs.read: {exc}", "size": size, "is_image": False}

    tabs = aui.state["open_tabs"]
    max_tabs = max(1, int(_cfg("max_open_tabs") or MAX_OPEN_TABS))
    if target not in tabs:
        tabs.append(target)
        while len(tabs) > max_tabs:
            tabs.pop(0)
    aui.state["selected_file"] = target
    aui.state["mode"] = "explorer"


def _save_file(path):
    st = aui.state
    info = st["file_cache"].get(path)
    if not info or info.get("is_image"):
        return
    try:
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(info.get("content", ""))
        st["dirty_files"].discard(path)
        st["save_msg"] = f"Salvo {os.path.basename(path)}"
        _load_git(st.get("cwd", "workspace"))
        _mark_refreshed()
    except Exception as exc:
        st["save_msg"] = f"Erro ao salvar: {exc}"


def _close_tab(path):
    tabs = aui.state["open_tabs"]
    aui.state["dirty_files"].discard(path)
    if path in tabs:
        idx = tabs.index(path)
        tabs.remove(path)
        if aui.state["selected_file"] == path:
            aui.state["selected_file"] = tabs[min(idx, len(tabs) - 1)] if tabs else ""


def _strip_rel_prefix(path):
    p = _norm_path(path)
    while p.startswith("./"):
        p = p[2:]
    while p.startswith("../"):
        p = p[3:]
    return p


def _find_diff_entry(diff_files, target):
    if not target or target == "Todos os arquivos":
        return None
    t_norm = _norm_path(target)
    t_rel = _strip_rel_prefix(t_norm)
    t_base = os.path.basename(t_rel)
    for f in diff_files:
        fn = _norm_path(f["name"])
        if fn == t_norm or fn == t_rel or _strip_rel_prefix(fn) == t_rel:
            return f
    for f in diff_files:
        fn = _norm_path(f["name"])
        if fn.endswith("/" + t_rel) or t_rel.endswith("/" + fn):
            return f
    for f in diff_files:
        if os.path.basename(f["name"]) == t_base:
            return f
    return None


def _build_untracked_diff(fpath, rel_name):
    try:
        res = aui.call("fs.read", path=fpath)
        if not isinstance(res, dict) or res.get("error"):
            return None
        content = str(res.get("content") or "")
        lines = content.splitlines()
        count = len(lines)
        header = [
            f"diff --git a/{rel_name} b/{rel_name}",
            "new file mode 100644",
            "--- /dev/null",
            f"+++ b/{rel_name}",
            f"@@ -0,0 +1,{count} @@" if count > 0 else "@@ -0,0 +0,0 @@",
        ]
        body = [f"+{line}" for line in lines]
        return {
            "name": rel_name,
            "raw_path": fpath,
            "text": "\n".join(header + body),
            "added": count,
            "removed": 0,
            "untracked": True,
        }
    except Exception:
        return None


def _parse_git_status(raw):
    items = []
    status_map = {}
    for line in (raw or "").splitlines():
        if not line.strip():
            continue
        code = line[:2].strip() or "M"
        if len(code) > 1 and code != "??":
            code = code[-1]
        fpath = line[3:].strip() if len(line) > 3 else line.strip()
        if " -> " in fpath:
            fpath = fpath.split(" -> ", 1)[1].strip()
        items.append((code, fpath))
        norm = _norm_path(fpath)
        rel = _strip_rel_prefix(norm)
        status_map[norm] = code
        status_map[rel] = code
        status_map[os.path.basename(norm)] = code
        parent = os.path.dirname(norm)
        while parent:
            status_map.setdefault(parent, "M")
            status_map.setdefault(os.path.basename(parent), "M")
            next_p = os.path.dirname(parent)
            if next_p == parent:
                break
            parent = next_p
    return items, status_map


def _parse_git_diff(raw):
    files = []
    cur_name = None
    cur_lines = []
    added = 0
    removed = 0

    def _flush():
        if cur_name is not None:
            files.append({"name": cur_name, "text": "\n".join(cur_lines), "added": added, "removed": removed})

    for line in (raw or "").splitlines():
        if line.startswith("diff --git "):
            _flush()
            parts = line.split()
            name = parts[-1] if len(parts) >= 4 else line
            if name.startswith("b/"):
                name = name[2:]
            cur_name = name
            cur_lines = [line]
            added = 0
            removed = 0
        else:
            if cur_name is None:
                cur_name = "diff"
            cur_lines.append(line)
            if line.startswith("+") and not line.startswith("+++"):
                added += 1
            elif line.startswith("-") and not line.startswith("---"):
                removed += 1
    _flush()
    return files


def _load_git(path=None):
    target = (path or aui.state.get("cwd") or "workspace").strip() or "workspace"
    try:
        st_res = aui.call("git.status", path=target)
        if isinstance(st_res, dict) and not st_res.get("error"):
            raw = str(st_res.get("output") or "")
            aui.state["git_status"] = raw
            aui.state["git_path"] = st_res.get("path") or target
            items, smap = _parse_git_status(raw)
            aui.state["git_status_items"] = items
            aui.state["git_status_map"] = smap
        else:
            aui.state["git_status"] = ""
            aui.state["git_status_items"] = []
            aui.state["git_status_map"] = {}
    except Exception:
        aui.state["git_status_items"] = []
        aui.state["git_status_map"] = {}

    try:
        df_res = aui.call("git.diff", path=target)
        if isinstance(df_res, dict) and not df_res.get("error"):
            raw_diff = str(df_res.get("diff") or "")
            aui.state["git_diff"] = raw_diff
            diff_files = _parse_git_diff(raw_diff)
            # Inclui arquivos untracked (??) como diff de arquivo novo
            for code, fpath in aui.state.get("git_status_items") or []:
                if code == "??":
                    rel_name = _strip_rel_prefix(fpath)
                    if not _find_diff_entry(diff_files, rel_name):
                        ud = _build_untracked_diff(fpath, rel_name)
                        if ud:
                            diff_files.append(ud)
            aui.state["git_diff_files"] = diff_files
            cur = aui.state.get("diff_selected", "Todos os arquivos")
            if cur != "Todos os arquivos" and not _find_diff_entry(diff_files, cur):
                aui.state["diff_selected"] = "Todos os arquivos"
        else:
            aui.state["git_diff"] = ""
            aui.state["git_diff_files"] = []
    except Exception:
        aui.state["git_diff"] = ""
        aui.state["git_diff_files"] = []
    _mark_refreshed()


def _refresh_all():
    cwd = aui.state.get("cwd", "workspace")
    _fetch_dir(cwd, set_as_cwd=True)
    for d in list(aui.state.get("expanded_dirs") or []):
        _fetch_dir(d, set_as_cwd=False)
    _load_git(cwd)
    sel = aui.state.get("selected_file", "")
    if sel:
        _open_file(sel)


def _ensure_init():
    _init_state()
    st = aui.state
    if not st["initialized"] or st["cwd"] not in st["tree_cache"]:
        st["initialized"] = True
        _fetch_dir(st["cwd"], set_as_cwd=True)
        _load_git(st["cwd"])


def _git_code_for(epath, name):
    smap = aui.state.get("git_status_map") or {}
    return smap.get(_norm_path(epath)) or smap.get(name) or ""


def _text_color_for_git(code, default=TEXT_SECONDARY):
    if code in ("M", "R", "C"):
        return GIT_MOD_COLOR
    if code in ("A", "??"):
        return GIT_ADD_COLOR
    if code in ("D", "U"):
        return GIT_DEL_COLOR
    return default


# ── Ícones vetoriais GPU ────────────────────────────────────────────────────

def _draw_folder_icon(x, y, is_open, color="#9ba3b0"):
    if is_open:
        ui.rect(x, y + 3.5, 13, 8.5, color=color, border=1.1, corner=1.3)
        ui.rect(x, y + 1.5, 5.5, 2.5, color=color, border=0.0, corner=0.8)
        ui.line(x + 1.5, y + 7.5, x + 12.5, y + 7.5, color=color, width=1.0)
    else:
        ui.rect(x, y + 3.0, 13, 9.0, color=color, border=1.1, corner=1.3)
        ui.rect(x, y + 1.2, 5.5, 2.6, color=color, border=0.0, corner=0.8)


def _draw_file_icon(x, y, ext):
    col = ICON_COLORS.get(ext, "#8b949e")
    if ext == ".json":
        ui.text_at(x, y - 1, "{}", color=col)
    elif ext == ".md":
        ui.circle(x + 6, y + 6, 5.2, color=col, border=1.1)
        ui.text_at(x + 4.3, y - 1, "i", color=col)
    elif ext == ".gitignore":
        ui.circle(x + 6, y + 6, 4.8, color=col, border=1.2)
        ui.circle(x + 4.2, y + 4.6, 1.3, color=col, border=0.0)
        ui.circle(x + 7.8, y + 7.6, 1.3, color=col, border=0.0)
    else:
        ui.rect(x + 1.5, y + 1.0, 9.5, 11.5, color=col, border=1.1, corner=1.2)
        ui.line(x + 3.5, y + 4.8, x + 9.0, y + 4.8, color=col, width=1.0)
        ui.line(x + 3.5, y + 7.8, x + 8.0, y + 7.8, color=col, width=1.0)


def _draw_chevron(x, y, is_open, color="#8b949e"):
    if is_open:
        ui.line(x + 2, y + 4.5, x + 6, y + 8.5, color=color, width=1.3)
        ui.line(x + 6, y + 8.5, x + 10, y + 4.5, color=color, width=1.3)
    else:
        ui.line(x + 4.2, y + 2.5, x + 8.2, y + 6.5, color=color, width=1.3)
        ui.line(x + 8.2, y + 6.5, x + 4.2, y + 10.5, color=color, width=1.3)


def _draw_up_icon(x, y, color="#9ba3b0"):
    ui.line(x + 6, y + 10, x + 6, y + 2.5, color=color, width=1.3)
    ui.line(x + 2.5, y + 5.8, x + 6, y + 2.3, color=color, width=1.3)
    ui.line(x + 9.5, y + 5.8, x + 6, y + 2.3, color=color, width=1.3)


def _draw_refresh_icon(x, y, color="#9ba3b0"):
    ui.circle(x + 6, y + 6.2, 4.4, color=color, border=1.2)
    ui.rect(x + 6.5, y + 1.5, 4.5, 4.0, color=BG_SIDEBAR)
    ui.line(x + 8.0, y + 1.8, x + 10.2, y + 4.0, color=color, width=1.2)
    ui.line(x + 10.2, y + 4.0, x + 7.4, y + 4.6, color=color, width=1.2)


def _draw_collapse_icon(x, y, color="#9ba3b0"):
    ui.rect(x + 2.0, y + 2.0, 8.0, 8.0, color=color, border=1.0, corner=1.0)
    ui.line(x + 3.8, y + 6.0, x + 8.2, y + 6.0, color=color, width=1.2)


def _draw_git_branch_icon(x, y, color="#9ba3b0"):
    ui.circle(x + 3.5, y + 3.2, 1.8, color=color, border=1.1)
    ui.circle(x + 3.5, y + 9.8, 1.8, color=color, border=1.1)
    ui.circle(x + 9.2, y + 4.5, 1.8, color=color, border=1.1)
    ui.line(x + 3.5, y + 5.0, x + 3.5, y + 8.0, color=color, width=1.1)
    ui.line(x + 3.5, y + 8.0, x + 9.2, y + 6.2, color=color, width=1.1)


def _draw_files_icon(x, y, color="#9ba3b0"):
    ui.rect(x + 3.5, y + 1.5, 7.0, 9.0, color=color, border=1.0, corner=1.0)
    ui.rect(x + 1.5, y + 3.5, 7.0, 9.0, color=BG_SIDEBAR, border=0.0, corner=0.0)
    ui.rect(x + 1.5, y + 3.5, 7.0, 9.0, color=color, border=1.0, corner=1.0)


def _tip(text):
    if text and hasattr(ui, "tooltip"):
        ui.tooltip(text)


def _draw_icon_button(uid, icon_fn, active=False, tooltip_color=None, size=22.0, tip=""):
    x, y = ui.cursor_screen_pos()
    ui.push_color("header", BG_ROW_SELECTED)
    ui.push_color("header_hovered", BG_ROW_HOVER)
    ui.push_color("header_active", BG_ROW_SELECTED)
    clicked = ui.selectable(f"##ib_{uid}", active, size, size)
    ui.pop_color(3)
    if tip:
        _tip(tip)
    if active:
        ui.rect(x + 3, y + size - 2.0, size - 6, 2.0, color=ACCENT_BLUE)
    col = tooltip_color or (TEXT_PRIMARY if active else TEXT_MUTED)
    icon_fn(x + (size - 12.0) * 0.5, y + (size - 12.0) * 0.5, col)
    return clicked


# ── Árvore de arquivos ──────────────────────────────────────────────────────

def _draw_tree_row(entry, depth, row_w):
    st = aui.state
    name = str(entry.get("name", ""))
    epath = str(entry.get("path", ""))
    is_dir = bool(entry.get("isDir"))
    expanded = st["expanded_dirs"]
    sel = st.get("selected_file", "")
    code = _git_code_for(epath, name)
    is_selected = (not is_dir and epath == sel and st["mode"] == "explorer")
    is_open = (is_dir and epath in expanded)
    row_h = 24.0

    x0, y0 = ui.cursor_screen_pos()
    ui.push_color("header", BG_ROW_SELECTED)
    ui.push_color("header_hovered", BG_ROW_HOVER)
    ui.push_color("header_active", BG_ROW_SELECTED)
    clicked = ui.selectable(f"##row_{epath}", is_selected, row_w, row_h)
    ui.pop_color(3)
    _tip(f"{epath}  [{code}]" if code else epath)

    # Guias verticais de indentação estilo VS Code
    if bool(_cfg("show_indent_guides")):
        for d in range(depth):
            gx = x0 + 14.0 + d * 14.0
            ui.line(gx, y0, gx, y0 + row_h, color=INDENT_GUIDE, width=1.0)

    if is_selected:
        ui.rect(x0, y0, 2.0, row_h, color=ACCENT_BLUE)

    indent_x = x0 + 8.0 + depth * 14.0
    cy = y0 + (row_h - 12.0) * 0.5
    text_y = y0 + (row_h - 14.0) * 0.5

    if is_dir:
        _draw_chevron(indent_x, cy, is_open)
        _draw_folder_icon(indent_x + 14.0, cy, is_open, "#9ba3b0" if not is_open else "#c9d1d9")
        label_col = _text_color_for_git(code, TEXT_PRIMARY)
        ui.text_at(indent_x + 33.0, text_y, name, color=label_col)
    else:
        ext = _ext_of(name)
        _draw_file_icon(indent_x + 12.0, cy, ext)
        label_col = _text_color_for_git(code, TEXT_SECONDARY)
        ui.text_at(indent_x + 31.0, text_y, name, color=label_col)

    if code and bool(_cfg("show_git_badges")):
        dot_col = GIT_ADD_COLOR if code in ("A", "??") else (GIT_DEL_COLOR if code in ("D", "U") else GIT_DIR_DOT)
        ui.circle(x0 + row_w - 13.0, y0 + row_h * 0.5, 2.8, color=dot_col)

    if clicked:
        if is_dir:
            if is_open:
                expanded.discard(epath)
            else:
                expanded.add(epath)
                _fetch_dir(epath, set_as_cwd=False)
        else:
            _open_file(epath, size=entry.get("size", 0))
        return True
    return False


def _render_tree_recursive(path, depth, row_w):
    entries = aui.state["tree_cache"].get(path)
    if not entries:
        return False
    max_depth = max(1, int(_cfg("max_tree_depth") or MAX_TREE_DEPTH))
    for entry in entries:
        if _draw_tree_row(entry, depth, row_w):
            return True
        if entry.get("isDir") and entry.get("path") in aui.state["expanded_dirs"] and depth < max_depth:
            if _render_tree_recursive(str(entry.get("path", "")), depth + 1, row_w):
                return True
    return False


# ── Sidebar esquerda ────────────────────────────────────────────────────────

def _render_sidebar(width, height):
    st = aui.state
    ui.push_color("child_bg", BG_SIDEBAR)
    with ui.child("vscode_sidebar", width, height, border=False):
        avail_w, _ = ui.avail_size()
        if avail_w < 80:
            avail_w = width
        git_count = len(st.get("git_status_items") or [])

        # Cabeçalho superior: EXPLORER / SOURCE CONTROL + badge de ícones
        hx, hy = ui.cursor_screen_pos()
        title = "EXPLORER" if st["mode"] == "explorer" else "SOURCE CONTROL"
        ui.text_at(hx + 12, hy + 7, title, color=TEXT_MUTED)
        ui.dummy(max(10.0, avail_w - 58.0), 26.0)
        ui.same_line(0, 2)
        if _draw_icon_button("mode_files", _draw_files_icon, active=(st["mode"] == "explorer"), size=22.0, tip="Explorador de Arquivos"):
            st["mode"] = "explorer"
        ui.same_line(0, 2)
        sc_tip = f"Source Control ({git_count} alterado(s))" if git_count else "Source Control (limpo)"
        if _draw_icon_button("mode_git", _draw_git_branch_icon, active=(st["mode"] == "diff"), size=22.0, tip=sc_tip):
            st["mode"] = "diff"
            _load_git(st["cwd"])
        if git_count > 0:
            # Badge numérico pequeno sobre o ícone de git
            bx = hx + avail_w - 11.0
            by = hy + 5.0
            ui.circle(bx, by + 3.0, 6.2, color=ACCENT_BLUE)
            ui.text_at(bx - 3.4, by - 3.5, str(min(git_count, 9)), color="#ffffff")

        # Linha do projeto/pasta + ações alinhadas à direita
        fx, fy = ui.cursor_screen_pos()
        ui.line(fx, fy, fx + avail_w, fy, color=BORDER_SUBTLE, width=1.0)
        root_name = _display_root_name(st["cwd"])
        ui.text_at(fx + 12, fy + 6, root_name, color=TEXT_PRIMARY)
        ui.dummy(max(10.0, avail_w - 78.0), 26.0)
        ui.same_line(0, 2)
        if _draw_icon_button("act_collapse", _draw_collapse_icon, size=21.0, tip="Recolher todas as pastas"):
            st["expanded_dirs"].clear()
        ui.same_line(0, 2)
        if _draw_icon_button("act_up", _draw_up_icon, size=21.0, tip="Subir um nível"):
            p = _parent_path(st["cwd"])
            _fetch_dir(p, set_as_cwd=True)
            _load_git(p)
        ui.same_line(0, 2)
        if _draw_icon_button("act_ref", _draw_refresh_icon, size=21.0, tip="Atualizar arquivos e status Git"):
            _refresh_all()

        # Corpo rolável
        _, body_h = ui.avail_size()
        with ui.child("vscode_sidebar_body", avail_w, max(80, body_h), border=False):
            bw, _ = ui.avail_size()
            row_w = max(120.0, bw)
            if st["mode"] == "explorer":
                _render_tree_recursive(st["cwd"], 0, row_w)
            else:
                items = st.get("git_status_items") or []
                diff_files = st.get("git_diff_files") or []

                # Item "Todos os arquivos"
                rx, ry = ui.cursor_screen_pos()
                all_sel = (st.get("diff_selected", "Todos os arquivos") == "Todos os arquivos")
                ui.push_color("header", BG_ROW_SELECTED)
                ui.push_color("header_hovered", BG_ROW_HOVER)
                ui.push_color("header_active", BG_ROW_SELECTED)
                if ui.selectable("##scm_all", all_sel, row_w, 24.0):
                    st["diff_selected"] = "Todos os arquivos"
                    if st.get("diff_tabs") is not None and "__all__" not in st["diff_tabs"]:
                        st["diff_tabs"].insert(0, "__all__")
                ui.pop_color(3)
                if all_sel:
                    ui.rect(rx, ry, 2.0, 24.0, color=ACCENT_BLUE)
                _draw_git_branch_icon(rx + 10, ry + 6, ACCENT_BLUE if all_sel else TEXT_MUTED)
                ui.text_at(rx + 28, ry + 5, f"Todos os arquivos ({len(items)})", color=TEXT_PRIMARY if all_sel else TEXT_SECONDARY)

                if not items:
                    ui.dummy(row_w, 8)
                    ui.text_colored("   Working tree limpa.", TEXT_DIM)
                else:
                    for code, fpath in items:
                        rx, ry = ui.cursor_screen_pos()
                        rel = _strip_rel_prefix(fpath)
                        cur_sel = st.get("diff_selected", "Todos os arquivos")
                        is_sel = (cur_sel != "Todos os arquivos") and (
                            _strip_rel_prefix(cur_sel) == rel or cur_sel == fpath
                        )
                        ui.push_color("header", BG_ROW_SELECTED)
                        ui.push_color("header_hovered", BG_ROW_HOVER)
                        ui.push_color("header_active", BG_ROW_SELECTED)
                        clicked = ui.selectable(f"##scm_{fpath}", is_sel, row_w, 25.0)
                        ui.pop_color(3)
                        df = _find_diff_entry(diff_files, fpath)
                        stat_tip = f"  (+{df['added']} -{df['removed']})" if df and (df["added"] or df["removed"]) else ""
                        _tip(f"{fpath}  [{code}]{stat_tip}")
                        if is_sel:
                            ui.rect(rx, ry, 2.0, 25.0, color=ACCENT_BLUE)
                        col = _text_color_for_git(code, TEXT_SECONDARY)
                        _draw_file_icon(rx + 10, ry + 6, _ext_of(fpath))
                        bname = os.path.basename(fpath)
                        ui.text_at(rx + 28, ry + 5, bname, color=col)
                        if df and (df["added"] or df["removed"]):
                            stat_str = f"+{df['added']} -{df['removed']}"
                            ui.text_at(rx + row_w - 84, ry + 5, stat_str, color=TEXT_DIM)
                        ui.text_at(rx + row_w - 22, ry + 5, code, color=col)
                        if clicked:
                            target_key = df["name"] if df else rel
                            st["diff_selected"] = target_key
                            st["mode"] = "diff"
                            if st.get("diff_tabs") is not None and target_key not in st["diff_tabs"]:
                                st["diff_tabs"].append(target_key)
    ui.pop_color(1)


# ── Aba flat estilo VS Code ─────────────────────────────────────────────────

def _draw_vs_tab(uid, label, ext, active, closable=True, dirty=False, width=152.0, height=34.0, tip=""):
    x0, y0 = ui.cursor_screen_pos()
    close_w = 24.0 if closable else 0.0
    body_w = max(24.0, width - close_w)

    # Hitboxes SEM sobreposição: corpo da aba e botão X lado a lado
    ui.push_color("header", BG_TAB_ACTIVE if active else BG_TAB_INACTIVE)
    ui.push_color("header_hovered", BG_TAB_HOVER)
    ui.push_color("header_active", BG_TAB_ACTIVE)
    tab_clicked = ui.selectable(f"##tab_{uid}", active, body_w, height)
    ui.pop_color(3)
    _tip(tip or label)

    close_clicked = False
    if closable:
        ui.same_line(0, 0)
        ui.push_color("header", BG_TAB_ACTIVE if active else BG_TAB_INACTIVE)
        ui.push_color("header_hovered", "#30363d")
        ui.push_color("header_active", "#3b424c")
        close_clicked = ui.selectable(f"##x_{uid}", False, close_w, height)
        ui.pop_color(3)
        _tip("Fechar aba" if not dirty else "Fechar aba (alterações não salvas)")

    # Fundo sólido unificado da aba (sem borda arredondada)
    if active:
        ui.rect(x0, y0, width, height, color=BG_TAB_ACTIVE)
        ui.rect(x0, y0, width, 2.0, color=ACCENT_BLUE)
    else:
        ui.line(x0, y0 + height - 1.0, x0 + width, y0 + height - 1.0, color=BORDER_SUBTLE, width=1.0)
    # Separador vertical sutil à direita
    ui.line(x0 + width - 1.0, y0, x0 + width - 1.0, y0 + height, color=BORDER_SUBTLE, width=1.0)

    # Ícone colorido + nome truncado
    _draw_file_icon(x0 + 10.0, y0 + (height - 12.0) * 0.5, ext)
    max_chars = 24 if closable else 26
    disp = label if len(label) <= max_chars else (label[: max_chars - 1] + "…")
    ui.text_at(x0 + 28.0, y0 + (height - 14.0) * 0.5, disp, color=TEXT_PRIMARY if active else TEXT_MUTED)

    if closable:
        xc = x0 + width - close_w * 0.5
        yc = y0 + height * 0.5
        if dirty:
            ui.circle(xc, yc, 3.2, color=TEXT_PRIMARY)
        else:
            xcol = TEXT_SECONDARY if active else TEXT_DIM
            ui.line(xc - 3.5, yc - 3.5, xc + 3.5, yc + 3.5, color=xcol, width=1.2)
            ui.line(xc + 3.5, yc - 3.5, xc - 3.5, yc + 3.5, color=xcol, width=1.2)

    return tab_clicked, close_clicked


# ── Área direita (Editor / Diff) ────────────────────────────────────────────

def _render_editor_area(width, height):
    st = aui.state
    ui.push_color("child_bg", BG_EDITOR)
    with ui.child("vscode_editor_area", width, height, border=False):
        avail_w, avail_h = ui.avail_size()
        if avail_w < 100:
            avail_w = 400.0

        # ── Tab Bar plana estilo VS Code ────────────────────────────────────
        tab_h = 34.0
        tx0, ty0 = ui.cursor_screen_pos()
        ui.rect(tx0, ty0, avail_w, tab_h, color=BG_TABBAR)
        ui.line(tx0, ty0 + tab_h - 1.0, tx0 + avail_w, ty0 + tab_h - 1.0, color=BORDER_SUBTLE, width=1.0)

        tabs = st.get("open_tabs") or []
        sel = st.get("selected_file", "")

        if st["mode"] == "diff":
            diff_files = st.get("git_diff_files") or []
            if st.get("diff_tabs") is None:
                st["diff_tabs"] = ["__all__"] + [f["name"] for f in diff_files[:6]]
            diff_tabs = st["diff_tabs"]
            cur_diff = st.get("diff_selected", "Todos os arquivos")

            if diff_tabs:
                for idx, key in enumerate(diff_tabs):
                    if idx > 0:
                        ui.same_line(0, 0)
                    lbl = "Git Diff" if key == "__all__" else os.path.basename(key)
                    ext = ".gitignore" if key == "__all__" else _ext_of(key)
                    active = (key == "__all__" and cur_diff == "Todos os arquivos") or (key == cur_diff)
                    tw = max(116.0, min(240.0, 62.0 + len(lbl) * 7.2))
                    tc, cc = _draw_vs_tab(f"d_{key}", lbl, ext, active, closable=True, width=tw, height=tab_h, tip=("Diff de todos os arquivos" if key == "__all__" else key))
                    if cc:
                        diff_tabs.remove(key)
                        if active:
                            if diff_tabs:
                                nxt = diff_tabs[min(idx, len(diff_tabs) - 1)]
                                st["diff_selected"] = "Todos os arquivos" if nxt == "__all__" else nxt
                            else:
                                st["diff_selected"] = ""
                        ui.pop_color(1)
                        return
                    if tc:
                        st["diff_selected"] = "Todos os arquivos" if key == "__all__" else key
            else:
                ui.dummy(avail_w, tab_h)
        else:
            if tabs:
                for idx, tpath in enumerate(tabs):
                    if idx > 0:
                        ui.same_line(0, 0)
                    bname = os.path.basename(tpath)
                    active = (tpath == sel)
                    dirty = tpath in st.get("dirty_files", set())
                    tw = max(116.0, min(248.0, 62.0 + len(bname) * 7.2))
                    tc, cc = _draw_vs_tab(f"e_{tpath}", bname, _ext_of(bname), active, closable=True, dirty=dirty, width=tw, height=tab_h, tip=tpath)
                    if cc:
                        _close_tab(tpath)
                        ui.pop_color(1)
                        return
                    if tc:
                        st["selected_file"] = tpath
                        st["mode"] = "explorer"
            else:
                ui.dummy(avail_w, tab_h)

        # ── Breadcrumbs ─────────────────────────────────────────────────────
        show_bc = bool(_cfg("show_breadcrumbs"))
        if show_bc:
            bx, by = ui.cursor_screen_pos()
            ui.rect(bx, by, avail_w, 26.0, color=BG_EDITOR)
            if st["mode"] == "diff":
                cur = st.get("diff_selected", "Todos os arquivos")
                diff_files = st.get("git_diff_files") or []
                if not cur:
                    ui.text_at(bx + 14, by + 5, "Nenhum diff aberto. Selecione um arquivo no Source Control.", color=TEXT_DIM)
                else:
                    if cur == "Todos os arquivos":
                        add_n = sum(f["added"] for f in diff_files)
                        rem_n = sum(f["removed"] for f in diff_files)
                    else:
                        obj = _find_diff_entry(diff_files, cur)
                        add_n = obj["added"] if obj else 0
                        rem_n = obj["removed"] if obj else 0
                    root_disp = _display_root_name(st["git_path"])
                    ui.text_at(bx + 14, by + 5, f"{root_disp}  ›  Git Diff  ›  {cur}", color=TEXT_DIM)
                    badge_x = bx + avail_w - 110.0
                    ui.text_at(badge_x, by + 5, f"+{add_n}", color=ACCENT_GREEN)
                    ui.text_at(badge_x + 48.0, by + 5, f"-{rem_n}", color=ACCENT_RED)
            elif sel:
                clean = _norm_path(sel).lstrip("./")
                parts = [p for p in clean.split("/") if p]
                bc_text = "  ›  ".join(parts) if parts else sel
                _draw_file_icon(bx + 14, by + 6, _ext_of(sel))
                ui.text_at(bx + 32, by + 5, bc_text, color=TEXT_DIM)

                # Botões discretos de Editar / Ver e Salvar à direita do breadcrumb
                info = st["file_cache"].get(sel) or {}
                if not info.get("is_image") and not info.get("error"):
                    dirty = sel in st.get("dirty_files", set())
                    editing = bool(st.get("edit_mode", False))
                    right_pad = 138.0 if dirty else 74.0
                    ui.dummy(max(10.0, avail_w - right_pad), 24.0)
                    if dirty:
                        ui.same_line(0, 4)
                        ui.push_color("button", "#1e3a2f")
                        ui.push_color("button_hovered", "#254d3e")
                        ui.push_color("text", GIT_ADD_COLOR)
                        if ui.button("Salvar##btn_save"):
                            _save_file(sel)
                        ui.pop_color(3)
                        _tip("Salvar alterações no arquivo")
                    ui.same_line(0, 4)
                    ui.push_color("button", BG_ROW_SELECTED if editing else "#00000000")
                    ui.push_color("button_hovered", BG_ROW_HOVER)
                    ui.push_color("text", TEXT_PRIMARY if editing else TEXT_MUTED)
                    if ui.button(("Ver##btn_edit" if editing else "Editar##btn_edit")):
                        st["edit_mode"] = not editing
                        st["save_msg"] = ""
                    ui.pop_color(3)
                    _tip("Voltar para visualização com syntax highlighting" if editing else "Editar arquivo inline")
                else:
                    ui.dummy(avail_w, 26.0)
            else:
                ui.text_at(bx + 14, by + 5, "Selecione um arquivo no Explorer para visualizar", color=TEXT_DIM)
                ui.dummy(avail_w, 26.0)
            if st["mode"] == "diff":
                ui.dummy(avail_w, 26.0)

        # ── Conteúdo principal (code_view / diff_view / imagem) ─────────────
        _, rem_h = ui.avail_size()
        show_sb = bool(_cfg("show_status_bar"))
        status_h = 24.0 if show_sb else 0.0
        body_h = max(80.0, rem_h - status_h)

        if st["mode"] == "diff":
            cur = st.get("diff_selected", "Todos os arquivos")
            diff_files = st.get("git_diff_files") or []
            if not cur:
                with ui.child("vscode_diff_closed", avail_w, body_h, border=False):
                    ui.dummy(avail_w, 16)
                    ui.text_colored("   Nenhum diff aberto. Selecione um arquivo no Source Control.", TEXT_DIM)
            else:
                if cur == "Todos os arquivos":
                    text = st.get("git_diff") or ""
                else:
                    obj = _find_diff_entry(diff_files, cur)
                    if not obj:
                        # Lazy synthesis para arquivos untracked (??) logo após hot-reload
                        for code, fpath in st.get("git_status_items") or []:
                            if code == "??" and (_strip_rel_prefix(fpath) == _strip_rel_prefix(cur) or os.path.basename(fpath) == os.path.basename(cur)):
                                obj = _build_untracked_diff(fpath, _strip_rel_prefix(fpath))
                                if obj:
                                    diff_files.append(obj)
                                break
                    text = obj["text"] if obj else ""
                if not text.strip():
                    with ui.child("vscode_diff_empty", avail_w, body_h, border=False):
                        ui.dummy(avail_w, 16)
                        ui.text_colored("   Sem alterações de diff pendentes para este arquivo.", TEXT_DIM)
                else:
                    ui.diff_view("vscode_diff_canvas", text, avail_w, body_h)
        else:
            if not sel:
                with ui.child("vscode_empty", avail_w, body_h, border=False):
                    ui.dummy(avail_w, 16)
                    ui.text_colored("   Nenhum arquivo aberto.", TEXT_DIM)
            else:
                info = st["file_cache"].get(sel) or {}
                if info.get("error"):
                    with ui.child("vscode_err", avail_w, body_h, border=False):
                        ui.text_colored(f"   Erro: {info['error']}", GIT_DEL_COLOR)
                elif info.get("is_image"):
                    with ui.child("vscode_img", avail_w, body_h, border=False):
                        ui.image(sel, 0, max(120, body_h - 20))
                elif st.get("edit_mode", False):
                    if hasattr(ui, "code_editor"):
                        new_text, changed = ui.code_editor(f"##ced_{sel}", info.get("content", ""), avail_w, body_h)
                        if changed and new_text != info.get("content", ""):
                            info["content"] = new_text
                            st["dirty_files"].add(sel)
                    else:
                        with ui.child("vscode_ed_fallback", avail_w, body_h, border=False):
                            ui.dummy(avail_w, 12)
                            ui.text_colored("   Reinicie o A-UI para ativar o editor inline (ui.code_editor).", GIT_MOD_COLOR)
                else:
                    ui.code_view("vscode_code_canvas", info.get("content", ""), _lang_of(sel), avail_w, body_h, st.get("active_line", 1))

        # ── Status bar inferior estilo VS Code ──────────────────────────────
        if show_sb:
            stx, sty = ui.cursor_screen_pos()
            ui.rect(stx, sty, avail_w, status_h, color=BG_STATUSBAR)
            ui.line(stx, sty, stx + avail_w, sty, color=BORDER_SUBTLE, width=1.0)
            git_count = len(st.get("git_status_items") or [])
            ui.text_at(stx + 12, sty + 4, f"Git: {git_count} alterado(s)", color=GIT_MOD_COLOR if git_count > 0 else TEXT_DIM)
            if st["mode"] == "explorer" and sel:
                info = st["file_cache"].get(sel) or {}
                line_count = len((info.get("content") or "").splitlines())
                right_info = f"{line_count} linhas   |   UTF-8   |   {_lang_label(sel)}   |   {st['last_refresh_str']}"
            else:
                right_info = f"Diff Unificado   |   UTF-8   |   {st['last_refresh_str']}"
            ui.text_at(max(stx + 160.0, stx + avail_w - len(right_info) * 6.8 - 12.0), sty + 4, right_info, color=TEXT_DIM)
            ui.dummy(avail_w, status_h)

    ui.pop_color(1)


def _draw_fallback_legacy():
    st = aui.state
    ui.text("Reinicie o A-UI para ativar o renderizador VS Code.")
    ui.separator()
    if ui.button("Atualizar"):
        _refresh_all()
    entries = st["tree_cache"].get(st["cwd"]) or []
    with ui.child("legacy_list", 0, 200):
        for e in entries:
            name = e.get("name", "")
            epath = e.get("path", "")
            if e.get("isDir"):
                if ui.button(f"[DIR] {name}##{epath}"):
                    _fetch_dir(epath, set_as_cwd=True)
                    _load_git(epath)
                    break
            else:
                if ui.button(f"{name}##{epath}"):
                    _open_file(epath, e.get("size", 0))


def draw():
    _ensure_init()
    if not HAS_IDE_SDK:
        _draw_fallback_legacy()
        return

    avail_w, avail_h = ui.avail_size()
    total_h = max(260.0, avail_h)

    if avail_w >= 460:
        cfg_side_w = float(_cfg("sidebar_width") or 240.0)
        side_w = min(max(180.0, cfg_side_w), avail_w * 0.48)
        _render_sidebar(side_w, total_h)
        ui.same_line(0, 0)
        sx, sy = ui.cursor_screen_pos()
        ui.line(sx, sy, sx, sy + total_h, color=BORDER_SUBTLE, width=1.0)
        ui.same_line(0, 1)
        _render_editor_area(0, total_h)
    else:
        _render_sidebar(0, min(220.0, total_h * 0.42))
        ui.separator()
        _render_editor_area(0, 0)


def _cmd_refresh():
    _ensure_init()
    _refresh_all()
    aui.log("Explorador & Git Diff atualizado.")


def _cmd_open_workspace():
    _ensure_init()
    _fetch_dir("workspace", set_as_cwd=True)
    _load_git("workspace")
    aui.state["mode"] = "explorer"


aui.panel(PANEL_TITLE, draw)
aui.command("file_browser.refresh", "Atualizar Explorador e Git Diff", _cmd_refresh)
aui.command("file_browser.open_workspace", "Abrir workspace/ no Explorador", _cmd_open_workspace)
