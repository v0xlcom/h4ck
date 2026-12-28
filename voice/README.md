# Voice

While the **Voice** window of h4ck is open (Window > Voice), one sentence of each AI answer is read aloud by Kokoro's British voice Emma. The sentence is in English, whatever the language of the answer. Closing the window ends the voice and frees its GPU memory (about 650 MB).

Type or dictate **"Read the whole answer"** (or complete, full, last; German: "lies die ganze Antwort vor") to hear all of the last answer in that shell. Code blocks are skipped. **Stop**, a new answer or push-to-talk ends it. The answer must have arrived while the window was open.

The first words of a prompt choose what is spoken of its answer:

- **"Read ..."**, **"Say ..."**, **"Speak ..."** or **"Tell (me) ..."** (German: "Lies", "Sag"): the whole answer, without the `♪` line. In OpenCode it is read while the AI still writes it. Example: "Say what CUDA is."
- **"Write ..."** (German: "Schreib"): nothing, the answer is text only and has no `♪` line.
- Anything else: one sentence.

A prompt that begins with read, say or write ("Lies", "Lese", "Sag", "Schreib"), but not with speak or tell, is also **chat only**: the AI changes no files or code. To have a file made, begin differently, such as "Create ...". This also holds while the window is closed. It is an instruction, not a lock, and Grok does not receive it.

## Set up

    voice/build.sh       # fetches the engine and model (about 160 MB) and builds them, once
    voice/connect.py     # adds the hooks to Claude Code, Grok and Codex; "connect.py remove" takes them out

Codex runs new hooks only after you trust them: type `/hooks` in Codex. Sessions that are already open need a restart.

OpenCode V2 gets a plugin, `opencode-voice.js`. Its background service serves all terminals, so while the Voice window is open, OpenCode sessions outside h4ck are spoken too. Subagents are not.

## How it works

- `h4ck-voice-hook prompt` runs before an answer. It tells the model to end with a line that starts with `♪` and holds at most one sentence.
- `h4ck-voice-hook stop` runs after it and passes that line on to be spoken, and the whole answer to be kept in memory. An answer without the line stays silent.
- "Read the whole answer" is held back by the `prompt` hook, so the AI is not asked. Only OpenCode still sends it to its model.
- `h4ck-voice-hook more` passes on the finished sentences of an answer that is still being written. Only OpenCode tells its plugin about them; the other CLIs have hooks only before and after an answer.
- OpenCode: when a small model leaves the line out or writes only "Done", the plugin asks it once more for the sentence. A short answer is spoken as it is.
- Grok ignores what a hook says before the answer, so it is asked for the line afterwards. This costs one more short reply.
- Both do nothing outside h4ck shells (`H4CK_SESSION`). While the window is closed, only the chat-only rule is passed on.
- `h4ck-voice` holds the model and plays the sound. The window starts it; it ends when its stdin closes, so also when h4ck crashes. A new sentence replaces the one being spoken.
- While a dictation program that reports quiet time is listening, the voice waits until the user has been quiet for 1.5 s. That program ignores its microphone while the voice speaks, so nothing of it is written down. Pressing the talk button ends the voice.
- While any other program records from a microphone, such as a call, the voice stops and stays silent.

Runs offline: only `build.sh` uses the internet. The text is spoken, shown in the window and not saved. The socket `$XDG_RUNTIME_DIR/h4ck-voice.sock` accepts only your user.

## Measured on an NVIDIA GPU

| Sentence | GPU | CPU, 8 threads |
| --- | --- | --- |
| 3 words | 0.07 s | 0.55 s |
| 9 words | 0.12 s | 1.05 s |
| 19 words | 0.21 s | 1.9 s |
| 28 words | 0.29 s | 2.8 s |

Start until ready: 0.6 s. The Q8_0 model was not faster, so the F16 one is used. `build/kokoro-bench` repeats this.

## Notes

- espeak-ng 1.52 calls British English `gmw/en`; `en-gb` is refused.
- `espeak-ng/speak_lib.h` holds the few declarations needed, so `libespeak-ng-dev` is not.
- Do not wait for the engine in the window's shutdown: 0.15 s there were enough for a graphics driver timeout (Xid 109) while Kit closed.

Third party: kokoro.cpp and ggml (see `kokoro.cpp/LICENSE`), Kokoro-82M (Apache-2.0), espeak-ng (GPL-3.0, linked by the separate program `h4ck-voice` only).
