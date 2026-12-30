#!/usr/bin/env python3
"""Connects the AI CLIs to the Voice window, or disconnects them: voice/connect.py [remove]

Adds three hooks to ~/.claude/settings.json (Claude Code, and Grok, which reads the same file) and to ~/.codex/hooks.json.
Everything else in these files stays. The hooks do nothing outside h4ck shells. While the Voice window is
closed, only the chat-only lock ("Read ...", "Say ...", "Write ...") works.
OpenCode gets a link to opencode-voice.js in ~/.config/opencode/plugins. It works in every OpenCode session.
"""

import json
import os
import sys

HOOK = os.path.join(os.path.dirname(os.path.abspath(__file__)), "build", "h4ck-voice-hook")
EVENTS = {"UserPromptSubmit": "prompt", "PreToolUse": "tool", "Stop": "stop"}


def change(path: str, remove: bool) -> None:
    path = os.path.realpath(os.path.expanduser(path))
    if not os.path.isdir(os.path.dirname(path)):
        return
    data = {}
    if os.path.exists(path):
        with open(path, encoding="utf-8") as handle:
            data = json.load(handle)
    before = json.dumps(data)
    hooks = data.setdefault("hooks", {})
    for event, mode in EVENTS.items():
        groups = [g for g in hooks.get(event, []) if "h4ck-voice-hook" not in json.dumps(g)]
        if not remove:
            groups.append({"hooks": [{"type": "command", "command": f"{HOOK} {mode}", "timeout": 5}]})
        if groups:
            hooks[event] = groups
        else:
            hooks.pop(event, None)
    if not hooks:
        del data["hooks"]
    if json.dumps(data) == before:
        print(f"unchanged  {path}")
        return
    if os.path.exists(path):
        with open(path, "rb") as source, open(path + ".before-voice", "wb") as copy:
            copy.write(source.read())
        os.chmod(path + ".before-voice", 0o600)
    with open(path + ".new", "w", encoding="utf-8") as handle:
        json.dump(data, handle, indent=2, ensure_ascii=False)
        handle.write("\n")
    if os.path.exists(path):
        os.chmod(path + ".new", os.stat(path).st_mode & 0o777)
    os.replace(path + ".new", path)
    print(f"{'removed from' if remove else 'added to'}  {path}")


def link(remove: bool) -> None:
    folder = os.path.expanduser("~/.config/opencode")
    if not os.path.isdir(folder):
        return
    path = os.path.join(folder, "plugins", "h4ck-voice.js")
    plugin = os.path.join(os.path.dirname(os.path.abspath(__file__)), "opencode-voice.js")
    ours = os.path.islink(path) and os.path.basename(os.readlink(path)) == "opencode-voice.js"
    if os.path.lexists(path) and not ours:
        print(f"left alone  {path}: not made by this script")
        return
    if (ours and not remove and os.readlink(path) == plugin) or (remove and not ours):
        print(f"unchanged  {path}")
        return
    if ours:
        os.remove(path)
    if not remove:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        os.symlink(plugin, path)
    print(f"{'removed' if remove else 'added'}  {path}")


if not os.access(HOOK, os.X_OK):
    sys.exit("Run voice/build.sh first.")
for file in ("~/.claude/settings.json", "~/.codex/hooks.json"):
    change(file, "remove" in sys.argv[1:])
link("remove" in sys.argv[1:])
