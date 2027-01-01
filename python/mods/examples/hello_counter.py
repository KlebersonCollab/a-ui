"""
name: Hello Counter
id: hello_counter
version: 0.1.0
description: Minimal example mod with a live button, counter state, and Settings entry.
author: A-UI
"""
import aui
from aui import ui

step = aui.setting("step", "Increment step", 1, kind="number")
aui.state.setdefault("clicks", 0)


def draw():
    ui.value("Clicks", aui.state["clicks"])
    if ui.button("Add"):
        aui.state["clicks"] += int(step)
    ui.same_line()
    if ui.button("Reset"):
        aui.state["clicks"] = 0


aui.panel("Hello Counter", draw)
