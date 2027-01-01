"""Immediate-mode GPU UI widgets for A-UI Python mods (backed by Dear ImGui)."""
import json
import _aui


def text(value):
    _aui.ui_text(str(value))


def value(name, val):
    _aui.ui_value(str(name), str(val))


def button(label, width=0):
    return bool(_aui.ui_button(str(label), float(width)))


def checkbox(label, on):
    return bool(_aui.ui_checkbox(str(label), 1 if on else 0))


def slider(label, val, minimum, maximum):
    return float(_aui.ui_slider(str(label), float(val), float(minimum), float(maximum)))


def input(label, text_value, hint=""):
    return _aui.ui_input(str(label), str(text_value), str(hint))


def combo(label, chosen, options):
    return _aui.ui_combo(str(label), str(chosen), "\n".join(str(o) for o in options))


def same_line(offset_x=0.0, spacing=-1.0):
    _aui.ui_same_line(float(offset_x), float(spacing))


def separator():
    _aui.ui_separator()


def progress(fraction, overlay=""):
    _aui.ui_progress(float(fraction), str(overlay))


def line(x1, y1, x2, y2, color="#3b82f6", width=1.0):
    _aui.ui_line(float(x1), float(y1), float(x2), float(y2), str(color), float(width))


def rect(x, y, width, height, color="#3b82f6", border=0.0, corner=0.0):
    _aui.ui_rect(float(x), float(y), float(width), float(height), str(color), float(border), float(corner))


def circle(x, y, radius, color="#3b82f6", border=0.0):
    _aui.ui_circle(float(x), float(y), float(radius), str(color), float(border))


def text_at(x, y, value, color="#e5e7eb"):
    _aui.ui_text_at(float(x), float(y), str(value), str(color))


def image(path, width=0, height=0):
    """Render an image file on the GPU (cached OpenGL texture). Width/height 0 uses natural size."""
    _aui.ui_image(str(path), float(width), float(height))


def viewport_3d(name, width=0, height=280, cubes=None, spheres=None, cylinders=None, cones=None, planes=None,
                triangles=None, lines=None, points=None, labels=None, grid=True, axes=True,
                wireframe=False, bg="#111214", camera=None):
    """Interactive GPU 3D viewport (drag orbit, shift/mid drag pan, scroll zoom, R/double-click reset).

    - cubes: [[x, y, z, size, "#hex"], ...]
    - spheres: [[x, y, z, radius, "#hex", segments?], ...]
    - cylinders: [[x, y, z, radius, height, "#hex", segments?], ...]
    - cones: [[x, y, z, radius, height, "#hex", segments?], ...]
    - planes: [[x, y, z, width, depth, "#hex"], ...]
    - triangles: [[x1, y1, z1, x2, y2, z2, x3, y3, z3, "#hex"], ...]
    - lines: [[x1, y1, z1, x2, y2, z2, "#hex"], ...]
    - points: [[x, y, z, radius, "#hex"], ...]
    - labels: [[x, y, z, "text", "#hex"], ...]
    - camera: {"yaw": ..., "pitch": ..., "distance": ..., "fov": ..., "target": [x,y,z], "preset": "iso|top|front|right|left|reset"}

    Returns dict: {"hovered": id_or_None, "picked": id_or_None, "camera": {...}}.
    """
    scene = {
        "cubes": cubes or [],
        "spheres": spheres or [],
        "cylinders": cylinders or [],
        "cones": cones or [],
        "planes": planes or [],
        "triangles": triangles or [],
        "lines": lines or [],
        "points": points or [],
        "labels": labels or [],
        "grid": bool(grid),
        "axes": bool(axes),
        "wireframe": bool(wireframe),
        "bg": str(bg),
    }
    if camera:
        scene["camera"] = camera
    raw = _aui.ui_viewport_3d(str(name), float(width), float(height), json.dumps(scene))
    return json.loads(raw) if raw else {"hovered": None, "picked": None, "camera": {}}


def load_obj(path, scale=1.0, offset=(0.0, 0.0, 0.0), color="#38bdf8"):
    """Load a Wavefront .obj file into a list of triangles for `ui.viewport_3d(..., triangles=...)`."""
    verts = []
    tris = []
    ox, oy, oz = offset
    with open(path, "r", encoding="utf-8", errors="ignore") as f:
        for line_str in f:
            line_str = line_str.strip()
            if line_str.startswith("v "):
                parts = line_str.split()
                if len(parts) >= 4:
                    verts.append((float(parts[1]) * scale + ox, float(parts[2]) * scale + oy, float(parts[3]) * scale + oz))
            elif line_str.startswith("f "):
                idx = []
                for tok in line_str.split()[1:]:
                    v_idx = int(tok.split("/")[0])
                    idx.append(v_idx - 1 if v_idx > 0 else len(verts) + v_idx)
                for i in range(1, len(idx) - 1):
                    if 0 <= idx[0] < len(verts) and 0 <= idx[i] < len(verts) and 0 <= idx[i + 1] < len(verts):
                        a, b, c = verts[idx[0]], verts[idx[i]], verts[idx[i + 1]]
                        tris.append([a[0], a[1], a[2], b[0], b[1], b[2], c[0], c[1], c[2], str(color)])
    return tris


def hovered():
    return bool(_aui.ui_hovered())


def clicked():
    return bool(_aui.ui_clicked())


def area():
    """Returns (x, y, width, height) of the remaining panel area."""
    return tuple(json.loads(_aui.ui_area()))


def mouse():
    """Returns (x, y) cursor position in screen coordinates."""
    return tuple(json.loads(_aui.ui_mouse()))


def text_size(value):
    """Returns (width, height) of rendered text."""
    return tuple(json.loads(_aui.ui_text_size(str(value))))


def triangle(x1, y1, x2, y2, x3, y3, color="#3b82f6", border=0.0):
    _aui.ui_triangle(float(x1), float(y1), float(x2), float(y2), float(x3), float(y3), str(color), float(border))


def bezier(x1, y1, x2, y2, x3, y3, x4, y4, color="#38bdf8", width=1.5):
    _aui.ui_bezier(float(x1), float(y1), float(x2), float(y2), float(x3), float(y3), float(x4), float(y4), str(color), float(width))


def plot_line(label, values, height=90):
    _aui.ui_plot("line", str(label), json.dumps(list(values)), float(height))


def plot_bar(label, values, height=90):
    _aui.ui_plot("bar", str(label), json.dumps(list(values)), float(height))


def table(id, headers, rows):
    _aui.ui_table(str(id), json.dumps(list(headers)), json.dumps([list(r) for r in rows]))


class tabs:
    """Tab bar container: `with ui.tabs('t'): if ui.tab('One'): ...`"""

    def __init__(self, name):
        self._name = str(name)
        self._open = False

    def __enter__(self):
        self._open = bool(_aui.ui_begin_tabs(self._name))
        return self._open

    def __exit__(self, *_):
        if self._open:
            _aui.ui_end_tabs()


class tab:
    """Tab item inside `with ui.tabs(...):`."""

    def __init__(self, label):
        self._label = str(label)
        self._open = False

    def __enter__(self):
        self._open = bool(_aui.ui_begin_tab(self._label))
        return self._open

    def __exit__(self, *_):
        if self._open:
            _aui.ui_end_tab()


def text_colored(value, color="#e5e7eb"):
    _aui.ui_text_colored(str(value), str(color))


def selectable(label, selected=False, width=0, height=0):
    return bool(_aui.ui_selectable(str(label), 1 if selected else 0, float(width), float(height)))


def cursor_screen_pos():
    return _aui.ui_cursor_screen_pos()


def avail_size():
    return _aui.ui_avail_size()


def dummy(width, height):
    _aui.ui_dummy(float(width), float(height))


def is_item_hovered():
    return bool(_aui.ui_is_item_hovered())


def tooltip(text_value):
    """Show a native tooltip when the previous widget is hovered."""
    _aui.ui_tooltip(str(text_value))


def push_color(target, color):
    return bool(_aui.ui_push_color(str(target), str(color)))


def pop_color(count=1):
    _aui.ui_pop_color(int(count))


def code_view(name, code, lang="", width=0, height=0, active_line=0):
    """GPU-rendered syntax-highlighted code viewer with line-number gutter."""
    _aui.ui_code_view(str(name), str(code), str(lang), float(width), float(height), int(active_line))


def diff_view(name, diff_text, width=0, height=0):
    """GPU-rendered unified diff viewer with green/red row tints and dual line numbers."""
    _aui.ui_diff_view(str(name), str(diff_text), float(width), float(height))


def code_editor(name, text_value, width=0, height=0):
    """Editable monospace multiline code editor. Returns (new_text, changed)."""
    return _aui.ui_code_editor(str(name), str(text_value), float(width), float(height))


class child:
    """Scrollable child region inside a panel: `with ui.child('list', 0, 160, border=True): ...`"""

    def __init__(self, name, width=0, height=0, border=True):
        self._args = (str(name), float(width), float(height), 1 if border else 0)

    def __enter__(self):
        _aui.ui_begin_child(*self._args)

    def __exit__(self, *_):
        _aui.ui_end_child()


# ── Layout structured ───────────────────────────────────────────────────────

class group:
    """Groups widgets together as a single item: `with ui.group(): ...`"""

    def __enter__(self):
        _aui.ui_begin_group()

    def __exit__(self, *_):
        _aui.ui_end_group()


def columns(count, id="", border=True):
    _aui.ui_columns(int(count), str(id), 1 if border else 0)


def next_column():
    _aui.ui_next_column()


def spacing():
    _aui.ui_spacing()


def indent(width=0.0):
    _aui.ui_indent(float(width))


def unindent(width=0.0):
    _aui.ui_unindent(float(width))


def align_text():
    """Vertically align upcoming text to frame padding (for rows with inputs/buttons)."""
    _aui.ui_align_text()


def collapsing_header(label, default_open=False):
    return bool(_aui.ui_collapsing_header(str(label), 1 if default_open else 0))


class tree_node:
    """Tree node container: `with ui.tree_node('src') as open: if open: ...`"""

    def __init__(self, label, default_open=False, leaf=False, selected=False):
        self._args = (str(label), 1 if default_open else 0, 1 if leaf else 0, 1 if selected else 0)
        self._open = False

    def __enter__(self):
        self._open = bool(_aui.ui_tree_node(*self._args))
        return self._open

    def __exit__(self, *_):
        if self._open:
            _aui.ui_tree_pop()


def tree_pop():
    _aui.ui_tree_pop()


class disabled:
    """Disables nested widgets when condition is True: `with ui.disabled(cond): ...`"""

    def __init__(self, cond=True):
        self._cond = 1 if cond else 0

    def __enter__(self):
        _aui.ui_begin_disabled(self._cond)

    def __exit__(self, *_):
        _aui.ui_end_disabled()


# ── Popups, context menus & modals ──────────────────────────────────────────

def open_popup(id):
    _aui.ui_open_popup(str(id))


def close_current_popup():
    _aui.ui_close_popup()


class popup:
    """Popup container opened via `ui.open_popup(id)`."""

    def __init__(self, id):
        self._id = str(id)
        self._open = False

    def __enter__(self):
        self._open = bool(_aui.ui_begin_popup(self._id))
        return self._open

    def __exit__(self, *_):
        if self._open:
            _aui.ui_end_popup()


class context_menu:
    """Right-click context menu attached to the previous item."""

    def __init__(self, id=""):
        self._id = str(id)
        self._open = False

    def __enter__(self):
        self._open = bool(_aui.ui_begin_context_menu(self._id))
        return self._open

    def __exit__(self, *_):
        if self._open:
            _aui.ui_end_popup()


class modal:
    """Modal dialog opened via `ui.open_popup(title)`."""

    def __init__(self, title, close_button=False):
        self._title = str(title)
        self._close_button = 1 if close_button else 0
        self._open = False

    def __enter__(self):
        self._open = bool(_aui.ui_begin_modal(self._title, self._close_button))
        return self._open

    def __exit__(self, *_):
        if self._open:
            _aui.ui_end_popup()


def menu_item(label, shortcut="", selected=False, enabled=True):
    return bool(_aui.ui_menu_item(str(label), str(shortcut), 1 if selected else 0, 1 if enabled else 0))


# ── Advanced inputs ─────────────────────────────────────────────────────────

def input_multiline(label, text_value, width=0, height=100):
    return _aui.ui_input_multiline(str(label), str(text_value), float(width), float(height))


def input_int(label, val, step=1):
    return int(_aui.ui_input_int(str(label), int(val), int(step)))


def input_float(label, val, step=0.0):
    return float(_aui.ui_input_float(str(label), float(val), float(step)))


def slider_int(label, val, minimum, maximum):
    return int(_aui.ui_slider_int(str(label), int(val), int(minimum), int(maximum)))


def drag_float(label, val, speed=0.1, minimum=0.0, maximum=0.0):
    return float(_aui.ui_drag_float(str(label), float(val), float(speed), float(minimum), float(maximum)))


def color_edit(label, color_hex="#3b82f6"):
    return _aui.ui_color_edit(str(label), str(color_hex))


def radio_button(label, active):
    return bool(_aui.ui_radio_button(str(label), 1 if active else 0))


# ── Interactivity & input state ─────────────────────────────────────────────

def invisible_button(id, width, height):
    """Invisible clickable/hoverable hit area (useful over custom 2D drawings)."""
    return bool(_aui.ui_invisible_button(str(id), float(width), float(height)))


def mouse_down(button=0):
    """button: 0=left, 1=right, 2=middle."""
    return bool(_aui.ui_mouse_down(int(button)))


def mouse_clicked(button=0):
    """button: 0=left, 1=right, 2=middle."""
    return bool(_aui.ui_mouse_clicked(int(button)))


def mouse_wheel():
    return float(_aui.ui_mouse_wheel())


def key_pressed(key_name):
    """Returns True when key (e.g. 'enter', 'escape', 'ctrl+s', 'a') is pressed."""
    return bool(_aui.ui_key_pressed(str(key_name)))


# ── Style & typography ──────────────────────────────────────────────────────

def push_style_var(name, v1, v2=None):
    return bool(_aui.ui_push_style_var(str(name), float(v1), None if v2 is None else float(v2)))


def pop_style_var(count=1):
    _aui.ui_pop_style_var(int(count))


def push_font(kind="regular", size=0.0):
    """kind: 'regular', 'bold', or 'mono'. Optional size > 0 sets font size in px."""
    return bool(_aui.ui_push_font(str(kind), float(size)))


def pop_font():
    _aui.ui_pop_font()


def drag_drop_source(tag, payload, preview=""):
    """Attach a drag source to the previous widget. Returns True while dragging."""
    return bool(_aui.ui_drag_drop_source(str(tag), str(payload), str(preview or payload)))


def drag_drop_target(tag):
    """Make the previous widget a drop target for `tag`. Returns payload str or None."""
    return _aui.ui_drag_drop_target(str(tag))


# ── Extended 2D primitives, clip rect & pan/zoom canvas ─────────────────────

def polyline(points, color="#3b82f6", width=1.5, closed=False):
    _aui.ui_polyline(json.dumps([[float(p[0]), float(p[1])] for p in points]), str(color), float(width), 1 if closed else 0)


def polygon(points, color="#3b82f6", border=0.0):
    _aui.ui_polygon(json.dumps([[float(p[0]), float(p[1])] for p in points]), str(color), float(border))


def ellipse(x, y, rx, ry, color="#3b82f6", border=0.0):
    _aui.ui_ellipse(float(x), float(y), float(rx), float(ry), str(color), float(border))


def arc(x, y, radius, start_angle, end_angle, color="#3b82f6", width=2.0, segments=24):
    _aui.ui_arc(float(x), float(y), float(radius), float(start_angle), float(end_angle), str(color), float(width), int(segments))


def pie(x, y, radius, start_angle, end_angle, color="#3b82f6", border=0.0, segments=24):
    _aui.ui_pie(float(x), float(y), float(radius), float(start_angle), float(end_angle), str(color), float(border), int(segments))


def rect_gradient(x, y, width, height, col_tl, col_tr=None, col_br=None, col_bl=None):
    """4-corner gradient rectangle. Pass 2 colors for a horizontal gradient."""
    tr = col_tr if col_tr is not None else col_tl
    br = col_br if col_br is not None else tr
    bl = col_bl if col_bl is not None else col_tl
    _aui.ui_rect_gradient(float(x), float(y), float(width), float(height), str(col_tl), str(tr), str(br), str(bl))


def push_clip(x, y, width, height):
    _aui.ui_push_clip(float(x), float(y), float(width), float(height))


def pop_clip():
    _aui.ui_pop_clip()


class clip_rect:
    """Clip all 2D drawing inside `(x, y, width, height)`."""

    def __init__(self, x, y, width, height):
        self._args = (float(x), float(y), float(width), float(height))

    def __enter__(self):
        _aui.ui_push_clip(*self._args)

    def __exit__(self, *_):
        _aui.ui_pop_clip()


_CANVAS_STATE = {}


class canvas:
    """Interactive 2D canvas with local coordinates, optional pan (drag) & zoom (scroll), and clipping.

    Usage:
        with ui.canvas("my_canvas", 0, 240) as c:
            c.rect(10, 10, 120, 60, "#3b82f6", corner=6)
            c.text(20, 30, "Hello", "#ffffff")
    """

    def __init__(self, name, width=0, height=240, bg="#111214", border=True, pan_zoom=True):
        self._name = str(name)
        self._req_w = float(width)
        self._req_h = float(height)
        self._bg = str(bg)
        self._border = bool(border)
        self._pan_zoom = bool(pan_zoom)
        self.x = 0.0
        self.y = 0.0
        self.w = 0.0
        self.h = 0.0
        self.ox = 0.0
        self.oy = 0.0
        self.zoom = 1.0
        self.hovered = False
        self.clicked = False
        self.right_clicked = False

    def __enter__(self):
        ax, ay = avail_size()
        self.w = max(40.0, ax if self._req_w <= 0 else self._req_w)
        self.h = max(40.0, ay if self._req_h <= 0 else self._req_h)
        self.x, self.y = cursor_screen_pos()
        st = _CANVAS_STATE.setdefault(self._name, {"ox": 0.0, "oy": 0.0, "zoom": 1.0, "last_mx": 0.0, "last_my": 0.0, "dragging": False})
        self.clicked = invisible_button("##canvas_" + self._name, self.w, self.h)
        self.hovered = is_item_hovered()
        mx, my = mouse()
        self.right_clicked = self.hovered and mouse_clicked(1)

        if self._pan_zoom:
            if self.hovered:
                wheel = mouse_wheel()
                if wheel != 0.0:
                    old_z = st["zoom"]
                    new_z = max(0.2, min(8.0, old_z * (1.0 + wheel * 0.12)))
                    wx = (mx - self.x - st["ox"]) / old_z
                    wy = (my - self.y - st["oy"]) / old_z
                    st["zoom"] = new_z
                    st["ox"] = mx - self.x - wx * new_z
                    st["oy"] = my - self.y - wy * new_z
            if self.hovered and (mouse_down(2) or mouse_down(0)):
                if st["dragging"]:
                    st["ox"] += mx - st["last_mx"]
                    st["oy"] += my - st["last_my"]
                st["dragging"] = True
            else:
                st["dragging"] = False
            st["last_mx"], st["last_my"] = mx, my

        self.ox = st["ox"]
        self.oy = st["oy"]
        self.zoom = st["zoom"]

        rect(self.x, self.y, self.w, self.h, self._bg, border=0.0, corner=6.0)
        if self._border:
            rect(self.x, self.y, self.w, self.h, "#303238", border=1.0, corner=6.0)
        push_clip(self.x, self.y, self.w, self.h)
        return self

    def __exit__(self, *_):
        pop_clip()

    def to_screen(self, lx, ly):
        return (self.x + self.ox + lx * self.zoom, self.y + self.oy + ly * self.zoom)

    def to_world(self, sx, sy):
        return ((sx - self.x - self.ox) / self.zoom, (sy - self.y - self.oy) / self.zoom)

    def line(self, x1, y1, x2, y2, color="#3b82f6", width=1.5):
        sx1, sy1 = self.to_screen(x1, y1)
        sx2, sy2 = self.to_screen(x2, y2)
        line(sx1, sy1, sx2, sy2, color, width)

    def rect(self, x, y, width, height, color="#3b82f6", border=0.0, corner=0.0):
        sx, sy = self.to_screen(x, y)
        rect(sx, sy, width * self.zoom, height * self.zoom, color, border, corner * self.zoom)

    def rect_gradient(self, x, y, width, height, col_tl, col_tr=None, col_br=None, col_bl=None):
        sx, sy = self.to_screen(x, y)
        rect_gradient(sx, sy, width * self.zoom, height * self.zoom, col_tl, col_tr, col_br, col_bl)

    def circle(self, x, y, radius, color="#3b82f6", border=0.0):
        sx, sy = self.to_screen(x, y)
        circle(sx, sy, radius * self.zoom, color, border)

    def ellipse(self, x, y, rx, ry, color="#3b82f6", border=0.0):
        sx, sy = self.to_screen(x, y)
        ellipse(sx, sy, rx * self.zoom, ry * self.zoom, color, border)

    def arc(self, x, y, radius, start_angle, end_angle, color="#3b82f6", width=2.0, segments=24):
        sx, sy = self.to_screen(x, y)
        arc(sx, sy, radius * self.zoom, start_angle, end_angle, color, width, segments)

    def pie(self, x, y, radius, start_angle, end_angle, color="#3b82f6", border=0.0, segments=24):
        sx, sy = self.to_screen(x, y)
        pie(sx, sy, radius * self.zoom, start_angle, end_angle, color, border, segments)

    def triangle(self, x1, y1, x2, y2, x3, y3, color="#3b82f6", border=0.0):
        sx1, sy1 = self.to_screen(x1, y1)
        sx2, sy2 = self.to_screen(x2, y2)
        sx3, sy3 = self.to_screen(x3, y3)
        triangle(sx1, sy1, sx2, sy2, sx3, sy3, color, border)

    def bezier(self, x1, y1, x2, y2, x3, y3, x4, y4, color="#38bdf8", width=1.5):
        sx1, sy1 = self.to_screen(x1, y1)
        sx2, sy2 = self.to_screen(x2, y2)
        sx3, sy3 = self.to_screen(x3, y3)
        sx4, sy4 = self.to_screen(x4, y4)
        bezier(sx1, sy1, sx2, sy2, sx3, sy3, sx4, sy4, color, width)

    def polyline(self, points, color="#3b82f6", width=1.5, closed=False):
        polyline([self.to_screen(p[0], p[1]) for p in points], color, width, closed)

    def polygon(self, points, color="#3b82f6", border=0.0):
        polygon([self.to_screen(p[0], p[1]) for p in points], color, border)

    def text(self, x, y, value, color="#e5e7eb"):
        sx, sy = self.to_screen(x, y)
        text_at(sx, sy, value, color)


def push_id(id):
    _aui.ui_push_id(str(id))


def pop_id():
    _aui.ui_pop_id()
