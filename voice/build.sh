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
# The driver library is named because an old one in nvidia/current would be found first.
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc-12 -DCMAKE_CXX_COMPILER=g++-12 \
  -DCMAKE_CUDA_HOST_COMPILER=g++-12 -DCMAKE_CUDA_ARCHITECTURES=75 -DGGML_NATIVE=ON \
  -DCUDA_cuda_driver_LIBRARY=/usr/lib/x86_64-linux-gnu/libcuda.so >/dev/null
cmake --build build -j"$(($(nproc) - 4))"
