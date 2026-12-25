// Time from text to sound for sentences of the kind h4ck.voice speaks. Usage: kokoro-bench cpu|cuda model voice [out.wav]
#include "kokoro.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
using Clock = std::chrono::steady_clock;
static double ms(Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); }
int main(int argc, char** argv)
{
    if (argc < 4) return 2;
    kokoro_context_params params = kokoro_context_default_params();
    params.backend = std::strcmp(argv[1], "cuda") == 0 ? KOKORO_BACKEND_CUDA : KOKORO_BACKEND_CPU;
    params.n_threads = 8;
    params.verbosity = 0;
    std::strcpy(params.espeak_lang, "gmw/en"); // British English. espeak-ng 1.52 has no voice named en-gb.
    auto start = Clock::now();
    kokoro_context* ctx = kokoro_init_from_file(argv[2], params);
    if (ctx == nullptr || kokoro_load_voice_pack(ctx, argv[3]) != KOKORO_STATUS_OK) { std::printf("%s\n", kokoro_last_error()); return 1; }
    std::printf("%s load %.0f ms\n", kokoro_backend_name(ctx), ms(start));
    const char* lines[] = { "All tests passed.",
        "The server is ready, please restart the app once.",
        "I fixed the crash in the settings window, and the new version is waiting for you to restart it.",
        "Three of the forty tests still fail because the browser window opens too late, so I would like to add a short wait, is that all right with you?" };
    std::vector<float> all;
    for (int round = 0; round < 4; ++round)
        for (const char* line : lines)
        {
            start = Clock::now();
            kokoro_audio audio{};
            if (kokoro_synthesize_audio(ctx, line, &audio) != KOKORO_STATUS_OK) { std::printf("%s\n", kokoro_last_error()); return 1; }
            const double took = ms(start), length = audio.n_samples / 24.0;
            std::printf("round %d  %5.0f ms for %5.0f ms of sound, %4.0fx\n", round, took, length, length / took);
            if (round == 3) { all.insert(all.end(), audio.samples, audio.samples + audio.n_samples); all.insert(all.end(), 9600, 0.f); }
            kokoro_audio_free(&audio);
        }
    if (argc > 4)
    {
        FILE* f = std::fopen(argv[4], "wb");
        const unsigned bytes = unsigned(all.size() * 4), head[] = { 0x46464952, 36 + bytes, 0x45564157, 0x20746d66, 16, 0x00010003, 24000, 96000, 0x00200004, 0x61746164, bytes };
        std::fwrite(head, 4, 11, f); std::fwrite(all.data(), 4, all.size(), f); std::fclose(f);
    }
    std::fflush(nullptr);
    _Exit(0);
}
