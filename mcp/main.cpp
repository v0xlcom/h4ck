#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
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
    }
    return out;
}

std::string field(const std::string& json, const char* key)
{
    const std::string pattern = std::string("\"") + key + "\"";
    const size_t keyAt = json.find(pattern);
    if (keyAt == std::string::npos)
    {
        return {};
    }
    const size_t colon = json.find(':', keyAt + pattern.size());
    if (colon == std::string::npos)
    {
        return {};
    }
    size_t i = colon + 1;
    while (i < json.size() && (json[i] == ' ' || json[i] == '\n'))
    {
        ++i;
    }
    if (i >= json.size())
    {
        return {};
    }
    if (json[i] != '"')
    {
        const char* start = json.c_str() + i;
        return std::to_string(std::atoi(start));
    }
    std::string value;
    for (++i; i < json.size(); ++i)
    {
        if (json[i] == '\\' && i + 1 < json.size())
        {
            value.push_back(json[++i]);
            continue;
        }
        if (json[i] == '"')
        {
            break;
        }
        value.push_back(json[i]);
    }
    return value;
}

std::string idOf(const std::string& json)
{
    const size_t at = json.find("\"id\"");
    if (at == std::string::npos)
    {
        return "null";
    }
    const size_t colon = json.find(':', at);
    size_t i = colon + 1;
    while (i < json.size() && json[i] == ' ')
    {
        ++i;
    }
    if (json[i] == '"')
    {
        return std::string("\"") + field(json, "id") + "\"";
    }
    std::string number;
    while (i < json.size() && (json[i] == '-' || (json[i] >= '0' && json[i] <= '9')))
    {
        number.push_back(json[i++]);
    }
    return number.empty() ? "null" : number;
}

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

const char* kTools =
    "["
    "{\"name\":\"space_list\",\"description\":\"List spaces\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"space_create\",\"description\":\"Create a space\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"folder\":{\"type\":\"string\"}},\"required\":[\"name\",\"folder\"]}},"
    "{\"name\":\"space_rename\",\"description\":\"Rename a space\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"},\"newName\":{\"type\":\"string\"}},\"required\":[\"name\",\"newName\"]}},"
    "{\"name\":\"space_remove\",\"description\":\"Remove a space\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}},\"required\":[\"name\"]}},"
    "{\"name\":\"space_select\",\"description\":\"Select a space\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}},\"required\":[\"name\"]}},"
    "{\"name\":\"space_status\",\"description\":\"Space folder, running shells, and whether it is selected\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}}}},"
    "{\"name\":\"session_list\",\"description\":\"List shells\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"session_spawn\",\"description\":\"Open a shell in the space folder. The Terminal + button copies the front shell's directory\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"space\":{\"type\":\"string\"}}}},"
    "{\"name\":\"session_close\",\"description\":\"Close a shell\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}},\"required\":[\"id\"]}},"
    "{\"name\":\"session_write\",\"description\":\"Write to a shell by id, including when its tab is behind\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"text\":{\"type\":\"string\"}},\"required\":[\"id\",\"text\"]}},"
    "{\"name\":\"session_paste\",\"description\":\"Paste text into a shell\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"text\":{\"type\":\"string\"}},\"required\":[\"id\",\"text\"]}},"
    "{\"name\":\"session_key\",\"description\":\"Send a key\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"key\":{\"type\":\"string\"},\"mods\":{\"type\":\"string\"}},\"required\":[\"id\",\"key\",\"mods\"]}},"
    "{\"name\":\"session_char\",\"description\":\"Send a character\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"code\":{\"type\":\"string\"},\"mods\":{\"type\":\"string\"}},\"required\":[\"id\",\"code\"]}},"
    "{\"name\":\"session_resize\",\"description\":\"Resize a shell\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"rows\":{\"type\":\"string\"},\"cols\":{\"type\":\"string\"}},\"required\":[\"id\",\"rows\",\"cols\"]}},"
    "{\"name\":\"session_screen\",\"description\":\"Read the screen\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}},\"required\":[\"id\"]}},"
    "{\"name\":\"session_cells\",\"description\":\"Read screen cells\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"row\":{\"type\":\"string\"}},\"required\":[\"id\"]}},"
    "{\"name\":\"session_dirty\",\"description\":\"Read dirty rows without clearing them\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}},\"required\":[\"id\"]}},"
    "{\"name\":\"session_wait\",\"description\":\"Wait until the screen contains needle\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"needle\":{\"type\":\"string\"},\"millis\":{\"type\":\"string\"}},\"required\":[\"id\",\"needle\"]}},"
    "{\"name\":\"session_wait_exit\",\"description\":\"Wait until the shell exits\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"},\"millis\":{\"type\":\"string\"}},\"required\":[\"id\"]}},"
    "{\"name\":\"session_output\",\"description\":\"Read recent terminal replies\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}},\"required\":[\"id\"]}},"
    "{\"name\":\"session_scrollback\",\"description\":\"Read scrollback\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}},\"required\":[\"id\"]}},"
    "{\"name\":\"session_select\",\"description\":\"Select a shell by id. The on-screen keyboard follows the front tab; this still selects that id\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}},\"required\":[\"id\"]}},"
    "{\"name\":\"session_selected\",\"description\":\"Selected shell id\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"session_save\",\"description\":\"Write shells.json and transcript files for every open shell\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"window_list\",\"description\":\"List windows. A shell title is the visible path (~ or ~/…), with #1 and #2 when that path is shared\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"window_show\",\"description\":\"Show a window by its visible title\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"title\":{\"type\":\"string\"}},\"required\":[\"title\"]}},"
    "{\"name\":\"window_hide\",\"description\":\"Hide a window by its visible title\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"title\":{\"type\":\"string\"}},\"required\":[\"title\"]}},"
    "{\"name\":\"window_focus\",\"description\":\"Focus a window by its visible title, such as ~ or ~ #2\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"title\":{\"type\":\"string\"}},\"required\":[\"title\"]}},"
    "{\"name\":\"browser_open\",\"description\":\"Show the Browser window and open a URL\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"url\":{\"type\":\"string\"}}}},"
    "{\"name\":\"browser_status\",\"description\":\"Browser display, process ids, and size\",\"inputSchema\":{\"type\":\"object\",\"properties\":{}}}"
    "]";

std::string callTool(const std::string& name, const std::string& args)
{
    std::vector<std::string> cmd;
    if (name == "space_list")
    {
        cmd = { "space", "list" };
    }
    else if (name == "space_create")
    {
        cmd = { "space", "create", field(args, "name"), field(args, "folder") };
    }
    else if (name == "space_rename")
    {
        cmd = { "space", "rename", field(args, "name"), field(args, "newName") };
    }
    else if (name == "space_remove")
    {
        cmd = { "space", "remove", field(args, "name") };
    }
    else if (name == "space_select")
    {
        cmd = { "space", "select", field(args, "name") };
    }
    else if (name == "space_status")
    {
        cmd = { "space", "status" };
        const std::string space = field(args, "name");
        if (!space.empty())
        {
            cmd.push_back(space);
        }
    }
    else if (name == "session_list")
    {
        cmd = { "session", "list" };
    }
    else if (name == "session_spawn")
    {
        cmd = { "session", "spawn", field(args, "space") };
    }
    else if (name == "session_close")
    {
        cmd = { "session", "close", field(args, "id") };
    }
    else if (name == "session_write" || name == "session_paste")
    {
        cmd = { "session", name == "session_paste" ? "paste" : "write", field(args, "id"), field(args, "text") };
    }
    else if (name == "session_key")
    {
        cmd = { "session", "key", field(args, "id"), field(args, "key"), field(args, "mods") };
    }
    else if (name == "session_char")
    {
        cmd = { "session", "char", field(args, "id"), field(args, "code") };
        const std::string mods = field(args, "mods");
        if (!mods.empty())
        {
            cmd.push_back(mods);
        }
    }
    else if (name == "session_resize")
    {
        cmd = { "session", "resize", field(args, "id"), field(args, "rows"), field(args, "cols") };
    }
    else if (name == "session_screen")
    {
        cmd = { "session", "screen", field(args, "id") };
    }
    else if (name == "session_cells")
    {
        cmd = { "session", "cells", field(args, "id") };
        const std::string row = field(args, "row");
        if (!row.empty())
        {
            cmd.push_back(row);
        }
    }
    else if (name == "session_dirty")
    {
        cmd = { "session", "dirty", field(args, "id") };
    }
    else if (name == "session_wait")
    {
        cmd = { "session", "wait", field(args, "id"), field(args, "needle") };
        const std::string millis = field(args, "millis");
        if (!millis.empty())
        {
            cmd.push_back(millis);
        }
    }
    else if (name == "session_wait_exit")
    {
        cmd = { "session", "wait-exit", field(args, "id") };
        const std::string millis = field(args, "millis");
        if (!millis.empty())
        {
            cmd.push_back(millis);
        }
    }
    else if (name == "session_output")
    {
        cmd = { "session", "output", field(args, "id") };
    }
    else if (name == "session_scrollback")
    {
        cmd = { "session", "scrollback", field(args, "id") };
    }
    else if (name == "session_select")
    {
        cmd = { "session", "select", field(args, "id") };
    }
    else if (name == "session_selected")
    {
        cmd = { "session", "selected" };
    }
    else if (name == "session_save")
    {
        cmd = { "session", "save" };
    }
    else if (name == "window_list")
    {
        cmd = { "window", "list" };
    }
    else if (name == "window_show" || name == "window_hide" || name == "window_focus")
    {
        const char* action = name.c_str() + 7;
        cmd = { "window", action, field(args, "title") };
    }
    else if (name == "browser_open")
    {
        cmd = { "browser", "open", field(args, "url") };
    }
    else if (name == "browser_status")
    {
        cmd = { "browser", "status" };
    }
    else
    {
        return "unknown tool";
    }
    return runApi(cmd);
}

void handle(const std::string& message)
{
    const std::string method = field(message, "method");
    const std::string id = idOf(message);
    if (method == "initialize")
    {
        writeMessage(std::string("{\"jsonrpc\":\"2.0\",\"id\":") + id +
                     ",\"result\":{\"protocolVersion\":\"2024-11-05\",\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"h4ck\",\"version\":\"0.1.0\"}}}");
        return;
    }
    if (method == "notifications/initialized" || method == "initialized")
    {
        return;
    }
    if (method == "ping")
    {
        writeMessage(std::string("{\"jsonrpc\":\"2.0\",\"id\":") + id + ",\"result\":{}}");
        return;
    }
    if (method == "tools/list")
    {
        writeMessage(std::string("{\"jsonrpc\":\"2.0\",\"id\":") + id + ",\"result\":{\"tools\":" + kTools + "}}");
        return;
    }
    if (method == "tools/call")
    {
        const std::string name = field(message, "name");
        const size_t argsAt = message.find("\"arguments\"");
        const std::string args = argsAt == std::string::npos ? std::string("{}") : message.substr(argsAt);
        const std::string text = callTool(name, args);
        writeMessage(std::string("{\"jsonrpc\":\"2.0\",\"id\":") + id + ",\"result\":{\"content\":[{\"type\":\"text\",\"text\":\"" +
                     jsonEscape(text) + "\"}]}}");
        return;
    }
    if (id != "null")
    {
        writeMessage(std::string("{\"jsonrpc\":\"2.0\",\"id\":") + id +
                     ",\"error\":{\"code\":-32601,\"message\":\"method not found\"}}");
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
