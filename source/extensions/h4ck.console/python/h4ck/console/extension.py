import omni.ext
import omni.kit.async_engine

from .menus import attach_top_bar, hold_console_bottom
from .toolbar import apply_console_toolbar


class H4ckConsoleExtension(omni.ext.IExt):
    def on_startup(self, ext_id):
        omni.kit.async_engine.run_coroutine(apply_console_toolbar())
        omni.kit.async_engine.run_coroutine(attach_top_bar())
        omni.kit.async_engine.run_coroutine(hold_console_bottom())

    def on_shutdown(self):
        return
