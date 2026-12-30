"""The renderer of h4ck.face, run by its own Kit process.

It draws the head and writes each picture to $H4CK_FACE_FRAME. It ends when its stdin closes.
speech.py turns what h4ck-voice says into movements, head.py applies them.
"""

import asyncio
import ctypes
import math
import os
import random
import struct
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor

import carb
import omni.kit.app
import omni.usd
from omni.kit.viewport.utility import capture_viewport_to_buffer, get_active_viewport
from pxr import UsdGeom

FACE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [FACE, os.path.join(FACE, "pylib")]
import numpy as np  # noqa: E402

MODEL = os.path.join(FACE, "assets", "audio2face")
if not (os.path.exists(os.path.join(MODEL, "network.onnx")) and os.path.isdir(os.path.join(FACE, "pylib", "onnxruntime"))):
    print("face: error the speech model is missing: run face/setup.sh", file=sys.__stdout__, flush=True)
    omni.kit.app.get_app().post_quit()
    raise SystemExit

from head import Head  # noqa: E402
from speech import RUNTIME, SOUND, Speech  # noqa: E402

FRAME = os.environ.get("H4CK_FACE_FRAME") or os.path.join(RUNTIME, "h4ck-face.frame")
LISTENS = os.path.join(RUNTIME, "h4ck-face.pid")  # Tells h4ck-voice to hand over its sentences.
SIZE = 640
LEAD = 0.12  # A picture is seen this long after it was asked for.
MAGIC = 0x45434146  # "FACE"

stop = threading.Event()


def say(line):
    print("face: " + line, file=sys.__stdout__, flush=True)


def calm_numpy():
    """Two threads for numpy. With one per core they kept 15 cores busy with waiting.

    Kit has loaded numpy before this script runs, so an environment variable would come too late.
    """
    with open("/proc/self/maps", encoding="utf-8") as handle:
        libraries = {line.split(maxsplit=5)[5].strip() for line in handle if "openblas" in line}
    for path in libraries:
        library = ctypes.CDLL(path)
        for name in ("scipy_openblas_set_num_threads64_", "scipy_openblas_set_num_threads", "openblas_set_num_threads"):
            if hasattr(library, name):
                getattr(library, name)(2)
                break


def watch_stdin():
    while os.read(0, 256):
        pass
    stop.set()


class Frames:
    """Writes the newest picture to FRAME. A capture arrives one or two pictures later, so a few are under way."""

    def __init__(self, viewport):
        self.viewport = viewport
        self.waiting = 0
        self.number = 0
        api = ctypes.pythonapi
        api.PyCapsule_GetName.restype = ctypes.c_char_p
        api.PyCapsule_GetName.argtypes = [ctypes.py_object]
        api.PyCapsule_GetPointer.restype = ctypes.c_void_p
        api.PyCapsule_GetPointer.argtypes = [ctypes.py_object, ctypes.c_char_p]

    def request(self):
        if self.waiting < 3:
            self.waiting += 1
            capture_viewport_to_buffer(self.viewport, self._write)

    def _write(self, capsule, size, width, height, _format):
        try:
            if size != width * height * 4:
                say(f"error unexpected picture of {size} bytes")
                return
            api = ctypes.pythonapi
            pointer = api.PyCapsule_GetPointer(capsule, api.PyCapsule_GetName(capsule))
            self.number += 1
            with open(FRAME + ".tmp", "wb") as handle:
                handle.write(struct.pack("<4I", MAGIC, width, height, self.number))
                handle.write(ctypes.string_at(pointer, size))
            os.replace(FRAME + ".tmp", FRAME)
        finally:
            self.waiting -= 1


def bump(t, length):
    return math.sin(math.pi * t / length) ** 2 if 0.0 < t < length else 0.0


def wave(now, *parts):
    """Slow movement that does not seem to repeat: sine waves of (seconds, size)."""
    return sum(size * math.sin(2 * math.pi * now / length + 1.7 * i) for i, (length, size) in enumerate(parts))


class Life:
    """What a face does by itself: blink, look around, breathe and move the head, more so while speaking."""

    def __init__(self, saccades):
        self.saccades = saccades
        self.blink_at = time.monotonic() + 2.0
        self.look = self.look_goal = np.zeros(2)
        self.look_until = 0.0
        self.talk = self.beat = 0.0
        self.last = time.monotonic()

    def step(self, now, loudness):
        """loudness: None while silent. Returns blink, gaze, tilt and shift for Head.pose."""
        passed = min(0.1, now - self.last)
        self.last = now
        self.talk += ((loudness is not None) - self.talk) * (1 - math.exp(-passed / 0.4))
        self.beat += (min(1.0, (loudness or 0.0) / 0.12) - self.beat) * (1 - math.exp(-passed / 0.16))
        if now > self.look_until:
            # Mostly at the user, now and then beside.
            aside = random.random() < 0.25
            goal = np.array([random.uniform(-3, 4), random.uniform(-7, 7)]) if aside else np.zeros(2)
            if np.abs(goal - self.look_goal).max() > 4 and now - self.blink_at > 1.0:
                self.blink_at = now  # A larger look comes with a blink.
            self.look_goal = goal
            self.look_until = now + (random.uniform(0.5, 1.2) if aside else random.uniform(1.5, 4.5))
        self.look = self.look + (self.look_goal - self.look) * (1 - math.exp(-passed / 0.03))
        if now - self.blink_at > 0.3:
            self.blink_at = now + random.uniform(1.8, 5.0)
        since = now - self.blink_at
        # Lids close faster than they open.
        blink = math.sin(math.pi / 2 * since / 0.08) if 0 < since < 0.08 else max(0.0, math.cos(math.pi / 2 * (since - 0.08) / 0.17)) if 0.08 <= since < 0.25 else 0.0
        gaze = self.look + 0.6 * self.saccades[int(now * 30) % len(self.saccades)]
        more = 0.6 + 0.9 * self.talk
        tilt = (
            more * wave(now, (7.3, 0.7), (3.1, 0.35)) + 1.8 * self.beat * self.talk - 0.5 * self.talk + 0.15 * self.look[0],
            more * wave(now, (9.7, 1.3), (4.3, 0.6)) + 0.2 * self.look[1],
            more * wave(now, (11.9, 0.9), (5.3, 0.4)),
        )
        return blink, gaze, tilt, (0.0, wave(now, (4.1, 0.05)), 0.0)


async def animate(head, speech, frames):
    app = omni.kit.app.get_app()
    life = Life(head.saccades)
    worker = ThreadPoolExecutor(1)
    shown = speech.rest[0].copy()
    spoken = None
    share = 0.0
    last = time.monotonic()
    while not stop.is_set():
        now = time.monotonic()
        passed, last = min(0.1, now - last), now
        heard = speech.at(now + LEAD)
        if heard:
            spoken = heard[0]
        share = min(1.0, share + passed / 0.12) if heard else max(0.0, share - passed / 0.25)
        # The expression stays for a moment after the last word, then the face rests.
        shown += (speech.rest[speech.mood if heard else 0] - shown) * (1 - math.exp(-passed / 0.8))
        soft = share * share * (3 - 2 * share)
        result = shown if spoken is None else shown * (1 - soft) + spoken * soft
        work = worker.submit(head.work, result, *life.step(now, heard[1] if heard else None))
        await app.next_update_async()  # Draws the picture before.
        head.show(work.result())
        frames.request()


async def main():
    app = omni.kit.app.get_app()
    try:
        head = os.path.join(FACE, "assets", "claire", "claire_a2f.usda")
        context = omni.usd.get_context()
        opened, error = await context.open_stage_async(head)
        if not opened:
            raise RuntimeError(f"cannot open the head: {error}")
        for _ in range(10):
            await app.next_update_async()
        while context.get_stage_loading_status()[2] > 0 and not stop.is_set():
            await app.next_update_async()
        viewport = get_active_viewport()
        viewport.camera_path = "/World/Camera_60mm"
        viewport.resolution = (SIZE, SIZE)
        lens = UsdGeom.Camera(context.get_stage().GetPrimAtPath("/World/Camera_60mm")).GetFocalLengthAttr()
        lens.Set(lens.Get() * 1.4)  # Closer, so that the face fills the window.
        head = Head(context.get_stage(), MODEL)
        speech = Speech(MODEL)
        with open(LISTENS, "w", encoding="ascii") as handle:
            handle.write(str(os.getpid()))
        say("ready")
        await animate(head, speech, Frames(viewport))
    except Exception as exc:  # noqa: BLE001
        say(f"error {exc}")
        carb.log_error(f"h4ck.face: {exc}")
    finally:
        try:
            with open(LISTENS, encoding="ascii") as handle:
                mine = handle.read() == str(os.getpid())
        except OSError:
            mine = False
        for path in (LISTENS, SOUND, FRAME) if mine else (FRAME,):
            try:
                os.remove(path)
            except OSError:
                pass
        app.post_quit()


calm_numpy()
threading.Thread(target=watch_stdin, daemon=True).start()
asyncio.ensure_future(main())
