#!/bin/bash
# Once: the Claire head and the Audio2Face-3D model for h4ck.face. Downloads about 4.7 GB and keeps about 0.8 GB.
# Run it again after an update: it fetches only what is missing.
set -euo pipefail
cd "$(dirname "$0")"
python="$(cd .. && pwd)/_build/linux-x86_64/release/kit/python/python"
[ -x "$python" ] || { echo "build h4ck first"; exit 1; }
export PYTHONNOUSERSITE=1 PYTHONDONTWRITEBYTECODE=1
[ -d pylib/numpy ] || "$python" -m pip install -q --no-cache-dir --target pylib OpenEXR numpy
[ -d pylib/onnxruntime ] || "$python" -m pip install -q --no-cache-dir --no-deps --target pylib onnxruntime
PYTHONPATH=pylib "$python" setup.py
