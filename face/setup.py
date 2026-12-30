"""Fetch NVIDIA's Claire sample head and its Audio2Face-3D model into face/assets and shrink the textures to 2K.

Run it with face/setup.sh.
"""

import concurrent.futures
import glob
import os
import re
import sys
import urllib.parse
import urllib.request

import numpy as np
import OpenEXR

BUCKET = "https://omniverse-content-production.s3-us-west-2.amazonaws.com"
MODEL = "https://huggingface.co/nvidia/Audio2Face-3D-v2.3.1-Claire/resolve/a46eafb067adfdd7cc8f5c7941586b309004561c/"
MODEL_FILES = ("network.onnx", "network_info.json", "model_config.json", "model_data.npz", "implicit_emo_db.npz", "README.md")
BASE = "Assets/Audio2Face/Samples_2023.2/"
ASSETS = os.path.realpath(os.path.join(os.path.dirname(__file__), "assets"))


def listing(prefix):
    xml = urllib.request.urlopen(f"{BUCKET}/?list-type=2&prefix={prefix}&max-keys=1000", timeout=60).read().decode()
    found = re.findall(r"<Key>([^<]+)</Key>.*?<Size>(\d+)</Size>", xml)
    return [(k, int(s)) for k, s in found if "/.thumbs" not in k and not k.endswith("/")]


def shrink(path):
    with OpenEXR.File(path, separate_channels=True) as source:
        if len(source.parts) != 1:
            return
        header = dict(source.header())
        channels = {name: channel.pixels for name, channel in source.channels().items()}
    height, width = next(iter(channels.values())).shape
    step = max(height, width) // 2048
    if step < 2 or height % step or width % step:
        return
    small = {
        name: a.reshape(height // step, step, width // step, step).mean(axis=(1, 3), dtype=np.float32).astype(a.dtype)
        for name, a in channels.items()
    }
    for key in ("dataWindow", "displayWindow", "tiles", "chunkCount"):
        header.pop(key, None)
    header["type"] = OpenEXR.scanlineimage
    header["compression"] = OpenEXR.ZIP_COMPRESSION
    with OpenEXR.File(header, small) as target:
        target.write(path + ".tmp")
    os.replace(path + ".tmp", path)


def fetch(item):
    key, size = item
    path = os.path.realpath(os.path.join(ASSETS, key[len(BASE):]))
    if not path.startswith(ASSETS + os.sep):
        raise ValueError(key)
    # A shrunk file is smaller than listed, so a marker says that it is complete.
    if os.path.exists(path + ".done"):
        return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    urllib.request.urlretrieve(f"{BUCKET}/{urllib.parse.quote(key)}", path)
    if os.path.getsize(path) != size:
        raise IOError(f"incomplete: {key}")
    if path.endswith(".exr"):
        shrink(path)
    open(path + ".done", "w").close()


def fetch_model(name):
    path = os.path.join(ASSETS, "audio2face", name)
    if os.path.exists(path):
        return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    urllib.request.urlretrieve(MODEL + name, path + ".tmp")
    os.replace(path + ".tmp", path)


def main():
    files = listing(BASE + "claire/")
    print(f"{len(files)} files, {sum(s for _, s in files) // 1000000} MB to fetch at most")
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        list(pool.map(fetch, files))
        list(pool.map(fetch_model, MODEL_FILES))
    for marker in glob.glob(ASSETS + "/**/*.tmp", recursive=True):
        os.remove(marker)
    print("done", ASSETS)


if __name__ == "__main__":
    sys.exit(main())
