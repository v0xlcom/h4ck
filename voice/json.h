#pragma once

// Small JSON reader and string escaping, for the hook and the voice engine. The same as in mcp/main.cpp.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

namespace h4ck
{

inline std::string jsonEscape(const std::string& text)
{
    std::string out;
    for (unsigned char c : text)
    {
        if (c == '\\' || c == '"')
        {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        }
        else if (c == '\n')
        {
            out += "\\n";
        }
        else if (c >= 32)
        {
            out.push_back(static_cast<char>(c));
        }
        else
        {
            char code[8];
            std::snprintf(code, sizeof code, "\\u%04x", c);
            out += code;
        }
    }
    return out;
}

// One JSON value. text holds a decoded string, or the literal of a number, true, false or null.
struct Json
{
    char type = 'n';
    std::string text;
    std::map<std::string, Json> members;

    const Json* find(const std::string& key) const
    {
        const auto it = members.find(key);
        return it == members.end() ? nullptr : &it->second;
    }
};

struct Parser
{
    const std::string& in;
    size_t at = 0;
    int depth = 0;

    void space()
    {
        while (at < in.size() && std::strchr(" \t\r\n", in[at]) != nullptr && in[at] != '\0')
        {
            ++at;
        }
    }

    bool take(char c)
    {
        space();
        if (at < in.size() && in[at] == c)
        {
            ++at;
            return true;
        }
        return false;
    }

    unsigned hex4()
    {
        const unsigned value = static_cast<unsigned>(std::strtoul(in.substr(at, 4).c_str(), nullptr, 16));
        at += 4;
        return value;
    }

    static void utf8(std::string& out, unsigned cp)
    {
        if (cp < 0x80)
        {
            out.push_back(static_cast<char>(cp));
            return;
        }
        const int extra = cp < 0x800 ? 1 : cp < 0x10000 ? 2 : 3;
        const unsigned lead = extra == 1 ? 0xC0 : extra == 2 ? 0xE0 : 0xF0;
        out.push_back(static_cast<char>(lead | (cp >> (6 * extra))));
        for (int i = extra - 1; i >= 0; --i)
        {
            out.push_back(static_cast<char>(0x80 | ((cp >> (6 * i)) & 0x3F)));
        }
    }

    bool string(std::string& out)
    {
        if (!take('"'))
        {
            return false;
        }
        while (at < in.size())
        {
            const char c = in[at++];
            if (c == '"')
            {
                return true;
            }
            if (c != '\\' || at >= in.size())
            {
                out.push_back(c);
                continue;
            }
            const char e = in[at++];
            if (e == 'u' && at + 4 <= in.size())
            {
                unsigned cp = hex4();
                if (cp >= 0xD800 && cp < 0xDC00 && at + 6 <= in.size() && in[at] == '\\' && in[at + 1] == 'u')
                {
                    at += 2;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (hex4() - 0xDC00);
                }
                utf8(out, cp);
                continue;
            }
            out.push_back(e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e == 'b' ? '\b' : e == 'f' ? '\f' : e);
        }
        return false;
    }

    bool value(Json& out)
    {
        space();
        if (at >= in.size() || ++depth > 32)
        {
            return false;
        }
        bool good = true;
        if (in[at] == '"')
        {
            out.type = 's';
            good = string(out.text);
        }
        else if (in[at] == '{' || in[at] == '[')
        {
            const bool object = in[at++] == '{';
            const char close = object ? '}' : ']';
            out.type = object ? 'o' : 'a';
            int index = 0;
            while (good && !take(close))
            {
                std::string key = std::to_string(index++);
                if (object)
                {
                    key.clear();
                    good = string(key) && take(':');
                }
                good = good && value(out.members[key]);
                take(',');
            }
        }
        else
        {
            out.type = 'l';
            while (at < in.size() && std::strchr(",}] \t\r\n", in[at]) == nullptr)
            {
                out.text.push_back(in[at++]);
            }
            good = !out.text.empty();
        }
        --depth;
        return good;
    }
};

} // namespace h4ck
