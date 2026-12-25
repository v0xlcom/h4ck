#pragma once

// Finds the sentence to speak in an answer: the last line that starts with the note sign. Models sometimes forget the
// line break before it, so in the last line of the answer the sign may stand anywhere.

#include <cstring>
#include <string>

namespace h4ck
{

constexpr const char* kNote = "\xE2\x99\xAA"; // U+266A, a note: the font of the h4ck shells has it, but no emoji.

// Drops Markdown signs and control characters, so that neither is read out.
inline std::string plain(const std::string& line)
{
    std::string out;
    for (size_t i = 0; i < line.size(); ++i)
    {
        const char c = line[i];
        if (c == ']' && i + 1 < line.size() && line[i + 1] == '(')
        {
            const size_t end = line.find(')', i); // [text](address): only the text is read.
            i = end == std::string::npos ? i : end;
        }
        else if (std::strchr("*`#[]<>|", c) == nullptr && (static_cast<unsigned char>(c) >= 32 || c == '\t'))
        {
            out.push_back(c == '_' || c == '\t' ? ' ' : c);
        }
    }
    const size_t first = out.find_first_not_of(' ');
    return first == std::string::npos ? std::string() : out.substr(first, out.find_last_not_of(' ') - first + 1);
}

inline std::string spokenLine(const std::string& answer)
{
    size_t end = answer.find_last_not_of(" \t\r\n") + 1; // 0 when there is no text.
    bool last = true;
    while (end > 0)
    {
        const size_t before = answer.rfind('\n', end - 1);
        const size_t start = before == std::string::npos ? 0 : before + 1;
        const std::string line = answer.substr(start, end - start);
        const size_t sign = line.find(kNote);
        if (sign != std::string::npos && (last || line.find_first_not_of(" \t>*_-") == sign))
        {
            std::string text = plain(line.substr(sign + std::strlen(kNote)));
            // One sentence was asked for. A model that writes more is cut at a sentence end.
            if (text.size() > 400)
            {
                const size_t stop = text.find_last_of(".!?", 400);
                text.resize(stop == std::string::npos ? text.rfind(' ', 400) : stop + 1);
            }
            return text;
        }
        if (before == std::string::npos)
        {
            break;
        }
        end = before;
        last = false;
    }
    return {};
}

} // namespace h4ck
