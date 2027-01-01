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


def same_line():
    _aui.ui_same_line()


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


def viewport_3d(name, width=0, height=280, cubes=None, lines=None, points=None, grid=True, axes=True, bg="#111214"):
    """Interactive GPU 3D viewport (drag to orbit, scroll to zoom).

    - cubes: [[x, y, z, size, "#hex"], ...]
    - lines: [[x1, y1, z1, x2, y2, z2, "#hex"], ...]
    - points: [[x, y, z, radius, "#hex"], ...]
    """
    scene = {
        "cubes": cubes or [],
        "lines": lines or [],
        "points": points or [],
        "grid": bool(grid),
        "axes": bool(axes),
        "bg": str(bg),
    }
    _aui.ui_viewport_3d(str(name), float(width), float(height), json.dumps(scene))


class child:
    """Scrollable child region inside a panel: `with ui.child('list', 0, 160): ...`"""

    def __init__(self, name, width=0, height=0):
        self._args = (str(name), float(width), float(height))

    def __enter__(self):
        _aui.ui_begin_child(*self._args)

    def __exit__(self, *_):
        _aui.ui_end_child()
