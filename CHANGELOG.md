# Changelog

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/), and this project uses [Semantic Versioning](https://semver.org/) for the h4ck application (`h4ck.app` and its extensions). The Omniverse Kit SDK revision remains documented separately in `VERSION.md`.

## [0.2.0] - 2026-12-21

### Added

- Multi-shell persistence: `shells.json` plus per-shell transcript files under `~/.local/share/h4ck/shells/`, periodic autosave, shutdown save, and restore after launch (with staged delay before replay).
- Harness API and MCP: `session save`, shell metadata hooks, `spawnInRestore` / `primeSession`, and related socket commands.
- `h4ck.browser`: optional Browser window (embedded Xephyr and default browser) with CLI/MCP `browser open` and `browser status`.
- Front shell pane: Shift+drag text selection, right-click copy/paste, Ctrl+Shift+C; GPU compose deferred until `gpuWarmupFrames` (default 120).
- Layout: save default layout on Kit shutdown; re-apply `layout.json` after shell restore when tabs and splits were saved.

### Changed

- Terminal row titles use path/`#n` naming; front row and active dock tab use magenta; model-icon blink suppressed for 700 ms after user input.
- `tools/launch-h4ck.sh` enables `crashreporter/preserveDump` for post-mortem dumps.

### Fixed

- Session transcript capture uses per-cell `vterm_screen_get_cell` for faithful replay.

### Known issues

- Multi-shell restore can still trigger heap corruption or early exit on some machines; see local troubleshooting notes. Large `cat` throughput remains below GNOME Terminal in benchmarks.

## [0.1.0] - 2026-12-17

### Added

- Initial public release under LGPL-2.1: Kit 110.4.2 app with `h4ck.core` PTY harness (`/tmp/h4ck.sock`), `h4ck.shell` CUDA terminal pane, `h4ck.terminal` spaces window, and `h4ck.console` top-bar menus.
- `h4ck` CLI and `h4ck-mcp` stdio server for spaces, sessions, screen, keys, and wait primitives.
- Layout **Save as Default** writing `~/.local/share/h4ck/layout.json`.