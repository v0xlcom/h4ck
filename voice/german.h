#pragma once

// Pronunciation of German for the Kokoro voice Victoria. The engine's own way from text to sounds loses punctuation and
// writes some sounds differently from what this voice learned, so this follows the text rules she was trained with:
// misaki by semidark (github.com/semidark/misaki, misaki/de.py and espeak.py, Apache-2.0). The word list is from there.

#include "espeak-ng/speak_lib.h"

#include <cctype>
#include <cstring>
#include <map>
#include <regex>
#include <string>
#include <utility>
#include <vector>

namespace h4ck
{

inline void replaceAll(std::string& text, const std::string& from, const std::string& to)
{
    for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size())
    {
        text.replace(at, from.size(), to);
    }
}

// 0 to 999999. Within a number 1 is "ein". The gap after "tausend" makes long numbers clearer.
inline std::string germanNumber(int n, bool alone = true)
{
    static const char* const ones[] = { "null", "ein", "zwei", "drei", "vier", "fünf", "sechs", "sieben", "acht", "neun", "zehn",
                                        "elf", "zwölf", "dreizehn", "vierzehn", "fünfzehn", "sechzehn", "siebzehn", "achtzehn", "neunzehn" };
    static const char* const tens[] = { "", "", "zwanzig", "dreißig", "vierzig", "fünfzig", "sechzig", "siebzig", "achtzig", "neunzig" };
    if (n == 1 && alone)
    {
        return "eins";
    }
    if (n < 20)
    {
        return ones[n];
    }
    if (n < 100)
    {
        return (n % 10 != 0 ? std::string(ones[n % 10]) + "und" : std::string()) + tens[n / 10];
    }
    const int unit = n < 1000 ? 100 : 1000;
    return germanNumber(n / unit, false) + (unit == 100 ? "hundert" : n % unit != 0 ? "tausend " : "tausend") + (n % unit != 0 ? germanNumber(n % unit) : "");
}

// Replaces every match with what change returns for it.
template <typename Change>
std::string rewrite(const std::string& text, const std::regex& pattern, Change change)
{
    std::string out;
    size_t at = 0;
    for (std::sregex_iterator match(text.begin(), text.end(), pattern), end; match != end; ++match)
    {
        out += text.substr(at, static_cast<size_t>(match->position()) - at) + change(*match);
        at = static_cast<size_t>(match->position() + match->length());
    }
    return out + text.substr(at);
}

// Numbers, dates and abbreviations as words.
inline std::string germanWords(std::string text)
{
    static const std::vector<std::pair<std::regex, std::string>> shorts = [] {
        std::vector<std::pair<std::regex, std::string>> list;
        for (const auto& [from, to] : std::vector<std::pair<const char*, const char*>>{
                 { "z\\. ?B\\.", "zum Beispiel" }, { "d\\. ?h\\.", "das heißt" }, { "u\\. ?a\\.", "unter anderem" }, { "bzw\\.", "beziehungsweise" },
                 { "usw\\.", "und so weiter" }, { "etc\\.", "et cetera" }, { "ca\\.", "circa" }, { "ggf\\.", "gegebenenfalls" }, { "inkl\\.", "inklusive" },
                 { "vgl\\.", "vergleiche" }, { "Nr\\.", "Nummer" }, { "Dr\\.", "Doktor" } })
        {
            list.emplace_back(std::regex(std::string("\\b") + from, std::regex::icase), to);
        }
        return list;
    }();
    for (const auto& [from, to] : shorts)
    {
        text = std::regex_replace(text, from, to);
    }
    for (const auto& [from, to] : std::vector<std::pair<const char*, const char*>>{
             { "€", " Euro" }, { "%", " Prozent" }, { "&", " und " }, { "–", "—" }, { " - ", " — " }, { "…", "." } })
    {
        replaceAll(text, from, to);
    }
    static const std::regex time("\\b([01]?\\d|2[0-3]):([0-5]\\d)\\b( Uhr)?");
    text = rewrite(text, time, [](const std::smatch& m) {
        const int minutes = std::stoi(m[2]);
        return germanNumber(std::stoi(m[1]), false) + " Uhr" + (minutes != 0 ? " " + germanNumber(minutes) : "");
    });
    static const std::regex day("(\\b(?:am|vom|zum|dem|den|bis|seit|ab) )?\\b([1-9]|[12]\\d|3[01])\\. ?(?=Jan|Feb|M\u00e4rz|Apr|Mai|Jun|Jul|Aug|Sep|Okt|Nov|Dez)", std::regex::icase);
    text = rewrite(text, day, [](const std::smatch& m) {
        const int n = std::stoi(m[2]);
        const std::string stem = n == 1 ? "erste" : n == 3 ? "dritte" : n == 7 ? "siebte" : n == 8 ? "achte" : germanNumber(n) + (n < 20 ? "te" : "ste");
        return m[1].str() + stem + (m[1].length() != 0 ? "n " : " ");
    });
    static const std::regex grouped("\\b\\d{1,3}(?:\\.\\d{3})+(?![\\d.])");
    text = rewrite(text, grouped, [](const std::smatch& m) {
        std::string digits = m.str();
        replaceAll(digits, ".", "");
        return digits;
    });
    static const std::regex year("\\b(1[89])(\\d\\d)\\b(?![.,]\\d)");
    text = rewrite(text, year, [](const std::smatch& m) {
        const int rest = std::stoi(m[2]);
        return germanNumber(std::stoi(m[1])) + "hundert" + (rest != 0 ? germanNumber(rest) : "");
    });
    static const std::regex fraction("(\\d),(\\d+)");
    text = rewrite(text, fraction, [](const std::smatch& m) {
        std::string out = m[1].str() + " Komma";
        for (const char digit : m[2].str())
        {
            out += " " + germanNumber(digit - '0');
        }
        return out;
    });
    // As in config.ini and 1.5.
    static const std::regex dot("([A-Za-z0-9])\\.(?=[A-Za-z0-9])");
    text = std::regex_replace(text, dot, "$1 Punkt ");
    static const std::regex number("\\b(0|[1-9]\\d{0,5})\\b");
    text = rewrite(text, number, [](const std::smatch& m) { return germanNumber(std::stoi(m[1])); });
    // Both parts of "GitHub-Seite" are words of their own.
    static const std::regex hyphen("([^ ])-(?=[^ ])");
    return std::regex_replace(text, hyphen, "$1 ");
}

// Words that espeak-ng reads wrong in German text.
inline const std::map<std::string, std::string>& germanNames()
{
    static const std::map<std::string, std::string> names = {
        { "accelerate", "ɐksˈɛlɚɹˌAt" }, { "amd", "ˌAˌɛmdˈiː" }, { "apache", "ɐpˈæʧi" }, { "api", "eɪpiːˈaɪ" }, { "bert", "bˈɜːt" },
        { "checkpoint", "tʃˈɛkpɔɪnt" }, { "claude", "klˈoːt" }, { "cli", "tseːɛlˈaɪ" }, { "coqui", "kˈoːki" }, { "cuda", "kˈuːda" },
        { "debian", "dˈɛbiən" }, { "deepseek", "dˈiːpsiːk" }, { "dropout", "dɹˈɑːpWt" }, { "espeakng", "ˈiːspiːk ɛndʒiː" },
        { "fallback", "fˈɔːlbæk" }, { "fastpitch", "fˈaːstpɪtʃ" }, { "finetuning", "fˈIn tˈuːnɪŋ" }, { "gan", "ɡˈæn" }, { "geforce", "dʒiːfˈɔɐs" },
        { "gemini", "dʒˈɛmɪnaɪ" }, { "github", "ɡˈɪthab" }, { "githubactions", "ɡˈɪt hˈʌb ˈɛkʃəns" }, { "gpu", "dʒiːpiːjˈuː" },
        { "hifigan", "haɪfˈaɪɡæn" }, { "https", "ˌAʧtˌiːtˈiːpˌiːˈɛs" }, { "huggingface", "hˈaɡɪŋfeɪs" }, { "intellij", "ˈɪntɛlaɪdʒ" },
        { "ipad", "ˈI pˈæd" }, { "json", "dʒˈeɪsən" }, { "kde", "kˌAdˌiːˈiː" }, { "kikiri", "kɪkˈiːʁi" }, { "kokoro", "kˈoːkoːʁoː" },
        { "llama", "lˈaːma" }, { "macos", "mˈɛk oː ˈɛs" }, { "mistral", "mˈɪstʁal" }, { "mixtral", "mˈɪkstʁal" }, { "neovim", "nˈiːovɪm" },
        { "nvidia", "ɛnˈviːdiːa" }, { "ollama", "olˈaːma" }, { "opencode", "ˈoːpən koːt" }, { "phonemizer", "foːnəmˈaɪzɐ" },
        { "pipeline", "pˈaɪplaɪn" }, { "piper", "pˈaɪpɐ" }, { "protocol", "pʁotokˈɔl" }, { "pycharm", "pˈaɪtʃaːɐm" }, { "pytorch", "pˈaɪtɔːɹtʃ" },
        { "qwen", "kwˈɛn" }, { "radeon", "ɹˈeɪdɪɔn" }, { "rag", "ɹˈæɡ" }, { "repository", "ɹᵻpˈɑːzɪtˌɔːɹi" }, { "review", "ɹᵻvjˈuː" },
        { "rnn", "ˌɑːɹɹˌɛnˈɛn" }, { "runtime", "ˈɹantaɪm" }, { "ryzen", "ɹˈaɪzən" }, { "styletts", "stˈaɪl tiːtiːˈɛs" },
        { "styletts2", "stˈaɪl tiːtiːˈɛs tsvai" }, { "surface", "sˈɜːfɪs" }, { "tacotron", "tˈækotʁɔn" }, { "tacotron2", "tˈækotʁɔn tuː" },
        { "tcp", "tˌiːsˌiːpˈiː" }, { "thread", "θɹˈɛd" }, { "tpu", "tˌiːpˌiːjˈuː" }, { "transformers", "tɹænsfˈɔːɹmɚz" }, { "triton", "tʁˈaɪtɔn" },
        { "typescript", "tˈaɪpskʁɪpt" }, { "ubuntu", "uːbˈuːntuː" }, { "ui", "juːˈaɪ" }, { "unsloth", "ˈʌnslɔːθ" }, { "vits", "vˈɪts" },
        { "vscode", "viːˈɛs koːt" }, { "wavlm", "wˈɛɪv ɛlˈɛm" }, { "wsl", "dˌʌbəljˌuːˌɛsˈɛl" }
    };
    return names;
}

// espeak-ng must be set to German.
inline std::string germanSoundsOf(const std::string& words)
{
    constexpr int kTie = ('^' << 8) | 0x80 | espeakPHONEMES_IPA; // Joins the two signs of one sound, as in a^ɪ.
    std::string out;
    const void* at = words.c_str();
    while (at != nullptr)
    {
        const char* part = espeak_TextToPhonemes(&at, espeakCHARS_UTF8, kTie);
        if (part != nullptr && *part != '\0')
        {
            out += (out.empty() ? "" : " ") + std::string(part);
        }
    }
    static const std::regex language("\\([a-z^-]+\\)"); // Around a word read as English: (e^n)...(d^e)
    out = std::regex_replace(out, language, "");
    for (const auto& [from, to] : std::vector<std::pair<const char*, const char*>>{
             { "a^ɪ", "I" }, { "a^ʊ", "W" }, { "d^z", "ʣ" }, { "d^ʒ", "ʤ" }, { "e^ɪ", "A" }, { "o^ʊ", "O" }, { "ə^ʊ", "Q" }, { "s^s", "S" },
             { "t^s", "ʦ" }, { "t^ʃ", "ʧ" }, { "ɔ^ɪ", "Y" }, { "^", "" }, { "-", "" }, { "_", "" },
             { "ʏ", "y" } }) // The voice does not know the short ü.
    {
        replaceAll(out, from, to);
    }
    const size_t first = out.find_first_not_of(' ');
    return first == std::string::npos ? std::string() : out.substr(first, out.find_last_not_of(' ') - first + 1);
}

inline std::string germanSounds(const std::string& text)
{
    const std::string words = germanWords(text);
    std::string out;
    std::string waiting; // For espeak-ng, which needs whole phrases for the stress.
    bool open = false; // After an opening bracket no space follows.
    const auto add = [&](const std::string& sounds) {
        if (!sounds.empty())
        {
            out += (out.empty() || open ? "" : " ") + sounds;
            open = false;
        }
    };
    const auto flush = [&] {
        if (waiting.find_first_not_of(' ') != std::string::npos)
        {
            add(germanSoundsOf(waiting));
        }
        waiting.clear();
    };
    for (size_t i = 0; i < words.size();)
    {
        const auto u = static_cast<unsigned char>(words[i]);
        if (std::isalnum(u) != 0 || (u >= 0xC3 && u <= 0xC5)) // Latin letters with accents too.
        {
            size_t end = i;
            std::string key;
            while (end < words.size())
            {
                const auto next = static_cast<unsigned char>(words[end]);
                const bool accent = next >= 0xC3 && next <= 0xC5;
                if (std::isalnum(next) == 0 && !accent)
                {
                    break;
                }
                key += static_cast<char>(std::tolower(next));
                end += accent ? 2 : 1;
            }
            const auto name = germanNames().find(key);
            if (name != germanNames().end())
            {
                flush();
                add(name->second);
            }
            else
            {
                waiting += words.substr(i, end - i);
            }
            i = end;
            continue;
        }
        if (words.compare(i, 3, "—") == 0)
        {
            flush();
            add("—");
            i += 3;
            continue;
        }
        if (std::strchr(".,!?;:)", words[i]) != nullptr)
        {
            flush();
            out += out.empty() ? "" : std::string(1, words[i]);
        }
        else if (words[i] == '(')
        {
            flush();
            add("(");
            open = true;
        }
        else if (u == 0xE2 && i + 2 < words.size())
        {
            // Curly quotes are not read. A curly apostrophe belongs to its word.
            waiting += words.compare(i, 3, "’") == 0 ? "'" : "";
            i += 3;
            continue;
        }
        else if (words[i] != '"')
        {
            waiting += words[i];
        }
        ++i;
    }
    flush();
    return out;
}

} // namespace h4ck
