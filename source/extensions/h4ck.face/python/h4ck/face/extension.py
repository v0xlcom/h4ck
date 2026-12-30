"""The Face window. While it is open, a second Kit process renders the head; closing it frees the GPU memory."""

from __future__ import annotations

import ctypes
import os
import struct
import subprocess

import carb.eventdispatcher
import carb.settings
import omni.ext
import omni.kit.app
import omni.ui as ui

_MAGIC = 0x45434146
_MAGENTA = 0xFFFF00FF
_GREY = 0xFF8A8A8A


def _root() -> str:
    """The repo folder, which holds face/."""
    path = os.environ.get("H4CK_ROOT") or os.path.realpath(__file__)
    while path not in ("", "/"):
        if os.path.exists(os.path.join(path, "face", "render.py")):
            return path
        path = os.path.dirname(path)
    return ""


class FaceExtension(omni.ext.IExt):
    def on_startup(self, ext_id):
        runtime = os.environ.get("XDG_RUNTIME_DIR", "/tmp")
        self._frame_path = os.path.join(runtime, f"h4ck-face-{os.getpid()}.frame")
        self._process = None
        self._output = b""
        self._stamp = None
        self._open = False
        self._start_frames = 10  # Kit shows a window that was hidden before its first frames.
        self._dock_frames = 5
        self._provider = ui.ByteImageProvider()
        self._window = None
        self._status = None
        self._build()
        self._window.visible = False
        ui.Workspace.set_show_window_fn("Face", self._show)
        self._update = carb.eventdispatcher.get_eventdispatcher().observe_event(
            event_name=omni.kit.app.GLOBAL_EVENT_UPDATE, on_event=self._on_frame, observer_name="h4ck.face.frame"
        )

    def on_shutdown(self):
        self._update = None
        ui.Workspace.set_show_window_fn("Face", None)
        self._stop()
        self._status = None
        if self._window:
            self._window.destroy()
            self._window = None

    def _build(self):
        flags = ui.WINDOW_FLAGS_NO_SCROLLBAR | ui.WINDOW_FLAGS_NO_SAVED_SETTINGS
        self._window = ui.Window("Face", width=360, height=400, flags=flags)
        with self._window.frame:
            with ui.VStack(spacing=4):
                self._status = ui.Label("", height=20, style={"color": _GREY})
                ui.ImageWithProvider(self._provider, fill_policy=ui.IwpFillPolicy.IWP_PRESERVE_ASPECT_FIT)

    def _show(self, visible):
        if self._window:
            self._window.visible = visible

    def _say(self, text, color=_GREY):
        if self._status:
            self._status.text = text
            self._status.style = {"color": color}

    def _start(self):
        root = _root()
        if not os.path.exists(os.path.join(root, "face", "assets", "claire", "claire_a2f.usda")):
            self._say("No head yet: run face/setup.sh", _MAGENTA)
            return
        # Not from ${kit}: that resolves to the packman cache, which has no extscache.
        release = os.path.join(root, "_build", "linux-x86_64", "release")
        command = [
            os.path.join(release, "kit", "kit"),
            os.path.join(root, "source", "apps", "h4ck.face.render.kit"),
            "--no-window",
            "--portable-root", os.path.join(root, "_build", "face-data"),
            "--ext-folder", os.path.join(release, "exts"),
            "--ext-folder", os.path.join(release, "extscache"),
            "--/app/extensions/registryEnabled=false",
            "--exec", os.path.join(root, "face", "render.py"),
        ]
        # This Kit's paths are not for the other one.
        env = {k: v for k, v in os.environ.items() if not k.startswith(("LD_", "PYTHON", "CARB_"))}
        env["H4CK_FACE_FRAME"] = self._frame_path
        try:
            self._process = subprocess.Popen(command, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        except OSError as exc:
            self._say(f"Could not start the renderer: {exc}", _MAGENTA)
            return
        os.set_blocking(self._process.stdout.fileno(), False)
        self._say("Loading the head... the first time takes a few minutes")

    def _stop(self):
        """The renderer ends by itself when its stdin closes. Waiting here would hold up h4ck."""
        if self._process and self._process.stdin and not self._process.stdin.closed:
            self._process.stdin.close()

    def _read(self):
        try:
            data = os.read(self._process.stdout.fileno(), 65536)
        except BlockingIOError:
            return
        lines = (self._output + data).split(b"\n")
        self._output = lines.pop()[-4096:]
        for line in lines:
            if not line.startswith(b"face: "):
                continue
            word = line[6:].decode("utf-8", "replace")
            if word == "ready":
                self._say("")
            elif word.startswith("error "):
                self._say(word, _MAGENTA)

    def _draw(self):
        try:
            stamp = os.stat(self._frame_path).st_mtime_ns
            if stamp == self._stamp:
                return
            with open(self._frame_path, "rb") as handle:
                data = handle.read()
        except OSError:
            return
        self._stamp = stamp
        if len(data) < 16:
            return
        magic, width, height, _number = struct.unpack_from("<4I", data)
        if magic != _MAGIC or len(data) != 16 + width * height * 4:
            return
        # A pointer to the pixels: converting them to a Python list would be far too slow.
        pixels = ctypes.create_string_buffer(data[16:], width * height * 4)
        new = ctypes.pythonapi.PyCapsule_New
        new.restype = ctypes.py_object
        new.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_void_p]
        self._provider.set_raw_bytes_data(new(ctypes.addressof(pixels), None, None), [width, height])

    def _dock(self):
        # A restored layout places the window itself.
        if carb.settings.get_settings().get("/exts/h4ck/layout/restoring"):
            return
        terminal = ui.Workspace.get_window("Terminal")
        window = ui.Workspace.get_window("Face")
        if terminal and window and not window.docked:
            window.dock_in(terminal, ui.DockPosition.RIGHT, 0.3)

    def _on_frame(self, _event):
        if self._start_frames > 0:
            self._start_frames -= 1
            if self._start_frames == 0 and self._window:
                self._window.visible = False
            return
        visible = bool(self._window and self._window.visible)
        if visible and not self._open:
            self._open = True
            if self._process is None:
                self._start()
        elif not visible and self._open:
            self._open = False
            self._stop()
        if visible and self._dock_frames > 0:
            self._dock_frames -= 1
            if self._dock_frames == 0:
                self._dock()
        if self._process is None:
            return
        self._read()
        if self._process.poll() is None:
            if visible:
                self._draw()
            return
        expected = self._process.stdin.closed
        self._process = None
        self._output = b""
        if not expected:
            self._say("The renderer ended. Close and open this window to start it again", _MAGENTA)
        elif visible:
            self._start()  # Closed and opened again while the old renderer was still ending.
