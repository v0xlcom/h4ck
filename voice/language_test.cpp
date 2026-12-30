// Checks which language a text is taken for, what the first word of a prompt asks for, and how German is turned into sounds. Needs no GPU and plays nothing.
#include "german.h"
#include "loudness.h"
#include "mood.h"
#include "whole.h"

#include <cstdio>

int main()
{
    int bad = 0;
    const struct { const char* text; int german; } languages[] = {
        { "Alle Tests bestanden.", 1 }, { "Der Server läuft wieder.", 1 }, { "Die Änderungen sind gespeichert.", 1 }, { "Prüfung erfolgreich.", 1 },
        { "Soll ich den Browser neu starten?", 1 }, { "Ich habe den Fehler in main.cpp behoben.", 1 }, { "Mach weiter", 1 }, { "Was war das?", 1 },
        { "Sag mir, was CUDA ist.", 1 }, { "Warum startet h4ck nicht?", 1 }, { "Füge einen Button in das Voice window ein", 1 }, { "Übersetzung abgeschlossen.", 1 },
        { "All tests passed.", -1 }, { "The server runs again.", -1 }, { "I fixed the crash in the settings window.", -1 }, { "Should I restart the browser?", -1 },
        { "Done, the file was saved.", -1 }, { "why did h4ck crash again when i resized its window?", -1 }, { "Say what CUDA is.", -1 }, { "go on", -1 },
        { "OK.", 0 }, { "", 0 }, { "CUDA 12.4", 0 },
    };
    for (const auto& [text, german] : languages)
    {
        const int score = h4ck::germanScore(text);
        if ((score > 0) - (score < 0) != german)
        {
            std::printf("FAIL language %d: %s\n", score, text);
            ++bad;
        }
    }
    const struct { const char* text; int mood; } moods[] = {
        { "Two tests failed.", -1 }, { "Zwei Tests sind fehlgeschlagen.", -1 }, { "Leider ist h4ck abgestürzt.", -1 }, { "The crash is fixed.", 0 },
        { "Keine Fehler gefunden.", 0 }, { "Der Fehler ist behoben.", 0 }, { "All tests passed, no errors.", 0 }, { "Should I restart it?", 0 }, { "", 0 },
    };
    for (const auto& [text, mood] : moods)
    {
        if (h4ck::moodOf(text) != mood)
        {
            std::printf("FAIL mood: %s\n", text);
            ++bad;
        }
    }
    // A quiet tone with short high peaks: it must get as loud as wanted, and no peak may clip.
    for (const float level : { 0.03f, 0.1f, 0.5f })
    {
        std::vector<float> tone(48000);
        for (size_t i = 0; i < tone.size(); ++i)
        {
            tone[i] = level * std::sin(static_cast<float>(i) * 0.11f) * (i % 12000 < 40 ? 4.0f : 1.0f);
        }
        const auto loud = h4ck::equallyLoud(tone.data(), tone.size(), 24000);
        const double heard = h4ck::loudnessOf(loud, 24000);
        const float peak = std::abs(*std::max_element(loud.begin(), loud.end(), [](float a, float b) { return std::abs(a) < std::abs(b); }));
        if (std::abs(heard - h4ck::kLoudness) > 0.5 || peak > h4ck::kCeiling + 0.001)
        {
            std::printf("FAIL loudness %.2f: %.1f LUFS, peak %.3f\n", level, heard, peak);
            ++bad;
        }
    }
    using h4ck::Wish;
    const struct { const char* text; Wish wish; bool chatOnly; bool last; } beginnings[] = {
        { "Sag mir, was CUDA ist.", Wish::Aloud, true, false }, { "Lies die Datei README vor", Wish::Aloud, true, false },
        { "Ließ mir die Notizen vor", Wish::Aloud, true, false }, { "Sprich über die letzten Änderungen", Wish::Aloud, false, false },
        { "Erzähl mir, warum der Test scheitert", Wish::Aloud, false, false }, { "Bitte erzähle, was neu ist", Wish::Aloud, false, false },
        { "Erzaehl mir, was neu ist", Wish::Aloud, false, false }, { "erzaehle mir von CUDA", Wish::Aloud, false, false },
        { "erzaehle mir bitte die ganze Antwort", Wish::Aloud, false, true },
        { "Tell me what CUDA is", Wish::Aloud, false, false }, { "Speak about the last changes", Wish::Aloud, false, false },
        { "Read the notes", Wish::Aloud, true, false }, { "Schreib mir, was neu ist", Wish::Summary, false, false },
        { "Lies mir bitte vor", Wish::Aloud, true, true }, { "Sprich", Wish::Aloud, false, true }, { "Lies die ganze Antwort vor", Wish::Aloud, true, true },
        { "Der Text sagt nichts", Wish::Summary, false, false }, { "Die Sprache ist falsch", Wish::Summary, false, false },
        { "Mach weiter und erzähl mir davon", Wish::Summary, false, false },
    };
    for (const auto& [text, wish, chatOnly, last] : beginnings)
    {
        const h4ck::Beginning beginning = h4ck::beginningOf(std::string(text));
        if (beginning.wish != wish || beginning.chatOnly != chatOnly || h4ck::asksToRead(text) != last)
        {
            std::printf("FAIL beginning: %s\n", text);
            ++bad;
        }
    }
    const struct { const char* text; const char* words; } written[] = {
        { "Seit 1987 z. B. am 3. Oktober um 14:30 Uhr.", "Seit neunzehnhundertsiebenundachtzig zum Beispiel am dritten Oktober um vierzehn Uhr dreißig." },
        { "1.250 € und 3,5 %", "eintausend zweihundertfünfzig  Euro und drei Komma fünf  Prozent" },
        { "Version 1.5 in config.ini, 21 Dateien.", "Version eins Punkt fünf in config Punkt ini, einundzwanzig Dateien." },
        { "Der 1. Mai 2026, 101 GitHub-Seiten", "Der erste Mai zweitausend sechsundzwanzig, einhunderteins GitHub Seiten" },
        { "123456789 und 007", "123456789 und 007" },
    };
    for (const auto& [text, words] : written)
    {
        if (h4ck::germanWords(text) != words)
        {
            std::printf("FAIL words: %s -> %s\n", text, h4ck::germanWords(text).c_str());
            ++bad;
        }
    }
    if (espeak_Initialize(AUDIO_OUTPUT_SYNCHRONOUS, 0, nullptr, espeakINITIALIZE_PHONEME_IPA | espeakINITIALIZE_DONT_EXIT) < 0 || espeak_SetVoiceByName("gmw/de") != EE_OK)
    {
        std::printf("FAIL espeak-ng\n");
        return 1;
    }
    // From misaki/de.py, with y for the short ü.
    const struct { const char* text; const char* sounds; } spoken[] = {
        { "Fünf hübsche Brücken führen über den Fluss.", "fˈynf hˈypʃə bɾˈykən fˈyːrən ˌyːbɜ deːn flˈʊs." },
        { "Ich habe die Datei gespeichert und den Browser neu gestartet.", "ɪç hɑːbə diː datˈI ɡəʃpˈIçɜt ʊnt deːn bɹˈWzə nˈɔø ɡəʃtˈaɾtət." },
        { "Claude hat die API geprüft (CUDA läuft)!", "klˈoːt hat diː eɪpiːˈaɪ ɡəpɾˈyːft (kˈuːda lˈɔøft)!" },
    };
    for (const auto& [text, sounds] : spoken)
    {
        if (h4ck::germanSounds(text) != sounds)
        {
            std::printf("FAIL sounds: %s\n  -> %s\n", text, h4ck::germanSounds(text).c_str());
            ++bad;
        }
    }
    std::printf("%zu texts, %d failed\n", std::size(languages) + std::size(beginnings) + std::size(written) + std::size(spoken), bad);
    return bad != 0;
}
