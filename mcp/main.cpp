#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <unistd.h>
#include <sys/wait.h>
#include <vector>

namespace
{

std::string readLine(int first)
{
    std::string body;
    if (first != EOF)
    {
        body.push_back(static_cast<char>(first));
    }
    while (body.size() <= 1048576)
    {
        const int c = std::fgetc(stdin);
        if (c == EOF || c == '\n')
        {
            return body;
        }
        if (c != '\r')
        {
            body.push_back(static_cast<char>(c));
        }
    }
    return {};
}

std::string readMessage()
{
    int c = std::fgetc(stdin);
    while (c == '\n' || c == '\r' || c == ' ' || c == '\t')
    {
        c = std::fgetc(stdin);
    }
    if (c == EOF)
    {
        return {};
    }
    // MCP stdio is one JSON object per line. Content-Length is the older LSP framing.
    if (c == '{')
    {
        return readLine(c);
    }
    std::ungetc(c, stdin);
    std::string header;
    char byte = 0;
    while (header.size() < 4 || header.substr(header.size() - 4) != "\r\n\r\n")
    {
        if (std::fread(&byte, 1, 1, stdin) != 1)
        {
            return {};
        }
        header.push_back(byte);
        if (header.size() > 65536)
        {
            return {};
        }
    }
    const std::string key = "Content-Length:";
    const size_t at = header.find(key);
    if (at == std::string::npos)
    {
        return {};
    }
    const int length = std::atoi(header.c_str() + at + key.size());
    std::string body(static_cast<size_t>(length), '\0');
    if (length > 0 && std::fread(body.data(), 1, static_cast<size_t>(length), stdin) != static_cast<size_t>(length))
    {
        return {};
    }
    return body;
}

void writeMessage(const std::string& body)
{
    std::fprintf(stdout, "%s\n", body.c_str());
    std::fflush(stdout);
}

std::string jsonEscape(const std::string& text)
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

std::string exeDir()
{
    char path[4096];
    const ssize_t n = ::readlink("/proc/self/exe", path, sizeof path - 1);
    if (n <= 0)
    {
        return ".";
    }
    path[n] = '\0';
    std::string text(path);
    const size_t slash = text.rfind('/');
    return slash == std::string::npos ? "." : text.substr(0, slash);
}

std::string runApi(const std::vector<std::string>& args)
{
    int pipefd[2];
    if (pipe(pipefd) != 0)
    {
        return "{\"ok\":false,\"error\":\"pipe\"}";
    }
    const pid_t pid = fork();
    if (pid == 0)
    {
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[0]);
        close(pipefd[1]);
        std::vector<char*> argv;
        const std::string bin = exeDir() + "/h4ck";
        argv.push_back(const_cast<char*>(bin.c_str()));
        for (const std::string& arg : args)
        {
            argv.push_back(const_cast<char*>(arg.c_str()));
        }
        argv.push_back(nullptr);
        execv(bin.c_str(), argv.data());
        _exit(127);
    }
    close(pipefd[1]);
    std::string output;
    char buffer[4096];
    ssize_t n = 0;
    while ((n = read(pipefd[0], buffer, sizeof buffer)) > 0)
    {
        output.append(buffer, buffer + n);
    }
    close(pipefd[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    return output;
}

struct Param
{
    const char* name;
    const char* type; // JSON schema type
    bool required;
    const char* fallback; // passed to the h4ck command when the argument is absent
    const char* help;
};

struct Tool
{
    const char* name;
    const char* command; // h4ck arguments ahead of the parameters
    const char* description;
    std::vector<Param> params;
};

const Param kName = { "name", "string", true, "", "Space name" };
const Param kId = { "id", "integer", true, "", "Shell id from session_list" };
const Param kMods = { "mods", "string", false, "0", "Modifiers: a bit sum (shift 1, alt 2, ctrl 4) or names such as ctrl+shift" };
const Param kMillis = { "millis", "integer", false, "3000", "Timeout in milliseconds" };
const Param kTitle = { "title", "string", true, "", "Visible window title from window_list" };

const std::vector<Tool>& tools()
{
    static const std::vector<Tool> list = {
        { "app_status", "app status", "Whether h4ck is running. Most other tools need it running", {} },
        { "app_notes", "", "Know-how about h4ck: voice output, the speaking face, voice input, shells, extensions, and what to check when something fails. Read it before fixing or changing h4ck", {} },
        { "app_start", "app start", "Start the h4ck GUI on the user's desktop, with its log terminal, and wait for it", {} },
        { "app_quit", "app quit", "Quit h4ck. This ends every shell in it", {} },
        { "app_reload", "app reload", "Restart h4ck, as the console's Reload button does. Running programs in shells end; AI CLIs are resumed", {} },
        { "layout_save", "layout save", "Layout > Save as Default: save the window layout that h4ck applies at startup", {} },
        { "console_read", "console read", "The last 32 000 characters of the Kit Console window", {} },
        { "console_copy", "console copy", "The console's Copy button: replaces the user's clipboard with the console log", {} },
        { "console_clear", "console clear", "Clear the Kit Console window", {} },
        { "space_list", "space list", "List spaces", {} },
        { "space_create", "space create", "Create a space", { kName, { "folder", "string", true, "", "Existing folder" } } },
        { "space_rename", "space rename", "Rename a space", { kName, { "newName", "string", true, "", "New name" } } },
        { "space_remove", "space remove", "Remove a space", { kName } },
        { "space_select", "space select", "Select a space", { kName } },
        { "space_status", "space status", "Folder, running shells and selection of a space",
          { { "name", "string", false, "", "Space name; the selected space when absent" } } },
        { "session_list", "session list", "List shells", {} },
        { "session_spawn", "session spawn", "Open a shell",
          { { "space", "string", false, "", "Space name; the selected space when absent" },
            { "folder", "string", false, "", "Start folder; the space folder when absent. The Terminal + button uses the front shell's folder (session_cwd)" } } },
        { "session_close", "session close", "Close a shell", { kId } },
        { "session_write", "session write", "Type text into a shell exactly as given. End a command with a newline. Control characters pass, e.g. \\u0003 is Ctrl-C",
          { kId, { "text", "string", true, "", "Text" } } },
        { "session_paste", "session paste", "Paste text into a shell", { kId, { "text", "string", true, "", "Text" } } },
        { "session_key", "session key", "Press a special key",
          { kId, { "key", "string", true, "", "enter, tab, backspace, escape, up, down, left, right, insert, delete, home, end, pageup, pagedown, f1-f12, or a libvterm key number" }, kMods } },
        { "session_char", "session char", "Press a character key with modifiers",
          { kId, { "code", "string", true, "", "One character, or its code point in decimal" }, kMods } },
        { "session_mouse", "session mouse", "Send the mouse to a program that tracks it. tracked is false when none does",
          { kId, { "button", "integer", true, "", "0 move, 1 left, 2 middle, 3 right, 4 wheel up, 5 wheel down" },
            { "row", "integer", true, "", "Row, from 0" }, { "col", "integer", true, "", "Column, from 0" }, kMods } },
        { "session_resize", "session resize", "Resize a shell",
          { kId, { "rows", "integer", true, "", "Rows" }, { "cols", "integer", true, "", "Columns" } } },
        { "session_screen", "session screen", "Read the screen text", { kId } },
        { "session_cells", "session cells", "Read screen cells with colours",
          { kId, { "row", "integer", false, "-1", "One row; all rows when absent" } } },
        { "session_dirty", "session dirty", "Rows changed and not yet painted; does not clear them", { kId } },
        { "session_scrollback", "session scrollback", "Read scrollback", { kId } },
        { "session_output", "session output", "Read recent terminal replies", { kId } },
        { "session_cwd", "session cwd", "Current folder of a shell", { kId } },
        { "session_wait", "session wait", "Wait until the screen or recent output contains needle",
          { kId, { "needle", "string", true, "", "Text to wait for" }, kMillis } },
        { "session_wait_exit", "session wait-exit", "Wait until a shell exits", { kId, kMillis } },
        { "session_select", "session select", "Select a shell by id", { kId } },
        { "session_selected", "session selected", "Selected shell id", {} },
        { "session_save", "session save", "Save every open shell and its transcript for the next start", {} },
        { "window_list", "window list", "List windows with their visibility", {} },
        { "window_show", "window show", "Show a window, such as Terminal, Browser or Console. Voice reads answers aloud, and Face is a 3D head that speaks them while Voice is open too (about 2.5 GB of GPU memory)", { kTitle } },
        { "window_hide", "window hide", "Hide a window; a hidden shell keeps running. Hiding Voice or Face ends its engine and frees its GPU memory", { kTitle } },
        { "window_focus", "window focus", "Show a window and bring it to the front", { kTitle } },
        { "voice_status", "voice status", "Whether voice output is on. window_show with title Voice turns it on, window_hide turns it off", {} },
        { "voice_say", "voice say", "Speak a short text now, in English or German, up to 2000 characters. Never for your own answers: these are read without any tool, also when the prompt begins with \"read\", \"say\", \"speak\" or \"tell\". Silent while a program records from the microphone",
          { { "text", "string", true, "", "Text, in plain spoken words" } } },
        { "voice_read", "voice read", "Read the whole last answer of another shell aloud. Not for \"read the whole answer\" in your own chat: that is done without any tool",
          { { "session", "string", false, "", "Shell id. Empty: the newest answer of all shells" } } },
        { "voice_stop", "voice stop", "Stop the sentence being spoken", {} },
        { "browser_open", "browser open", "Show the Browser window and open a URL in the tab in front. Returns before the page has loaded: call browser_wait next. Starting the browser takes a few seconds longer, until its window is drawn",
          { { "url", "string", false, "", "URL" }, { "new_tab", "boolean", false, "false", "Open a new tab instead" } } },
        { "browser_status", "browser status", "Browser display, process ids and size", {} },
        { "browser_screenshot", "browser screenshot", "The Browser page as an image, also saved as a PNG whose path is returned. Each call overwrites the last", {} },
        { "browser_wait", "browser wait", "Wait until the Browser page stops changing, then return it as an image. settled is false when it was still changing at the timeout, as with video",
          { { "millis", "integer", false, "15000", "Timeout in milliseconds" }, { "quiet", "integer", false, "1500", "How long the page must hold still, in milliseconds" } } },
        { "browser_mouse", "browser mouse", "Move or click in the Browser page, in screenshot pixels",
          { { "button", "integer", true, "", "0 move, 1 left, 2 middle, 3 right, 4 wheel up, 5 wheel down" },
            { "x", "integer", true, "", "Pixels from the left" }, { "y", "integer", true, "", "Pixels from the top" } } },
        { "browser_type", "browser type", "Type text into the Browser. A newline presses Enter",
          { { "text", "string", true, "", "Text, up to 2000 bytes" } } },
        { "browser_press", "browser press", "Press a key in the Browser, e.g. keyName l with mods ctrl. Zoom (ctrl with - or +) stays in the browser profile; ctrl with 0 resets it",
          { { "keyName", "string", true, "", "enter, tab, backspace, escape, up, down, left, right, delete, home, end, pageup, pagedown, f1-f12, or one character" }, kMods } },
    };
    return list;
}

std::string toolList()
{
    std::string out = "[";
    for (const Tool& tool : tools())
    {
        if (out.size() > 1)
        {
            out += ',';
        }
        out += std::string("{\"name\":\"") + tool.name + "\",\"description\":\"" + jsonEscape(tool.description) +
               "\",\"inputSchema\":{\"type\":\"object\",\"properties\":{";
        std::string required;
        for (const Param& param : tool.params)
        {
            if (out.back() != '{')
            {
                out += ',';
            }
            out += std::string("\"") + param.name + "\":{\"type\":\"" + param.type + "\",\"description\":\"" +
                   jsonEscape(param.help) + "\"}";
            if (param.required)
            {
                required += std::string(required.empty() ? "" : ",") + "\"" + param.name + "\"";
            }
        }
        out += "},\"required\":[" + required + "]}}";
    }
    return out + "]";
}

bool isNumber(const std::string& text)
{
    char* end = nullptr;
    std::strtol(text.c_str(), &end, 10);
    return !text.empty() && *end == '\0';
}

// Turn key, modifier and character names into the numbers the h4ck command takes.
bool convert(const std::string& name, std::string& value)
{
    if (name == "mods" && !isNumber(value))
    {
        int bits = 0;
        std::istringstream parts(value);
        std::string part;
        while (std::getline(parts, part, '+'))
        {
            const int bit = part == "shift" ? 1 : part == "alt" ? 2 : part == "ctrl" ? 4 : 0;
            if (bit == 0)
            {
                return false;
            }
            bits |= bit;
        }
        value = std::to_string(bits);
    }
    if (name == "key" && !isNumber(value))
    {
        // VTermKey values from libvterm's vterm_keycodes.h.
        static const char* const names[] = { "enter", "tab", "backspace", "escape", "up", "down", "left", "right",
                                             "insert", "delete", "home", "end", "pageup", "pagedown" };
        for (size_t i = 0; i < sizeof names / sizeof *names; ++i)
        {
            if (value == names[i])
            {
                value = std::to_string(i + 1);
                return true;
            }
        }
        if (value.size() > 1 && value[0] == 'f' && isNumber(value.substr(1)))
        {
            value = std::to_string(256 + std::atoi(value.c_str() + 1));
            return true;
        }
        return false;
    }
    if (name == "code" && !(value.size() > 1 && isNumber(value)))
    {
        if (value.empty())
        {
            return false;
        }
        const unsigned char lead = static_cast<unsigned char>(value[0]);
        const int extra = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
        unsigned cp = extra == 0 ? lead : lead & (0x3F >> extra);
        for (int i = 1; i <= extra && i < static_cast<int>(value.size()); ++i)
        {
            cp = (cp << 6) | (static_cast<unsigned char>(value[i]) & 0x3F);
        }
        value = std::to_string(cp);
    }
    return true;
}

std::string error(const std::string& text)
{
    return "{\"ok\":false,\"error\":\"" + jsonEscape(text) + "\"}";
}

std::string base64(const std::string& data)
{
    static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    for (size_t i = 0; i < data.size(); i += 3)
    {
        const size_t left = data.size() - i;
        unsigned block = static_cast<unsigned char>(data[i]) << 16;
        block |= left > 1 ? static_cast<unsigned char>(data[i + 1]) << 8 : 0;
        block |= left > 2 ? static_cast<unsigned char>(data[i + 2]) : 0;
        out.push_back(table[(block >> 18) & 63]);
        out.push_back(table[(block >> 12) & 63]);
        out.push_back(left > 1 ? table[(block >> 6) & 63] : '=');
        out.push_back(left > 2 ? table[block & 63] : '=');
    }
    return out;
}

// The screenshot named by a reply's path, as an MCP image block with its leading comma.
// Empty when there is none or it is too large to send; the path still reaches the caller.
std::string imageBlock(const std::string& reply)
{
    Json result;
    Parser parser{ reply };
    if (!parser.value(result))
    {
        return {};
    }
    const Json* path = result.find("path");
    if (path == nullptr)
    {
        return {};
    }
    std::ifstream file(path->text, std::ios::binary);
    const std::string png((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (png.empty() || png.size() > 3500000)
    {
        return {};
    }
    return ",{\"type\":\"image\",\"data\":\"" + base64(png) + "\",\"mimeType\":\"image/png\"}";
}

std::string callTool(const std::string& name, const Json* arguments)
{
    if (name == "app_notes")
    {
        std::ifstream file(exeDir() + "/../../../mcp/NOTES.md");
        const std::string notes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        return notes.empty() ? error("mcp/NOTES.md is missing") : notes;
    }
    for (const Tool& tool : tools())
    {
        if (name != tool.name)
        {
            continue;
        }
        std::vector<std::string> cmd;
        std::istringstream words(tool.command);
        std::string word;
        while (words >> word)
        {
            cmd.push_back(word);
        }
        for (const Param& param : tool.params)
        {
            const Json* given = arguments != nullptr ? arguments->find(param.name) : nullptr;
            if (given == nullptr && param.required)
            {
                return error(std::string("missing argument ") + param.name);
            }
            std::string value = given != nullptr ? given->text : param.fallback;
            // Numbers go into the socket request unquoted, so only digits may pass.
            const bool numeric = std::strcmp(param.type, "integer") == 0;
            if (!convert(param.name, value) || (numeric && !isNumber(value)))
            {
                return error(std::string("bad argument ") + param.name);
            }
            cmd.push_back(value);
        }
        std::string reply = runApi(cmd);
        while (!reply.empty() && reply.back() == '\n')
        {
            reply.pop_back();
        }
        return reply.empty() ? error("h4ck is not running") : reply;
    }
    return error("unknown tool");
}

void respond(const std::string& id, const std::string& result)
{
    writeMessage("{\"jsonrpc\":\"2.0\",\"id\":" + id + "," + result + "}");
}

void handle(const std::string& message)
{
    Json request;
    Parser parser{ message };
    if (!parser.value(request) || request.type != 'o')
    {
        respond("null", "\"error\":{\"code\":-32700,\"message\":\"parse error\"}");
        return;
    }
    const Json* method = request.find("method");
    const Json* idValue = request.find("id");
    if (method == nullptr || idValue == nullptr)
    {
        return; // a notification or a response
    }
    const std::string id = idValue->type == 's' ? "\"" + jsonEscape(idValue->text) + "\"" : idValue->text;
    if (method->text == "initialize")
    {
        respond(id, "\"result\":{\"protocolVersion\":\"2024-11-05\",\"capabilities\":{\"tools\":{}},"
                    "\"serverInfo\":{\"name\":\"h4ck\",\"version\":\"0.4.0\"}}");
    }
    else if (method->text == "ping")
    {
        respond(id, "\"result\":{}");
    }
    else if (method->text == "tools/list")
    {
        respond(id, "\"result\":{\"tools\":" + toolList() + "}");
    }
    else if (method->text == "tools/call")
    {
        const Json* params = request.find("params");
        const Json* name = params != nullptr ? params->find("name") : nullptr;
        const std::string tool = name != nullptr ? name->text : "";
        const std::string text = callTool(tool, params != nullptr ? params->find("arguments") : nullptr);
        const bool failed = text.rfind("{\"ok\":true", 0) != 0 && text.rfind("# ", 0) != 0;
        const bool shows = !failed && (tool == "browser_screenshot" || tool == "browser_wait");
        respond(id, "\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"" + jsonEscape(text) + "\"}" +
                        (shows ? imageBlock(text) : std::string()) + "],\"isError\":" +
                        (failed ? "true" : "false") + "}");
    }
    else
    {
        respond(id, "\"error\":{\"code\":-32601,\"message\":\"method not found\"}");
    }
}

} // namespace

int main()
{
    while (true)
    {
        const std::string message = readMessage();
        if (message.empty())
        {
            return 0;
        }
        handle(message);
    }
}
