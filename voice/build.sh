#!/bin/bash
# Fetches the voice engine and its model once, then builds it. Only this script uses the internet.
set -euo pipefail
cd "$(dirname "$0")"
if [ ! -d kokoro.cpp ]; then
  git clone -q --recurse-submodules --shallow-submodules https://github.com/simonfxr/kokoro.cpp
  git -C kokoro.cpp -c advice.detachedHead=false checkout -q --recurse-submodules a9e31430838c8bdc3d4beaaab62753681b9f7839
fi
mkdir -p models
get() { # path on Hugging Face, checksum
  local file=models/$(basename "$1")
  [ -f "$file" ] || { curl -fL -o "$file.part" "https://huggingface.co/simonfxr/kokoro.cpp-GGUF/resolve/main/$1" && mv "$file.part" "$file"; }
  echo "$2  $file" | sha256sum -c --quiet
}
get kokoro-82m-f16.gguf 597926de84f5550e1526ce0abde4e496209d464afc9274d8603d14f3c04d1f67
get voices/kokoro-voice-bf_emma.gguf 78d519c9bfd34b5e15475169d0757cc77a8a3053d05dce65d3fcb77bf6743448
# The German voice Victoria (Apache-2.0) exists only as a PyTorch file. It is converted once, with tools that are deleted afterwards.
german=models/kokoro-german-victoria-f16.gguf
if [ ! -f "$german" ] || [ ! -f models/kokoro-voice-victoria.gguf ]; then
  work=$(mktemp -d)
  trap 'rm -rf "$work"' EXIT
  if command -v uv >/dev/null; then
    uv venv -q "$work/venv"
    install() { uv pip install -q --python "$work/venv/bin/python" "$@"; }
  else
    python3 -m venv "$work/venv" # Needs the package python3-venv.
    install() { "$work/venv/bin/pip" install -q "$@"; }
  fi
  install --index-url https://download.pytorch.org/whl/cpu torch
  install 'gguf>=0.17.1,<0.18' numpy huggingface-hub
  hub=https://huggingface.co
  victoria=$hub/kikiri-tts/kikiri-german-victoria/resolve/ce81e200ff9203e1a3b042cd678c48e3ffb85cef
  mkdir "$work/model"
  curl -fL -o "$work/model/model.pth" "$victoria/kikiri_german_victoria_ep10.pth"
  curl -fL -o "$work/model/victoria.pt" "$victoria/voices/victoria.pt"
  curl -fL -o "$work/model/config.json" "$hub/hexgrad/Kokoro-82M/resolve/f3ff3571791e39611d31c381e3a41a3af07b4987/config.json"
  (cd "$work/model" && sha256sum -c --quiet) <<'SUMS'
128d1c4a4184a459f23cb307a6cbbb8e9c076c2526f86e18594c1b320a81e00c  model.pth
18dbcf0afa7b737e450e6ba769ee898a5aae1d90218265ff4c95422f4693da50  victoria.pt
5abb01e2403b072bf03d04fde160443e209d7a0dad49a423be15196b9b43c17f  config.json
SUMS
  "$work/venv/bin/python" kokoro.cpp/models/convert-kokoro-to-gguf.py --input "$work/model" --checkpoint "$work/model/model.pth" --output "$work/model.gguf"
  "$work/venv/bin/python" kokoro.cpp/models/convert-kokoro-voices-to-gguf.py --input "$work/model/victoria.pt" --output "$work/voice.gguf"
  mv "$work/voice.gguf" models/kokoro-voice-victoria.gguf
  mv "$work/model.gguf" "$german"
fi
# The driver library is named because an old one in nvidia/current would be found first.
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc-12 -DCMAKE_CXX_COMPILER=g++-12 \
  -DCMAKE_CUDA_HOST_COMPILER=g++-12 -DCMAKE_CUDA_ARCHITECTURES=75 -DGGML_NATIVE=ON \
  -DCUDA_cuda_driver_LIBRARY=/usr/lib/x86_64-linux-gnu/libcuda.so >/dev/null
cmake --build build -j"$(($(nproc) - 4))"
