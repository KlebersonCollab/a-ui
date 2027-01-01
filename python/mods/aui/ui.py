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


def input(label, text_value):
    return _aui.ui_input(str(label), str(text_value))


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


def viewport_3d(name, width=0, height=280, cubes=None, triangles=None, lines=None, points=None, grid=True, axes=True, bg="#111214"):
    """Interactive GPU 3D viewport (drag to orbit, scroll to zoom).

    - cubes: [[x, y, z, size, "#hex"], ...]
    - triangles: [[x1, y1, z1, x2, y2, z2, x3, y3, z3, "#hex"], ...]
    - lines: [[x1, y1, z1, x2, y2, z2, "#hex"], ...]
    - points: [[x, y, z, radius, "#hex"], ...]
    """
    scene = {
        "cubes": cubes or [],
        "triangles": triangles or [],
        "lines": lines or [],
        "points": points or [],
        "grid": bool(grid),
        "axes": bool(axes),
        "bg": str(bg),
    }
    _aui.ui_viewport_3d(str(name), float(width), float(height), json.dumps(scene))


def tooltip(value):
    _aui.ui_tooltip(str(value))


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
