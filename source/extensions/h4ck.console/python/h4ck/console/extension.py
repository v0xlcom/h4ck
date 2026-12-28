import omni.ext
import omni.kit.async_engine

from .commands import watch_commands
from .menus import attach_top_bar, begin_layout_restore, hold_console_bottom, load_quick_layout, watch_windows
from .square_menu import SquareMenuDelegate
from .toolbar import apply_console_toolbar


class H4ckConsoleExtension(omni.ext.IExt):
    def on_startup(self, ext_id):
        begin_layout_restore()
        omni.kit.async_engine.run_coroutine(apply_console_toolbar())
        omni.kit.async_engine.run_coroutine(attach_top_bar())
        omni.kit.async_engine.run_coroutine(hold_console_bottom())
        omni.kit.async_engine.run_coroutine(load_quick_layout())
        self._commands = watch_commands()
        self._windows = watch_windows()

    def on_shutdown(self):
        self._commands = None
        self._windows = None
        SquareMenuDelegate.forget()
