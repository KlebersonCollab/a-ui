"""Comprehensive unit tests for python/mods/aui/__init__.py and python/mods/aui/ui.py.

Uses a lightweight in-memory `_aui` stub so tests run without a GPU window.
"""
import json
import os
import sys
import tempfile
import types
import unittest

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
SDK_ROOT = os.path.join(REPO_ROOT, "python", "mods")
if SDK_ROOT not in sys.path:
    sys.path.insert(0, SDK_ROOT)


class StubAui:
    def __init__(self):
        self.calls = []
        self.bool_return = True
        self.float_return = 1.5
        self.int_return = 7
        self.str_return = "ok"
        self.tuple2_return = (10.0, 20.0)
        self.area_return = json.dumps([1.0, 2.0, 300.0, 200.0])
        self.mouse_return = json.dumps([50.0, 60.0])
        self.text_size_return = json.dumps([42.0, 14.0])
        self.drag_payload = "item-1"
        self.vp3d_return = json.dumps({"hovered": "cube:0", "picked": None, "camera": {"yaw": 0.7}})

    def _rec(self, name, *args):
        self.calls.append((name, args))

    def __getattr__(self, name):
        def fn(*args):
            self._rec(name, *args)
            if name in ("call",):
                return json.dumps({"ok": True, "op": args[0], "params": json.loads(args[1])})
            if name in ("setting",):
                return args[3]
            if name in ("get_setting",):
                return json.dumps("saved_val")
            if name == "ui_viewport_3d":
                return self.vp3d_return
            if name == "ui_area":
                return self.area_return
            if name == "ui_mouse":
                return self.mouse_return
            if name == "ui_text_size":
                return self.text_size_return
            if name in ("ui_cursor_screen_pos", "ui_avail_size"):
                return self.tuple2_return
            if name == "ui_code_editor":
                return ("code()", True)
            if name == "ui_drag_drop_target":
                return self.drag_payload
            if name in ("ui_input", "ui_input_multiline", "ui_combo", "ui_color_edit"):
                return self.str_return
            if name in ("ui_slider", "ui_input_float", "ui_drag_float", "ui_mouse_wheel"):
                return self.float_return
            if name in ("ui_input_int", "ui_slider_int"):
                return self.int_return
            if name in (
                "ui_button", "ui_checkbox", "ui_hovered", "ui_clicked",
                "ui_begin_tabs", "ui_begin_tab", "ui_selectable",
                "ui_is_item_hovered", "ui_push_color", "ui_collapsing_header",
                "ui_tree_node", "ui_begin_popup", "ui_begin_context_menu",
                "ui_begin_modal", "ui_menu_item", "ui_radio_button",
                "ui_invisible_button", "ui_mouse_down", "ui_mouse_clicked",
                "ui_key_pressed", "ui_push_style_var", "ui_push_font",
                "ui_drag_drop_source",
            ):
                return self.bool_return
            return None
        return fn


stub = StubAui()
sys.modules["_aui"] = stub

import aui  # noqa: E402
from aui import ui  # noqa: E402


class TestAuiCore(unittest.TestCase):
    def setUp(self):
        stub.calls.clear()
        aui._set_state({"__mod_name__": "demo"})

    def test_state_and_registration(self):
        def draw():
            pass
        aui.panel("My Panel", draw)
        aui.command("cmd.id", "Run", draw)
        aui.on("frame", draw)
        self.assertEqual([c[0] for c in stub.calls], ["panel", "command", "on"])

    def test_direct_module_helpers(self):
        self.assertIn("panel", aui.__all__)
        self.assertIn("ui", aui.__all__)
        self.assertEqual(aui.state["__mod_name__"], "demo")

    def test_settings_and_call_and_emit(self):
        val = aui.setting("mode", "Mode", "fast", kind="choice", choices=["fast", "slow"])
        self.assertEqual(val, "fast")
        self.assertEqual(aui.get_setting("mode", "default"), "saved_val")
        res = aui.call("mod.list", scope="all")
        self.assertTrue(res["ok"])
        self.assertEqual(res["params"], {"scope": "all"})
        ev = aui.emit("custom_evt", n=3)
        self.assertEqual(ev["op"], "event.emit")
        aui.log("hello", 123)
        aui.warn("careful")
        self.assertEqual(stub.calls[-2], ("log", ("info", "hello 123")))
        self.assertEqual(stub.calls[-1], ("log", ("warning", "careful")))


class TestAuiUiWidgets(unittest.TestCase):
    def setUp(self):
        stub.calls.clear()
        ui._CANVAS_STATE.clear()

    def test_basic_widgets(self):
        ui.text("hi")
        ui.text_colored("err", "#ff0000")
        ui.value("k", 42)
        self.assertTrue(ui.button("Go", 120))
        self.assertTrue(ui.checkbox("Flag", True))
        self.assertTrue(ui.radio_button("Opt", True))
        self.assertEqual(ui.slider("S", 1.0, 0.0, 10.0), 1.5)
        self.assertEqual(ui.slider_int("SI", 2, 0, 10), 7)
        self.assertEqual(ui.drag_float("DF", 1.0, 0.2, 0.0, 5.0), 1.5)
        self.assertEqual(ui.input("Name", "abc", hint="type here"), "ok")
        self.assertEqual(ui.input_multiline("Bio", "text", 200, 80), "ok")
        self.assertEqual(ui.input_int("Count", 3, 1), 7)
        self.assertEqual(ui.input_float("Ratio", 0.5, 0.1), 1.5)
        self.assertEqual(ui.combo("C", "a", ["a", "b"]), "ok")
        self.assertEqual(ui.color_edit("Col", "#3b82f6"), "ok")
        self.assertTrue(ui.selectable("Row", True, 100, 20))
        ui.progress(0.5, "50%")
        ui.table("tbl", ["A", "B"], [[1, 2]])
        ui.plot_line("L", [1, 2, 3], 60)
        ui.plot_bar("B", [1, 2, 3], 60)
        ui.image("pic.png", 100, 80)
        ui.code_view("cv", "print(1)", "python", 200, 100, 1)
        ui.diff_view("dv", "+a\n-b", 200, 100)
        self.assertEqual(ui.code_editor("ce", "x=1", 200, 100), ("code()", True))
        # Verify hint was passed through to native binding
        input_call = [c for c in stub.calls if c[0] == "ui_input"][0]
        self.assertEqual(input_call[1], ("Name", "abc", "type here"))

    def test_layout_containers(self):
        ui.same_line(5, 2)
        ui.separator()
        ui.spacing()
        ui.dummy(10, 20)
        ui.indent(12)
        ui.unindent(12)
        ui.align_text()
        ui.columns(2, "cols", True)
        ui.next_column()
        self.assertTrue(ui.collapsing_header("Sec", True))
        with ui.group():
            ui.text("inside group")
        with ui.child("ch", 0, 120, border=True):
            ui.text("inside child")
        with ui.tabs("t") as ok:
            self.assertTrue(ok)
            with ui.tab("Tab 1") as t_ok:
                self.assertTrue(t_ok)
        with ui.tree_node("src", default_open=True, leaf=False, selected=True) as tn_ok:
            self.assertTrue(tn_ok)
        ui.tree_pop()
        with ui.disabled(True):
            ui.button("Disabled")
        names = [c[0] for c in stub.calls]
        for expected in (
            "ui_begin_group", "ui_end_group", "ui_begin_child", "ui_end_child",
            "ui_begin_tabs", "ui_end_tabs", "ui_begin_tab", "ui_end_tab",
            "ui_tree_node", "ui_tree_pop", "ui_begin_disabled", "ui_end_disabled",
        ):
            self.assertIn(expected, names)

    def test_popups_menus_and_interactivity(self):
        ui.open_popup("p1")
        with ui.popup("p1") as ok:
            self.assertTrue(ok)
            self.assertTrue(ui.menu_item("Save", "Ctrl+S", False, True))
        with ui.context_menu("cm") as ok:
            self.assertTrue(ok)
        with ui.modal("Confirm", close_button=True) as ok:
            self.assertTrue(ok)
            ui.close_current_popup()
        ui.tooltip("hint")
        self.assertTrue(ui.invisible_button("hit", 40, 40))
        self.assertTrue(ui.drag_drop_source("card", "42", "Card 42"))
        self.assertEqual(ui.drag_drop_target("card"), "item-1")
        self.assertTrue(ui.hovered())
        self.assertTrue(ui.is_item_hovered())
        self.assertTrue(ui.clicked())
        self.assertEqual(ui.area(), (1.0, 2.0, 300.0, 200.0))
        self.assertEqual(ui.avail_size(), (10.0, 20.0))
        self.assertEqual(ui.cursor_screen_pos(), (10.0, 20.0))
        self.assertEqual(ui.text_size("hi"), (42.0, 14.0))
        self.assertEqual(ui.mouse(), (50.0, 60.0))
        self.assertTrue(ui.mouse_down(0))
        self.assertTrue(ui.mouse_clicked(1))
        self.assertEqual(ui.mouse_wheel(), 1.5)
        self.assertTrue(ui.key_pressed("ctrl+s"))
        self.assertTrue(ui.push_color("text", "#ffffff"))
        ui.pop_color(1)
        self.assertTrue(ui.push_style_var("frame_rounding", 6.0))
        self.assertTrue(ui.push_style_var("frame_padding", 8.0, 4.0))
        ui.pop_style_var(2)
        self.assertTrue(ui.push_font("bold", 18.0))
        ui.pop_font()
        ui.push_id("row-1")
        ui.pop_id()

    def test_2d_primitives_and_canvas(self):
        ui.line(0, 0, 10, 10, "#fff", 2)
        ui.rect(0, 0, 10, 10, "#fff", 1, 3)
        ui.rect_gradient(0, 0, 10, 10, "#000", "#fff")
        ui.circle(5, 5, 3, "#fff", 1)
        ui.ellipse(5, 5, 6, 3, "#fff", 0)
        ui.arc(5, 5, 4, 0, 3.14, "#fff", 2, 16)
        ui.pie(5, 5, 4, 0, 1.57, "#fff", 0, 16)
        ui.triangle(0, 0, 10, 0, 5, 10, "#fff", 0)
        ui.bezier(0, 0, 5, 5, 10, 5, 15, 0, "#fff", 1.5)
        ui.polyline([(0, 0), (5, 5), (10, 0)], "#fff", 1.5, True)
        ui.polygon([(0, 0), (10, 0), (10, 10)], "#fff", 0)
        ui.text_at(1, 2, "txt", "#fff")
        ui.push_clip(0, 0, 100, 100)
        ui.pop_clip()
        with ui.clip_rect(0, 0, 50, 50):
            pass

        with ui.canvas("cv1", 0, 200, pan_zoom=True) as c:
            wx, wy = c.to_world(50.0, 60.0)
            sx, sy = c.to_screen(wx, wy)
            self.assertAlmostEqual(sx, 50.0)
            self.assertAlmostEqual(sy, 60.0)
            c.line(0, 0, 10, 10)
            c.rect(0, 0, 20, 20)
            c.rect_gradient(0, 0, 20, 20, "#000", "#fff")
            c.circle(5, 5, 3)
            c.ellipse(5, 5, 4, 2)
            c.arc(5, 5, 4, 0, 1.5)
            c.pie(5, 5, 4, 0, 1.5)
            c.triangle(0, 0, 5, 0, 2, 5)
            c.bezier(0, 0, 2, 2, 4, 2, 6, 0)
            c.polyline([(0, 0), (1, 1)])
            c.polygon([(0, 0), (2, 0), (2, 2)])
            c.text(2, 2, "ok")

        # Exercise canvas dragging delta branch (frame 2 while mouse is down, no scroll)
        orig_mouse = stub.mouse_return
        orig_float = stub.float_return
        try:
            stub.float_return = 0.0
            with ui.canvas("cv_drag", 0, 200, pan_zoom=True) as c1:
                self.assertEqual(c1.zoom, 1.0)
            stub.mouse_return = json.dumps([75.0, 80.0])
            with ui.canvas("cv_drag", 0, 200, pan_zoom=True) as c2:
                self.assertAlmostEqual(c2.ox, 25.0)
                self.assertAlmostEqual(c2.oy, 20.0)
            stub.bool_return = False
            with ui.canvas("cv_drag", 0, 200, pan_zoom=True) as c3:
                self.assertFalse(c3.hovered)
        finally:
            stub.bool_return = True
            stub.mouse_return = orig_mouse
            stub.float_return = orig_float

    def test_3d_viewport_and_load_obj(self):
        res = ui.viewport_3d(
            "vp",
            cubes=[[0, 0, 0, 1, "#3b82f6"]],
            spheres=[[2, 0, 0, 0.5, "#38bdf8", 10]],
            cylinders=[[-2, 0, 0, 0.4, 1.5, "#a855f7", 10]],
            cones=[[0, 0, 2, 0.5, 1.2, "#fb923c", 10]],
            planes=[[0, -0.5, 0, 6, 6, "#334155"]],
            triangles=[[0, 0, 0, 1, 0, 0, 0, 1, 0, "#ffffff"]],
            lines=[[0, 0, 0, 1, 1, 1, "#ff0000"]],
            points=[[0, 1, 0, 4, "#00ff00"]],
            labels=[[0, 1.5, 0, "Origin", "#ffffff"]],
            wireframe=True,
            camera={"preset": "iso", "fov": 1.0},
        )
        self.assertEqual(res["hovered"], "cube:0")

        with tempfile.NamedTemporaryFile("w", suffix=".obj", delete=False) as tf:
            tf.write("v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nf 1/1 2/2 3/3 4/4\n")
            obj_path = tf.name
        try:
            tris = ui.load_obj(obj_path, scale=2.0, offset=(1.0, 0.0, 0.0), color="#abcdef")
            self.assertEqual(len(tris), 2)  # quad split into 2 triangles
            self.assertEqual(tris[0][0], 1.0)
            self.assertEqual(tris[0][9], "#abcdef")
        finally:
            os.unlink(obj_path)


if __name__ == "__main__":
    unittest.main()
