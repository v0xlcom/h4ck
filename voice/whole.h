#pragma once

// "Read the whole answer", "Read ...", "Say ...", "Speak ...", "Tell me ..." and "Write ...": recognizes them, and turns an answer into sentences that can be spoken.

#include "spoken.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <string>
#include <vector>

namespace h4ck
{

// Lower-case words. Everything but letters separates them.
inline std::vector<std::string> wordsOf(const std::string& text)
{
    std::vector<std::string> words(1);
    for (const char c : text)
    {
        const auto u = static_cast<unsigned char>(c);
        if (u >= 0x80 || std::isalpha(u))
        {
            words.back().push_back(static_cast<char>(u < 0x80 ? std::tolower(u) : u));
        }
        else if (!words.back().empty())
        {
            words.emplace_back();
        }
    }
    if (words.back().empty())
    {
        words.pop_back();
    }
    return words;
}

// What the first words of a prompt ask for.
enum class Wish
{
    Summary, // Nothing: one sentence is spoken.
    Aloud, // "Read ...", "Say ...", "Speak ...", "Tell me ...": the answer is read completely.
    Silent // "Write ...": nothing is spoken.
};

struct Beginning
{
    Wish wish = Wish::Summary;
    size_t words = 0; // How many belong to it.
    bool chatOnly = false; // The AI answers in the chat and changes nothing.
};

// Dictation can write "Reid" for "read" and "ließ" for "lies".
inline Beginning beginningOf(const std::vector<std::string>& words)
{
    static const std::set<std::string> before = { "please", "ok", "okay", "now", "and", "so", "bitte", "jetzt" };
    static const std::vector<std::pair<std::vector<std::string>, Wish>> phrases = {
        { { "tell", "me" }, Wish::Aloud }, { { "tell" }, Wish::Aloud }, { { "say" }, Wish::Aloud }, { { "speak" }, Wish::Aloud },
        { { "read" }, Wish::Aloud }, { { "lies" }, Wish::Aloud }, { { "lese" }, Wish::Aloud }, { { "lesen" }, Wish::Aloud }, { { "vorlesen" }, Wish::Aloud },
        { { "sag" }, Wish::Aloud }, { { "sage" }, Wish::Aloud }, { { "sagen" }, Wish::Aloud }, { { "lie\xC3\x9F" }, Wish::Aloud },
        { { "sprich" }, Wish::Aloud }, { { "spreche" }, Wish::Aloud }, { { "erz\xC3\xA4hl" }, Wish::Aloud }, { { "erz\xC3\xA4hle" }, Wish::Aloud },
        { { "erzaehl" }, Wish::Aloud }, { { "erzaehle" }, Wish::Aloud },
        { { "write" }, Wish::Silent }, { { "schreib" }, Wish::Silent }, { { "schreibe" }, Wish::Silent }, { { "schreiben" }, Wish::Silent }
    };
    static const std::set<std::string> read = { "reid", "reed" };
    // Not "tell" and "speak", "erzähl" and "sprich": "Tell me why it fails and fix it" is work.
    static const std::set<std::string> chat = { "read", "reid", "reed", "say", "write", "lies", "lie\xC3\x9F", "lese", "lesen", "sag", "sage", "sagen", "schreib", "schreibe", "schreiben", "vorlesen" };
    size_t at = 0;
    while (at < words.size() && before.count(words[at]) != 0)
    {
        ++at;
    }
    const auto same = [](const std::string& wanted, const std::string& word) { return wanted == word || (wanted == "read" && read.count(word) != 0); };
    for (const auto& [phrase, wish] : phrases)
    {
        if (words.size() >= at + phrase.size() && std::equal(phrase.begin(), phrase.end(), words.begin() + static_cast<std::ptrdiff_t>(at), same))
        {
            return { wish, at + phrase.size(), chat.count(words[at]) != 0 };
        }
    }
    return {};
}

inline Beginning beginningOf(const std::string& prompt)
{
    return beginningOf(wordsOf(prompt.substr(0, 200)));
}

// True only when the prompt is nothing but this request, because the AI then does not get it: every word must be
// known, and it must name reading, the answer, and which part or that it is meant aloud.
inline bool asksToRead(const std::string& prompt)
{
    static const std::set<std::string> read = { "read", "reads", "reading", "say", "speak", "tell", "sag", "sage", "sprich", "spreche", "erz\xC3\xA4hl", "erz\xC3\xA4hle", "erzaehl", "erzaehle", "lies", "lie\xC3\x9F", "lese", "lesen", "vorlesen", "vorliest" };
    static const std::set<std::string> answer = { "answer", "response", "reply", "text", "explanation", "antwort", "erkl\xC3\xA4rung" };
    static const std::set<std::string> which = { "whole", "complete", "completely", "full", "entire", "last", "latest", "previous", "aloud", "loud", "loudly",
                                                 "ganze", "ganzen", "ganz", "komplette", "komplett", "vollst\xC3\xA4ndige", "vollst\xC3\xA4ndig", "gesamte", "letzte",
                                                 "vor", "vorlesen", "laut" };
    static const std::set<std::string> other = { "please", "can", "could", "would", "you", "now", "me", "out", "to", "the", "your", "this", "that", "of", "it",
                                                 "again", "no", "just", "i", "have", "meant", "mean", "said", "want", "should", "like", "hear", "then", "so", "ok", "okay", "and", "all", "with", "voice", "bitte", "kannst", "du", "mir", "die", "deine", "diese", "jetzt",
                                                 "noch", "einmal", "nochmal", "mal", "und", "nein", "ich", "meinte", "meine", "den", "ganzen", "sollst", "doch", "nun" };
    if (prompt.size() > 200)
    {
        return false;
    }
    const auto words = wordsOf(prompt);
    const Beginning beginning = beginningOf(words);
    static const std::set<std::string> rest = { "it", "this", "that", "out", "aloud", "allowed", "loud", "mir", "es", "das", "vor", "laut", "mal", "bitte" };
    if (beginning.wish == Wish::Aloud && std::all_of(words.begin() + static_cast<std::ptrdiff_t>(beginning.words), words.end(),
                                                     [](const std::string& word) { return rest.count(word) != 0; }))
    {
        return true; // Only "read" or "read it", with nothing to answer: the last answer is meant.
    }
    int found = 0;
    for (const std::string& word : words)
    {
        const int kind = (read.count(word) != 0 ? 1 : 0) | (answer.count(word) != 0 ? 2 : 0) | (which.count(word) != 0 ? 4 : 0);
        if (kind == 0 && other.count(word) == 0)
        {
            return false;
        }
        found |= kind;
    }
    // Digits and signs would be part of another request, such as "read the last answer in log.txt".
    return found == 7 && prompt.find_first_of("0123456789\\@#$<>{}=") == std::string::npos;
}

// Above 0 for German, below 0 for English, 0 when a text does not tell, such as "OK."
inline int germanScore(const std::string& text)
{
    // Words of both languages, such as "in", "was" and "will", are in neither list.
    static const std::set<std::string> german = {
        "der", "die", "das", "und", "ist", "nicht", "ein", "eine", "einen", "einer", "zu", "den", "mit", "f\xC3\xBCr", "auf", "im", "sich", "von", "dem", "es",
        "ich", "du", "sie", "wir", "ihr", "wird", "sind", "auch", "wenn", "aber", "oder", "wie", "kann", "nur", "noch", "hat", "habe", "haben", "jetzt", "bei",
        "aus", "nach", "zum", "zur", "mir", "dir", "mich", "dich", "mein", "meine", "dein", "deine", "alle", "alles", "kein", "keine", "wurde", "wurden",
        "werden", "bitte", "fertig", "fehler", "datei", "dateien", "hier", "dann", "mehr", "sehr", "ja", "nein", "doch", "mal", "warum", "wo", "welche", "soll",
        "kannst", "hallo", "guten", "danke", "weiter", "sprich", "spreche", "sag", "sage", "lies", "lese", "schreib", "schreibe", "mach", "mache", "zeig", "zeige", "neu", "neue"
    };
    static const std::set<std::string> english = {
        "the", "and", "is", "not", "a", "to", "of", "with", "for", "on", "it", "i", "you", "we", "they", "are", "that", "this", "be", "can", "or", "but", "if",
        "as", "has", "have", "now", "at", "from", "by", "your", "my", "me", "all", "no", "yes", "please", "what", "why", "how", "where", "which", "when",
        "should", "would", "could", "do", "does", "did", "were", "been", "there", "here", "then", "more", "new", "file", "files", "error", "errors", "done",
        "ready", "hello", "thanks", "say", "read", "write", "tell", "make", "show", "add", "fix", "passed", "failed", "works", "let", "us", "go", "continue"
    };
    int score = 0;
    for (const std::string& word : wordsOf(text))
    {
        bool sign = false; // Umlauts, large ones too, and \xC3\x9F.
        for (const char* letter : { "\xC3\xA4", "\xC3\xB6", "\xC3\xBC", "\xC3\x9F", "\xC3\x84", "\xC3\x96", "\xC3\x9C" })
        {
            sign = sign || word.find(letter) != std::string::npos;
        }
        for (const std::string end : { "ung", "ungen", "keit", "heit", "lich", "reich", "iert" })
        {
            sign = sign || (word.size() > end.size() + 3 && word.compare(word.size() - end.size(), end.size(), end) == 0);
        }
        score += static_cast<int>(german.count(word)) - static_cast<int>(english.count(word)) + (sign ? 1 : 0);
    }
    return score;
}

inline bool isGerman(const std::string& text)
{
    return germanScore(text) > 0;
}

// Drops signs that are not read: emoji, arrows, boxes. Letters with accents, dashes and quotes stay.
inline std::string withoutSymbols(const std::string& text)
{
    std::string out;
    for (size_t i = 0; i < text.size();)
    {
        const auto u = static_cast<unsigned char>(text[i]);
        const size_t length = u >= 0xF0 ? 4 : u >= 0xE0 ? 3 : u >= 0xC0 ? 2 : 1;
        const auto next = i + 1 < text.size() ? static_cast<unsigned char>(text[i + 1]) : 0;
        // U+2190 to U+2BFF, and what joins emoji.
        const bool symbol = length == 4 || (u == 0xE2 && next >= 0x86 && next <= 0xAF) || (u == 0xEF && next == 0xB8);
        out += symbol ? std::string(" ") : text.substr(i, length);
        i += length;
    }
    return out;
}

// The answer in pieces of at most a few sentences, short enough for the model and quick to start.
inline std::vector<std::string> wholeAnswer(const std::string& answer)
{
    constexpr size_t kLongest = 300;
    std::vector<std::string> pieces;
    const bool german = isGerman(answer);
    const auto add = [&](std::string text) {
        while (!text.empty())
        {
            size_t cut = text.size();
            if (cut > kLongest)
            {
                cut = std::string::npos;
                for (const char* end : { ". ", "! ", "? ", "; ", ", ", " " })
                {
                    const size_t at = text.rfind(end, kLongest);
                    if (at != std::string::npos && at > 40)
                    {
                        cut = at + 1;
                        break;
                    }
                }
                if (cut == std::string::npos)
                {
                    cut = kLongest;
                    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
                    {
                        --cut;
                    }
                }
            }
            const std::string piece = plain(text.substr(0, cut));
            if (!wordsOf(piece).empty() || piece.find_first_of("0123456789") != std::string::npos)
            {
                pieces.push_back(piece);
            }
            text.erase(0, cut);
        }
    };
    bool code = false;
    size_t at = 0;
    while (at < answer.size())
    {
        size_t end = answer.find('\n', at);
        end = end == std::string::npos ? answer.size() : end;
        std::string line = answer.substr(at, end - at);
        at = end + 1;
        const size_t first = line.find_first_not_of(" \t>");
        line = first == std::string::npos ? std::string() : line.substr(first);
        if (line.rfind("```", 0) == 0 || line.rfind("~~~", 0) == 0)
        {
            code = !code;
            if (code)
            {
                add(german ? "Der Code steht auf dem Bildschirm." : "The code is on the screen.");
            }
            continue;
        }
        if (code)
        {
            continue;
        }
        // The summary was spoken already. It can also follow the last sentence without a line break.
        line = line.substr(0, line.find(kNote));
        const bool row = !line.empty() && line[0] == '|';
        if (row)
        {
            if (line.find_first_not_of("|-: \t") == std::string::npos)
            {
                continue;
            }
            for (size_t i = 0; i < line.size(); ++i)
            {
                line[i] = line[i] == '|' ? ',' : line[i];
            }
            line = line.substr(1, line.find_last_not_of(", \t"));
        }
        if (line.size() > 2 && std::strchr("-*+", line[0]) != nullptr && line[1] == ' ')
        {
            line.erase(0, 2);
        }
        line = plain(withoutSymbols(line));
        if (!line.empty() && std::strchr(".!?:;,", line.back()) == nullptr)
        {
            line += '.'; // Headings and list items need a pause.
        }
        add(line);
    }
    return pieces;
}

} // namespace h4ck
