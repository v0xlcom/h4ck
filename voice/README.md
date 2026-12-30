# Voice

While the **Voice** window of h4ck is open (Window > Voice), one sentence of each AI answer is read aloud. The sentence is in the language of your prompt: German is spoken by Victoria, English by Kokoro's British voice Emma. h4ck chooses the voice by itself. Other languages get an English sentence. Closing the window ends the voice and frees its GPU memory (about 1.1 GB).

Type or dictate **"Read the whole answer"** (or complete, full, last; German: "lies die ganze Antwort vor") to hear all of the last answer in that shell. Code blocks are skipped. **Stop**, a new answer or push-to-talk ends it. The answer must have arrived while the window was open.

The first words of a prompt choose what is spoken of its answer:

- **"Read ..."**, **"Say ..."**, **"Speak ..."** or **"Tell (me) ..."** (German: "Lies", "Sag", "Sprich", "Erzähl", also written "Erzaehl"): the whole answer, without the `♪` line. In OpenCode it is read while the AI still writes it. Example: "Say what CUDA is."
- **"Write ..."** (German: "Schreib"): nothing, the answer is text only and has no `♪` line.
- Anything else: one sentence.

A prompt that begins with read, say or write ("Lies", "Lesen", "Sag", "Schreib" and similar), but not with speak or tell ("Sprich", "Erzähl"), is also **chat only**: the AI changes no files or code. To have a file made, begin differently, such as "Create ...". This also holds while the window is closed. A lock makes sure of it until your next prompt: the AI can still read, search and run simple commands such as `cat`, `ls` and `git log`, but every other tool is refused (`chatonly.h`). It works in h4ck shells, and in OpenCode everywhere. It stops an eager AI, not an attacker.

## Set up

    voice/build.sh       # fetches the engine and model (about 160 MB) and builds them, once. For Victoria it also needs about 1 GB for a moment, to convert her model
    voice/connect.py     # adds the hooks to Claude Code, Grok and Codex; "connect.py remove" takes them out

Codex runs new hooks only after you trust them: type `/hooks` in Codex. Sessions that are already open need a restart.

OpenCode V2 gets a plugin, `opencode-voice.js`. Its background service serves all terminals, so while the Voice window is open, OpenCode sessions outside h4ck are spoken too. Subagents are not.

## How it works

- `h4ck-voice-hook prompt` runs before an answer. It tells the model to end with a line that starts with `♪` and holds at most one sentence.
- The voice follows the text that is read, by common words, umlauts and endings (`germanScore` in `whole.h`). When a text does not tell, such as "Tests okay.", the language of the prompt decides. A whole answer keeps one voice.
- `german.h` turns German text into the sounds Victoria was trained with, and reads numbers, dates and abbreviations as words. `cmake --build voice/build --target language-test` builds its test. Names that sound wrong go into its word list.
- Victoria is a model of her own, not only a voice of Emma's model. Without her files, Emma reads German with an accent. She speaks slower by nature, so she runs at 1.25 times her pace (`kGermanPace` in `main.cpp`).
- `loudness.h` makes every sentence equally loud, -16 LUFS (`kLoudness`). Victoria was about 3 dB quieter than Emma. The few peaks that would clip are turned down smoothly for some milliseconds. A higher level would cost quality.
- `h4ck-voice-hook tool` runs before each tool of the AI and refuses it while the chat-only lock is on. `cmake --build voice/build --target chatonly-test` builds its test.
- `h4ck-voice-hook stop` runs after it and passes that line on to be spoken, and the whole answer to be kept in memory. An answer without the line stays silent.
- "Read the whole answer" is held back by the `prompt` hook, so the AI is not asked. Only OpenCode still sends it to its model.
- `h4ck-voice-hook more` passes on the finished sentences of an answer that is still being written. Only OpenCode tells its plugin about them; the other CLIs have hooks only before and after an answer.
- OpenCode: when a small model leaves the line out or writes only "Done", the plugin asks it once more for the sentence. A short answer is spoken as it is.
- Grok ignores what a hook says before the answer, so it is asked for the line afterwards. This costs one more short reply.
- Both do nothing outside h4ck shells (`H4CK_SESSION`). While the window is closed, only the chat-only rule is passed on.
- `h4ck-voice` holds the model and plays the sound. The window starts it; it ends when its stdin closes, so also when h4ck crashes. A new sentence replaces the one being spoken.
- While the voice speaks, `others.h` pauses every player that can be paused (MPRIS over D-Bus: Firefox, Chrome, most music players). Everything else that is heard is faded to 10 % of its loudness (-20 dB). 1.5 s after the last sentence, both go on. What the user paused, stopped or changed meanwhile is left alone. A player shows only one of its tabs or videos there; others in the same program are faded. If the engine crashes, the next start gives the volume back from `~/.local/share/h4ck/voice-faded` (program names and volumes only), but a paused player stays paused.
- While a dictation program that reports quiet time is listening, the voice waits until the user has been quiet for 1.5 s. That program ignores its microphone while the voice speaks, so nothing of it is written down. Pressing the talk button ends the voice.
- While any other program records from a microphone, such as a call, the voice stops and stays silent.

- While the Face window is open, `h4ck-voice` also hands the sound of each sentence to `h4ck.face`, with its mood (`mood.h`). The sound is a file in memory that is deleted as soon as it is read.

Runs offline: only `build.sh` uses the internet. The text is spoken, shown in the window and not saved. The socket `$XDG_RUNTIME_DIR/h4ck-voice.sock` accepts only your user.

## Measured on an NVIDIA GPU

| Sentence | GPU | CPU, 8 threads |
| --- | --- | --- |
| 3 words | 0.07 s | 0.55 s |
| 9 words | 0.12 s | 1.05 s |
| 19 words | 0.21 s | 1.9 s |
| 28 words | 0.29 s | 2.8 s |

Victoria needs 0.1 to 0.3 s for a sentence. Start until ready: 1.0 s with both voices. The Q8_0 model was not faster, so the F16 one is used. `build/kokoro-bench` repeats this.

## Notes

- espeak-ng 1.52 calls British English `gmw/en`; `en-gb` is refused.
- `espeak-ng/speak_lib.h` holds the few declarations needed, so `libespeak-ng-dev` is not.
- Do not wait for the engine in the window's shutdown: 0.15 s there were enough for a graphics driver timeout (Xid 109) while Kit closed.

Third party: kokoro.cpp and ggml (see `kokoro.cpp/LICENSE`), Kokoro-82M (Apache-2.0), kikiri-german-victoria and the German text rules of misaki by semidark (both Apache-2.0), espeak-ng (GPL-3.0, linked by the separate program `h4ck-voice` only).
