"""Move the Kit menu bar onto the h4ck top bar and mark windows with squares."""

from __future__ import annotations

import carb
import carb.settings
import omni.kit.app
import omni.kit.menu.utils as menu_utils
import omni.ui as ui
from omni.kit.menu.utils import MenuItemDescription

from .square_menu import SquareMenuDelegate

_REGISTERED = False
_HIDE_SUB = None


def _main_bar():
    try:
        from omni.kit.mainwindow import get_main_window

        window = get_main_window()
        return window.get_main_menu_bar() if window is not None else None
    except Exception:  # noqa: BLE001
        return None


def _creator():
    inst = menu_utils.get_instance()
    return getattr(inst, "_menu_creator", None) if inst else None


def _window_visible(title: str) -> bool:
    window = ui.Workspace.get_window(title)
    return bool(window and window.visible)


def _toggle_window(title: str) -> None:
    ui.Workspace.show_window(title, not _window_visible(title))


def _save_layout() -> None:
    carb.settings.get_settings().set_bool("/exts/h4ck/menu/saveLayout", True)


def _register_h4ck_items() -> None:
    global _REGISTERED
    if _REGISTERED:
        return
    squares = SquareMenuDelegate()
    menu_utils.add_menu_items(
        [
            MenuItemDescription(name="Terminal", ticked=True, ticked_fn=lambda: _window_visible("Terminal"), onclick_fn=lambda: _toggle_window("Terminal")),
            MenuItemDescription(name="Browser", ticked=True, ticked_fn=lambda: _window_visible("Browser"), onclick_fn=lambda: _toggle_window("Browser")),
        ],
        "Window",
        delegate=squares,
    )
    menu_utils.add_menu_items(
        [MenuItemDescription(name="Save as Default", onclick_fn=_save_layout)],
        "Layout",
        delegate=squares,
    )
    _REGISTERED = True


def _hide_lower_bar() -> None:
    bar = _main_bar()
    if bar is not None and bar.visible:
        bar.visible = False


async def hold_console_bottom(attempts: int = 180) -> None:
    """USD Composer's console waits to dock into Content. h4ck has no Content window, so put Console on the bottom."""
    tries = 0
    for frame in range(attempts):
        console = ui.Workspace.get_window("Console")
        terminals = ui.Workspace.get_window("Terminal")
        main_w = 0.0
        try:
            main_w = float(ui.Workspace.get_main_window_width())
        except Exception:  # noqa: BLE001
            main_w = 0.0
        if console is not None and terminals is not None and terminals.docked:
            wide_anchor = main_w <= 1.0 or float(terminals.width) + 8.0 >= main_w
            bottom = False
            if console.docked:
                try:
                    bottom = ui.Workspace.get_dock_position(console.dock_id) == ui.DockPosition.BOTTOM
                except Exception:  # noqa: BLE001
                    bottom = False
            wide = main_w <= 1.0 or float(console.width) + 8.0 >= main_w
            if bottom and wide:
                return
            if wide_anchor and tries < 4 and frame % 20 == 0:
                console.dock_in(terminals, ui.DockPosition.BOTTOM, 0.5)
                tries += 1
        await omni.kit.app.get_app().next_update_async()


async def attach_top_bar(attempts: int = 180) -> None:
    _register_h4ck_items()
    for _ in range(attempts):
        _hide_lower_bar()
        h4ck = ui.Workspace.get_window("h4ck")
        creator = _creator()
        menu_bar = getattr(h4ck, "menu_bar", None) if h4ck is not None else None
        if creator is not None and menu_bar is not None:
            moved = creator._menu_bar is not menu_bar
            plain = not isinstance(getattr(creator, "_icon_delegate", None), SquareMenuDelegate)
            padding = getattr(creator, "_right_padding", None)
            if padding not in (None, 0, 0.0):
                creator.set_right_padding(0)
            if moved or plain or padding not in (None, 0, 0.0):
                creator._menu_bar = menu_bar
                creator._icon_delegate = SquareMenuDelegate()
                creator.rebuild_menus()
            if creator._menu_bar is menu_bar and creator._main_menus:
                global _HIDE_SUB
                if _HIDE_SUB is None:
                    _HIDE_SUB = (
                        omni.kit.app.get_app()
                        .get_update_event_stream()
                        .create_subscription_to_pop(lambda *_: _hide_lower_bar(), name="h4ck.console.hide_lower_bar")
                    )
                _hide_lower_bar()
                return
        await omni.kit.app.get_app().next_update_async()
    carb.log_warn("[h4ck.console] top bar did not take the Kit menus")
