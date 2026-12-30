# h4ck

h4ck is the fastest harness in the galaxy.

A native Omniverse Kit app for managing **spaces** and **shells**: a human UI, a headless Linux CLI, and an MCP server that share the same harness.

## What it does

- **Spaces** — working directories you keep around
- **Terminal** — one shell pane per session, with a list of open shells
- **Headless API** — the same actions as argv/JSON (`h4ck space …`, `h4ck session …`)
- **MCP** — agents call those same actions over stdio
- **Browser** — your default Linux browser in a window on a private X display, which agents can see and operate
- **Voice** — while the Voice window is open, AI answers are read aloud; setup in `voice/README.md`
- **Face** — a photorealistic 3D head that speaks these answers, moved by NVIDIA Audio2Face-3D; it needs the Voice window, and `face/setup.sh` fetches the head and model

Built on NVIDIA Omniverse Kit (kit-app-template lineage). Kit and Omniverse binaries remain under NVIDIA’s product terms; h4ck’s own sources in this repository are licensed under **LGPL-2.1**.

## Requirements

- Linux (x86_64)
- NVIDIA GPU + drivers suitable for Omniverse Kit
- Network on first build to fetch Kit dependencies via `repo.sh`
- For the Browser window: Xephyr and a browser (tested with Firefox)
- For Voice: a CUDA GPU, and `voice/build.sh` once to fetch the engine and model
- For Face: an RTX GPU with about 2.7 GB of free memory, and `face/setup.sh` once to fetch the head and model
- To build: development files for X11, Xext, Xtst and libpng, and for Voice also PulseAudio and libsystemd

## Quick start

```bash
git clone https://github.com/v0xlcom/h4ck.git
cd h4ck
# Accept NVIDIA Omniverse terms for your machine, then:
./repo.sh build
./tools/launch-h4ck.sh
```

Optional: set `H4CK_ROOT` to this repository root if you launch Kit from an unusual working directory.

## Layout

| Path | Role |
|------|------|
| `source/apps/` | Kit app config |
| `source/extensions/h4ck.*` | Core, terminal, shell, console, browser, voice, face |
| `voice/` | Kokoro voice engine, hooks, and OpenCode plugin |
| `face/` | Renderer of the 3D head and its speech model |
| `api/` | Headless CLI entry |
| `mcp/` | MCP server |
| `tools/` | Launch / reload helpers |
| `ico/` | App icons |

## License

Copyright (C) the h4ck authors.

This project’s original source code is free software under the
[GNU Lesser General Public License v2.1](LICENSE) (LGPL-2.1).

Omniverse Kit, packman packages, and other NVIDIA materials pulled by the
template tooling are subject to NVIDIA’s Software License Agreement and
Omniverse product terms — not LGPL.
