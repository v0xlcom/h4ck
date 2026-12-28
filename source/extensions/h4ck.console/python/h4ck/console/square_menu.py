"""Cyan and log-grey squares in place of white menu checks."""

from __future__ import annotations

import omni.ui as ui
from omni.kit.menu.core import uiMenu, uiMenuItem
from omni.kit.menu.utils.app_menu import IconMenuDelegate


class SquareMenuDelegate(IconMenuDelegate):
    """Check marks as 6 px squares. On is cyan, off is log grey, hover is magenta."""

    _SQUARE = 6
    _CYAN = 0xFFE6BF26
    _LOG_BG = 0xFF24211F
    _MAGENTA = 0xFFFF00FF
    # Shared by all instances, by entry name: whether it is on, and its square on the screen.
    _states: dict = {}
    _squares: dict = {}

    @classmethod
    def set_state(cls, name: str, on: bool) -> None:
        """Recolor a square. Kit builds it once, and changing `checked` later does not draw it again."""
        cls._states[name] = on
        if name in cls._squares:
            cls._squares[name].style = {"background_color": cls._CYAN if on else cls._LOG_BG}

    @classmethod
    def forget(cls) -> None:
        cls._states.clear()
        cls._squares.clear()

    def _is_on(self, item) -> bool:
        # A click flips `checked` by itself, also when the window did not follow.
        return bool(self._states.get(item.text, item.checked))

    def _tick_color(self, checked: bool, hovered: bool) -> int:
        if hovered:
            return self._MAGENTA
        if checked:
            return self._CYAN
        return self._LOG_BG

    def _place_square(self, item):
        if not getattr(item, "checkable", False):
            super()._build_item_tick(item)
            return None
        side = self._SQUARE
        pad = max(0.0, (self.TICK_SIZE - side) / 2.0)
        rect = None
        ui.Spacer(width=self.TICK_SPACING[0])
        with ui.VStack(width=self.TICK_SIZE):
            ui.Spacer()
            with ui.HStack(height=side):
                ui.Spacer(width=pad)
                rect = ui.Rectangle(
                    width=side,
                    height=side,
                    style={"background_color": self._tick_color(self._is_on(item), False)},
                )
                ui.Spacer()
            ui.Spacer()
        ui.Spacer(width=self.TICK_SPACING[1])
        self._squares[item.text] = rect
        return rect

    def _build_item_tick(self, item):
        self._place_square(item)

    def build_item(self, item):
        if isinstance(item, ui.Separator) or not isinstance(item, (uiMenu, uiMenuItem)):
            return super().build_item(item)

        square = None
        with ui.VStack():
            row = ui.HStack(height=0, style=self._build_item_get_style(item))
            with row:
                self._build_item_header(item)
                square = self._place_square(item)
                self._build_item_glyph(item)
                self._build_item_label(item)
                self._build_item_hotkey(item)
                self._build_item_subdir(item)
        if square is not None and hasattr(row, "set_mouse_hovered_fn"):

            def on_hover(hovered, rect=square, menu_item=item):
                rect.style = {"background_color": self._tick_color(self._is_on(menu_item), bool(hovered))}

            row.set_mouse_hovered_fn(on_hover)
        return None
