"""Run the menu and console actions that the h4ck command and MCP server ask for."""

from __future__ import annotations

import json

import carb
import carb.settings
import omni.kit.app
import omni.ui as ui

from .menus import _save_layout, quick_layout_path
from .toolbar import _copy_console_logs

_NAME = "/exts/h4ck/command/name"
_RESULT = "/exts/h4ck/command/result"
_TAIL = 32000


def _toolbar():
    toolbar = getattr(ui.Workspace.get_window("Console"), "_toolbar", None)
    if toolbar is None:
        raise RuntimeError("the Console window is not available")
    return toolbar


def _run(name: str) -> dict:
    if name == "layout.save":
        _save_layout()
        return {"path": quick_layout_path()}
    if name == "console.clear":
        _toolbar()._log_view.clear()
        return {}
    if name == "console.copy":
        _copy_console_logs(_toolbar())
        return {}
    if name == "console.read":
        view = _toolbar()._log_view._console_log_view
        view.select_all_logs()
        text = view.get_selected_log_string() or ""
        return {"text": text[-_TAIL:], "truncated": len(text) > _TAIL}
    raise RuntimeError("unknown command")


def _poll(_event) -> None:
    settings = carb.settings.get_settings()
    name = settings.get(_NAME)
    if not name or settings.get(_RESULT):
        return
    try:
        reply = {"ok": True, **_run(name)}
    except Exception as exc:  # noqa: BLE001
        carb.log_warn(f"[h4ck.console] {name} failed: {exc}")
        reply = {"ok": False, "error": str(exc)}
    settings.set(_RESULT, json.dumps(reply, separators=(",", ":"), ensure_ascii=False))


def watch_commands():
    stream = omni.kit.app.get_app().get_update_event_stream()
    return stream.create_subscription_to_pop(_poll, name="h4ck.console commands")
