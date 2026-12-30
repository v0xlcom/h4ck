"""Turns the sentences of h4ck-voice into movements of the face with NVIDIA's Audio2Face-3D, on the processor.

h4ck-voice hands over a sentence in $XDG_RUNTIME_DIR/h4ck-voice.sound. It is deleted here as soon as it is read, and
only ever kept in memory. h4ck-voice.clock tells when it is heard, and is gone when the voice is silent.
"""

import json
import os
import threading
import time
from concurrent.futures import ThreadPoolExecutor

import numpy as np
import onnxruntime

RUNTIME = os.environ.get("XDG_RUNTIME_DIR", "/tmp")
SOUND = os.path.join(RUNTIME, "h4ck-voice.sound")
CLOCK = os.path.join(RUNTIME, "h4ck-voice.clock")
RATE = 16000
WINDOW = 8320  # What the model hears for one picture: half a second around it.
FPS = 30
BATCH = 6
QUIETER = 0.4  # h4ck-voice raises its sound by about 8 dB (voice/loudness.h). The face was tuned without that.

# How much of each emotion of the model goes into a face. The order is that of network_info.json.
FRIENDLY = {"joy": 0.35}
CONCERNED = {"sadness": 0.45, "fear": 0.1}


def resample(samples, rate):
    """To the 16 kHz of the model, without what is too high for it."""
    if rate == RATE:
        return samples
    taps = np.arange(-24, 25)
    cut = min(1.0, RATE / rate) * 0.92
    low = np.sinc(taps * cut) * cut * np.hanning(len(taps) + 2)[1:-1]
    smooth = np.convolve(samples, low.astype(np.float32), "same")
    count = int(len(samples) * RATE / rate)
    return np.interp(np.arange(count) * (rate / RATE), np.arange(len(samples)), smooth).astype(np.float32)


class Sentence:
    def __init__(self, number, samples, emotion):
        self.number = number
        self.emotion = emotion
        self.padded = np.concatenate([np.zeros(WINDOW // 2, np.float32), samples, np.zeros(WINDOW, np.float32)])
        self.count = int(len(samples) / RATE * FPS) + 1
        self.result = np.zeros((self.count, 169), np.float32)
        self.ready = 0
        # Loudness, for the head.
        edges = (np.arange(self.count + 1) * RATE / FPS).astype(int)
        self.loudness = np.array([np.sqrt(np.mean(np.square(samples[a:b]))) if b <= len(samples) else 0.0 for a, b in zip(edges, edges[1:])])


class Speech:
    def __init__(self, folder):
        options = onnxruntime.SessionOptions()
        options.intra_op_num_threads = 4
        options.add_session_config_entry("session.intra_op.allow_spinning", "0")
        self.net = onnxruntime.InferenceSession(os.path.join(folder, "network.onnx"), options, providers=["CPUExecutionProvider"])
        with open(os.path.join(folder, "network_info.json"), encoding="utf-8") as handle:
            self.names = json.load(handle)["params"]["explicit_emotions"]
        with open(os.path.join(folder, "model_config.json"), encoding="utf-8") as handle:
            config = json.load(handle)["config"]
        with np.load(os.path.join(folder, "implicit_emo_db.npz")) as base:
            shots = [n.decode() if isinstance(n, bytes) else str(n) for n in base["emo_spec_names"]]
            row = base["emo_spec_start"][shots.index(config["source_shot"])] + config["source_frame"]
            self.implicit = base["emo_db"][row]
        self.moods = {0: self._emotion(FRIENDLY), -1: self._emotion(CONCERNED)}
        silence = np.zeros((1, WINDOW), np.float32)
        self.rest = {mood: self._run(silence, emotion)[0] for mood, emotion in self.moods.items()}
        self.mood = 0
        self.sentence = None
        self.clock = (0, 0.0)
        self.clock_stamp = None
        self.pool = ThreadPoolExecutor(2)
        threading.Thread(target=self._listen, daemon=True).start()

    def _emotion(self, parts):
        return np.concatenate([self.implicit, np.array([parts.get(name, 0.0) for name in self.names], np.float32)])

    def _run(self, windows, emotion):
        emotions = np.repeat(emotion[None, None], len(windows), axis=0)
        return self.net.run(None, {"input": windows[:, None], "emotion": emotions})[0][:, 0]

    def _listen(self):
        while True:
            try:
                with open(SOUND, "rb") as handle:
                    os.remove(SOUND)
                    number, rate, mood = map(int, handle.readline(64).split())
                    samples = np.frombuffer(handle.read(), np.float32)
            except (OSError, ValueError):
                time.sleep(0.004)
                continue
            self.mood = mood if mood in self.moods else 0
            sentence = Sentence(number, resample(samples, rate) * QUIETER, self.moods[self.mood])
            self.sentence = sentence
            self._compute(sentence)

    def _batch(self, sentence, first):
        starts = [int(i * RATE / FPS) for i in range(first, min(first + BATCH, sentence.count))]
        return self._run(np.stack([sentence.padded[s:s + WINDOW] for s in starts]), sentence.emotion)

    def _compute(self, sentence):
        """The first pictures come first. Two batches at a time are faster than the voice even while the GPU is busy."""
        waiting = []
        first = 0
        while first < sentence.count or waiting:
            while first < sentence.count and len(waiting) < 2:
                waiting.append((first, self.pool.submit(self._batch, sentence, first)))
                first += BATCH
            at, job = waiting.pop(0)
            part = job.result()
            sentence.result[at:at + len(part)] = part
            sentence.ready = at + len(part)
            if self.clock[0] != sentence.number and self._read_clock()[0] != sentence.number:
                return  # Stopped.

    def _read_clock(self):
        try:
            stamp = os.stat(CLOCK).st_mtime_ns
            if stamp != self.clock_stamp:
                with open(CLOCK, encoding="ascii") as handle:
                    number, start = handle.read().split()
                self.clock = (int(number), float(start))
                self.clock_stamp = stamp
        except (OSError, ValueError):
            self.clock = (0, 0.0)
            self.clock_stamp = None
        return self.clock

    def at(self, now):
        """The model's result for what is heard at this time and its loudness, or None while the voice is silent."""
        number, start = self._read_clock()
        sentence = self.sentence
        if sentence is None or number != sentence.number or sentence.ready == 0:
            return None
        frame = (now - start) * FPS
        if frame < -4 or frame > sentence.count - 1:
            return None
        frame = min(max(frame, 0.0), sentence.ready - 1)
        low = int(frame)
        high = min(low + 1, sentence.ready - 1)
        part = frame - low
        return sentence.result[low] * (1 - part) + sentence.result[high] * part, float(sentence.loudness[low])
