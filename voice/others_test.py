"""Checks others.h with players and streams of its own, on a D-Bus and a silent sound output of its own.

Run: cmake --build voice/build --target others-test && python3 voice/others_test.py
"""

import os
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
if "--inside" not in sys.argv:
    sys.exit(subprocess.call(["dbus-run-session", "--", sys.executable, __file__, "--inside"]))

PLAYER = r'''
import sys, dbus, dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib
DBusGMainLoop(set_as_default=True)
name, obeys = sys.argv[1], sys.argv[2] == "obeys"
P = "org.mpris.MediaPlayer2.Player"
class Player(dbus.service.Object):
    state = sys.argv[3]
    @dbus.service.method(P)
    def Pause(self):
        if obeys: self.state = "Paused"
        print("Pause", flush=True)
    @dbus.service.method(P)
    def Play(self): self.state = "Playing"; print("Play", flush=True)
    @dbus.service.method("org.freedesktop.DBus.Properties", in_signature="ss", out_signature="v")
    def Get(self, i, p): return {"PlaybackStatus": self.state, "CanPause": True}[p]
bus = dbus.SessionBus()
keep = dbus.service.BusName("org.mpris.MediaPlayer2." + name, bus)
Player(bus, "/org/mpris/MediaPlayer2")
print("up", flush=True)
GLib.MainLoop().run()
'''
data = tempfile.mkdtemp()
env = {**os.environ, "XDG_DATA_HOME": data}
sink = subprocess.check_output(["pactl", "load-module", "module-null-sink", "sink_name=h4ckothers"], text=True).strip()
running, bad = [], 0


def check(what, ok):
    global bad
    bad += not ok
    print("ok  " if ok else "FAIL", what, flush=True)


def start(command, **more):
    process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=env, **more)
    running.append(process)
    return process


def player(name, obeys, state):
    process = start([sys.executable, "-c", PLAYER, name, "obeys" if obeys else "ignores", state])
    process.stdout.readline()
    return process


def sound(name, volume=65536):
    return start(["pacat", "--device=h4ckothers", "--client-name=" + name, f"--volume={volume}", "/dev/zero"])


def volumes():
    found = {}
    for block in subprocess.check_output(["pactl", "list", "sink-inputs"], text=True, env={**env, "LC_ALL": "C"}).split("Sink Input #")[1:]:
        name = block.split('application.name = "')[1].split('"')[0] if "application.name" in block else ""
        if name.startswith("h4ck test"):
            found[name] = int(block.split("Volume:")[1].split("/")[0].split()[-1])
    return found


def state(name):
    return subprocess.check_output(["busctl", "--user", "get-property", "org.mpris.MediaPlayer2." + name, "/org/mpris/MediaPlayer2",
                                    "org.mpris.MediaPlayer2.Player", "PlaybackStatus"], text=True).split('"')[1]


def order(process, word, wait):
    process.stdin.write(word + "\n")
    process.stdin.flush()
    time.sleep(wait)


LOW = round(65536 * 0.1 ** (1 / 3))  # The scale of the sound server is cubic.
near = lambda a, b: a is not None and abs(a - b) < 400
try:
    player("good", True, "Playing"), player("stubborn", False, "Playing"), player("resting", True, "Paused")
    sound("h4ck test music"), sound("h4ck test half", 32768)
    gone = sound("h4ck test gone")
    time.sleep(0.8)
    engine = start([HERE + "/build/others-test"])
    time.sleep(0.2)
    order(engine, "quiet", 1.0)
    now = volumes()
    check("a playing player is paused", state("good") == "Paused")
    check("other sound is at 10 %", near(now.get("h4ck test music"), LOW) and near(now.get("h4ck test half"), LOW // 2))
    order(engine, "release", 0.5)
    order(engine, "quiet", 1.2)
    check("it stays so between two sentences", state("good") == "Paused" and near(volumes().get("h4ck test music"), LOW))
    subprocess.call(["pactl", "set-sink-input-volume", next(b.split("\n")[0] for b in subprocess.check_output(["pactl", "list", "sink-inputs"], text=True).split("Sink Input #")[1:] if "h4ck test half" in b), "20000"])
    gone.terminate()
    order(engine, "release", 2.4)
    now = volumes()
    check("the player goes on", state("good") == "Playing")
    check("a player the user had paused stays paused", state("resting") == "Paused")
    check("the volume is back", near(now.get("h4ck test music"), 65536))
    check("a volume the user changed meanwhile is kept", near(now.get("h4ck test half"), 20000))
    again = start(["pacat", "--device=h4ckothers", "--client-name=h4ck test gone", "/dev/zero"])
    time.sleep(0.6)
    check("a program that ended while faded starts loud again", near(volumes().get("h4ck test gone"), 65536))
    order(engine, "quiet", 1.0)
    engine.kill()
    check("after a crash it is still low", near(volumes().get("h4ck test music"), LOW))
    engine = start([HERE + "/build/others-test"])
    time.sleep(0.8)
    check("the next start gives the volume back", near(volumes().get("h4ck test music"), 65536) and not os.listdir(data + "/h4ck"))
    order(engine, "quiet", 1.0)
    began = time.time()
    order(engine, "end", 0)
    engine.wait(5)
    check("closing the voice gives it back at once", near(volumes().get("h4ck test music"), 65536) and time.time() - began < 1)
finally:
    for process in running:
        process.kill()
    subprocess.call(["pactl", "unload-module", sink])
print(bad, "failed")
sys.exit(bad > 0)
