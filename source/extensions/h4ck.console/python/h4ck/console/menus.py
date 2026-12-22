"""Move the Kit menu bar onto the h4ck top bar and mark windows with squares."""

from __future__ import annotations

import json
import os

import carb
import carb.settings
import omni.kit.app
import omni.kit.menu.utils as menu_utils
import omni.ui as ui
from omni.kit.menu.utils import MenuItemDescription

from omni.kit.quicklayout import QuickLayout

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


def quick_layout_path() -> str:
    home = os.environ.get("HOME") or "/tmp"
    return os.path.join(home, ".local", "share", "h4ck", "quicklayout.json")


def _save_layout() -> None:
    path = quick_layout_path()
    os.makedirs(os.path.dirname(path), exist_ok=True)
    QuickLayout.save_file(path)
    carb.log_info(f"h4ck layout: saved {path}")


_RESTORING = "/exts/h4ck/layout/restoring"
_SHELL = "###h4ck-"


def begin_layout_restore() -> bool:
    """Call during startup. While set, nothing else docks windows: h4ck.terminal reads this too."""
    settings = carb.settings.get_settings()
    restore = not settings.get("/app/testMode") and os.path.exists(quick_layout_path())
    settings.set(_RESTORING, restore)
    return restore


def _shell_titles(titles) -> list:
    return sorted((t for t in titles if _SHELL in t), key=lambda t: int(t.rsplit("-", 1)[1]))


def _entries(node):
    """Every window description in a saved workspace dump."""
    if isinstance(node, list):
        for child in node:
            yield from _entries(child)
    elif isinstance(node, dict):
        if "title" in node:
            yield node
        yield from _entries(node.get("children", []))


def _repair(data: list) -> None:
    """Put each docked window back into its dock node.

    Kit's dump_workspace leaves the h4ck C++ windows out of their nodes and lists them as floating,
    with the node's dock_id. restore_workspace would then leave them floating.
    """
    leaves = {}

    def walk(node):
        children = node.get("children", [])
        if "dock_id" in node and not any("children" in c or "position" in c for c in children):
            leaves[node["dock_id"]] = children
        for child in children:
            if "title" not in child:
                walk(child)

    walk(data[0])
    for entry in data[1:]:
        if entry.get("visible") and entry.get("dock_id") in leaves:
            leaves[entry["dock_id"]].append(entry)
    moved = {id(entry) for children in leaves.values() for entry in children}
    data[1:] = [entry for entry in data[1:] if id(entry) not in moved]
    # A tab behind another reports a stale size, and restore_workspace takes split ratios from the first tab.
    for children in leaves.values():
        front = next((c for c in children if c.get("selected_in_dock")), None)
        for child in children:
            if front is not None and "title" in child:
                child["width"], child["height"] = front["width"], front["height"]


async def _wait_for_shells(minimum: int = 180, stable: int = 60, limit: int = 900) -> None:
    """h4ck.terminal restores the shells well after startup. Wait until their number stops changing."""
    count, since = -1, 0
    for frame in range(limit):
        now = len(_shell_titles(w.title for w in ui.Workspace.get_windows()))
        since = since + 1 if now == count else 0
        count = now
        if frame >= minimum and since >= stable:
            return
        await omni.kit.app.get_app().next_update_async()


async def load_quick_layout() -> None:
    """Load the default layout once, after the windows it names exist."""
    settings = carb.settings.get_settings()
    if not settings.get(_RESTORING):
        return
    app = omni.kit.app.get_app()
    try:
        await _wait_for_shells()
        with open(quick_layout_path(), encoding="utf-8") as handle:
            data = json.load(handle)
        _repair(data)
        # A shell's number restarts from 1 on each launch, so match shells by their order, not their title.
        saved = _shell_titles(entry["title"] for entry in _entries(data))
        live = _shell_titles(w.title for w in ui.Workspace.get_windows())
        renamed = dict(zip(saved, live))
        for entry in _entries(data):
            entry["title"] = renamed.get(entry["title"], entry["title"])
        # Docking a hidden window has no effect, and h4ck.browser creates its window hidden. Show those first,
        # and give their own deferred docking time to run before the saved place is applied.
        for entry in _entries(data):
            if entry.get("visible"):
                ui.Workspace.show_window(entry["title"], True)
        for _ in range(10):
            await app.next_update_async()
        ui.Workspace.restore_workspace(data, True)
        for _ in range(20):
            await app.next_update_async()
        # Shells opened after the layout was saved join the first saved one as tabs.
        for title in live[len(saved):] if saved else []:
            window, host = ui.Workspace.get_window(title), ui.Workspace.get_window(live[0])
            if window is not None and host is not None and host.docked:
                window.dock_in(host, ui.DockPosition.SAME)
            window = host = None
    except (OSError, ValueError) as exc:
        carb.log_warn(f"h4ck layout: could not load {quick_layout_path()}: {exc}")
    finally:
        settings.set(_RESTORING, False)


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


def _drop_native_layout_menu() -> bool:
    """Take Kit's Window > Layout submenu (omni.kit.quicklayout) out. Layout > Save as Default is the only entry."""
    groups = getattr(_creator(), "_menu_defs", {}).get("Window", [])
    for group in list(groups):
        native = next((item for item in group if item.name == "Layout" and item.sub_menu), None)
        if native is not None:
            # Take only the entry out. quicklayout still owns the list and removes it on shutdown.
            group.remove(native)
            menu_utils.rebuild_menus()
            return True
    return False


def _hide_lower_bar() -> None:
    bar = _main_bar()
    if bar is not None and bar.visible:
        bar.visible = False


async def hold_console_bottom(attempts: int = 180) -> None:
    """USD Composer's console waits to dock into Content. h4ck has no Content window, so put Console on the bottom."""
    # A saved layout decides where Console goes.
    if carb.settings.get_settings().get(_RESTORING):
        return
    tries = 0
    for frame in range(attempts):
        console = ui.Workspace.get_window("Console")
        terminals = ui.Workspace.get_window("Terminal")
        main_w = 0.0
        try:
            main_w = float(ui.Workspace.get_main_window_width())
        except Exception:  # noqa: BLE001
            main_w = 0.0
        if console is not None and console.visible and terminals is not None and terminals.docked:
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
        # omni.ui can unload while this waits. A window handle still held then crashes Kit when it is freed.
        console = terminals = None
        await omni.kit.app.get_app().next_update_async()


async def attach_top_bar(attempts: int = 180) -> None:
    _register_h4ck_items()
    dropped = False
    for _ in range(attempts):
        dropped = dropped or _drop_native_layout_menu()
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
            if dropped and creator._menu_bar is menu_bar and creator._main_menus:
                global _HIDE_SUB
                if _HIDE_SUB is None:
                    _HIDE_SUB = (
                        omni.kit.app.get_app()
                        .get_update_event_stream()
                        .create_subscription_to_pop(lambda *_: _hide_lower_bar(), name="h4ck.console.hide_lower_bar")
                    )
                _hide_lower_bar()
                return
        h4ck = menu_bar = None
        await omni.kit.app.get_app().next_update_async()
    carb.log_warn("[h4ck.console] top bar did not take the Kit menus")
