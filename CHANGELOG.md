# Changelog

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/), and this project uses [Semantic Versioning](https://semver.org/) for the h4ck application (`h4ck.app` and its extensions). The Omniverse Kit SDK revision remains documented separately in `VERSION.md`.

## [Unreleased]

### Changed

- `browser open` loads the URL in the tab in front. A new tab is opt-in (`new_tab`).
- Layout now uses Kit's `omni.kit.quicklayout`. Quick Layout is saved to `~/.local/share/h4ck/quicklayout.json` only by Layout → Save as Default, and applied once after the shells are restored. Shutdown no longer writes it.
- Kit's Window → Layout submenu (Save Layout..., Load Layout..., Quick Save, Quick Load) is removed from the menus.
- Browser window stays visible on hover over or clicks on the title bar and top bar. It hides only when closed, collapsed or not in front.

### Removed

- The old hand-built `layout.json` save and restore.

### Added

- MCP tools and `h4ck` commands for app status, start, quit and reload; Save as Default; reading, copying and clearing the console; a shell's folder, mouse and start folder.
- The `/h4ck_mcp` skill in `mcp/SKILL.md`.
- Browser screenshot, mouse, type and key press, as `h4ck browser` commands and MCP tools.
- `h4ck browser wait` and `browser_wait`, which return once the page stops changing.
- `browser_screenshot` and `browser_wait` return the page as an MCP image.

### Fixed

- A `browser open` sent right after the one that started the browser was lost. Starting the browser now returns once its window is drawn.
- The `h4ck` command took modifier names such as `ctrl` as no modifier and reported success. It now accepts names and rejects anything else.
- `h4ck-mcp` turned `\n` into the letter `n`, and it, the `h4ck` command and the socket dropped Tab, Esc, Ctrl-C and other control characters.
- Segfault a few seconds into a launch when an earlier crash had left an unsent dump: the app now sets `/crashreporter/skipOldDumpUpload`.
- Kit exiting and segfaulting when the Browser's Xephyr connection dropped, including during shutdown.
- Segfault after closing a shell: a new shell shared the presenter of the last one drawn, and closing either freed it.
- Crash minidumps were uploaded to NVIDIA. The app now sets an empty `/crashreporter/url`, so they stay local.
- Save as Default layouts came back with only Console docked: the layout was applied before the shells existed, default docking ran over it, and Kit's dump leaves h4ck's windows out of their dock nodes.
- A docked Browser came back floating, because its window is still hidden when the layout is applied.
- Segfault when Kit quit within about three seconds of launch: `h4ck.console` held window handles across a wait, and they were freed after `omni.ui` had unloaded.

### Known issues

- The restored layout has been checked on a virtual display only. The saved Quick Layout can record windows as floating when they were floating at save time.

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