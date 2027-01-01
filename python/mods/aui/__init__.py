"""A-UI Python SDK for live GPU-rendered mods.

Mods live in `workspace/mods/<name>.py` and hot-reload whenever saved:

    import aui
    from aui import ui

    def draw():
        ui.value("Clicks", aui.state.get("n", 0))
        if ui.button("Add"):
            aui.state["n"] = aui.state.get("n", 0) + 1

    aui.panel("Counter", draw)
"""
import json
import _aui

from . import ui

state = {}

__all__ = ["panel", "command", "on", "emit", "call", "log", "warn", "state", "ui"]


def _set_state(new_state):
    global state
    state = new_state


def panel(title, draw):
    """Register a live dockable GPU panel drawn every frame."""
    _aui.panel(str(title), draw)


def command(id, title, run):
    """Register a callable command."""
    _aui.command(str(id), str(title), run)


def on(event, handler):
    """Subscribe to an A-UI event (`frame`, `chat_message`, `mod_loaded`, `service_log`, or custom)."""
    _aui.on(str(event), handler)


def emit(event, **payload):
    """Emit an event through A-UI's event bus to wake subscribed mods."""
    return call("event.emit", event=str(event), payload=payload)


def call(operation, **params):
    """Invoke any operation from A-UI's OperationRegistry."""
    raw = _aui.call(str(operation), json.dumps(params))
    return json.loads(raw) if raw else {}


def log(*values):
    _aui.log("info", " ".join(map(str, values)))


def warn(*values):
    _aui.log("warning", " ".join(map(str, values)))
