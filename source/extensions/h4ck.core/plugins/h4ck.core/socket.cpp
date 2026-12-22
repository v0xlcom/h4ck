#include "state.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace h4ck
{
namespace
{

std::atomic<bool> g_stop{ false };
int g_listen = -1;
std::thread g_thread;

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
    const size_t quote = json.find('"', colon + 1);
    if (quote == std::string::npos)
    {
        return {};
    }
    std::string value;
    for (size_t i = quote + 1; i < json.size(); ++i)
    {
        if (json[i] == '\\' && i + 1 < json.size())
        {
            const char next = json[++i];
            // The h4ck command writes other control characters as \u00XX.
            if (next == 'u' && i + 4 < json.size())
            {
                value.push_back(static_cast<char>(std::strtol(json.substr(i + 1, 4).c_str(), nullptr, 16)));
                i += 4;
                continue;
            }
            value.push_back(next == 'n' ? '\n' : next == 't' ? '\t' : next == 'r' ? '\r' : next);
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

int fieldInt(const std::string& json, const char* key, int fallback)
{
    const std::string pattern = std::string("\"") + key + "\"";
    const size_t keyAt = json.find(pattern);
    if (keyAt == std::string::npos)
    {
        return fallback;
    }
    const size_t colon = json.find(':', keyAt + pattern.size());
    if (colon == std::string::npos)
    {
        return fallback;
    }
    return std::atoi(json.c_str() + colon + 1);
}

std::string fail(const char* error)
{
    return std::string("{\"ok\":false,\"error\":\"") + error + "\"}\n";
}

std::string handle(const std::string& json)
{
    const std::string op = field(json, "op");
    if (op == "space.list")
    {
        Cmd count{ Op::SpaceCount };
        const int n = submit(count);
        std::ostringstream out;
        out << "{\"ok\":true,\"spaces\":[";
        for (int i = 0; i < n; ++i)
        {
            char name[128];
            char folder[512];
            Cmd at{ Op::SpaceAt };
            at.a = i;
            at.out = name;
            at.outCap = static_cast<int>(sizeof name);
            at.out2 = folder;
            at.out2Cap = static_cast<int>(sizeof folder);
            submit(at);
            if (i != 0)
            {
                out << ',';
            }
            out << "{\"name\":\"" << jsonEscape(name) << "\",\"folder\":\"" << jsonEscape(folder) << "\"}";
        }
        out << "]}\n";
        return out.str();
    }
    if (op == "space.create")
    {
        Cmd cmd{ Op::CreateSpace };
        cmd.text = field(json, "name");
        cmd.text2 = field(json, "folder");
        submit(cmd);
        if (!cmd.ok)
        {
            return fail("create failed");
        }
        Cmd save{ Op::Save };
        submit(save);
        return save.ok ? "{\"ok\":true}\n" : fail("save failed");
    }
    if (op == "space.rename")
    {
        Cmd cmd{ Op::RenameSpace };
        cmd.text = field(json, "name");
        cmd.text2 = field(json, "newName");
        submit(cmd);
        if (!cmd.ok)
        {
            return fail("rename failed");
        }
        Cmd save{ Op::Save };
        submit(save);
        return save.ok ? "{\"ok\":true}\n" : fail("save failed");
    }
    if (op == "space.remove")
    {
        Cmd cmd{ Op::RemoveSpace };
        cmd.text = field(json, "name");
        submit(cmd);
        if (!cmd.ok)
        {
            return fail("remove failed");
        }
        Cmd save{ Op::Save };
        submit(save);
        return save.ok ? "{\"ok\":true}\n" : fail("save failed");
    }
    if (op == "space.select")
    {
        Cmd cmd{ Op::SelectSpace };
        cmd.text = field(json, "name");
        submit(cmd);
        return cmd.ok ? "{\"ok\":true}\n" : fail("select failed");
    }
    if (op == "space.status")
    {
        char selected[128];
        Cmd sel{ Op::SelectedSpace };
        sel.out = selected;
        sel.outCap = static_cast<int>(sizeof selected);
        submit(sel);
        const std::string name = field(json, "name").empty() ? std::string(selected) : field(json, "name");
        if (name.empty())
        {
            return fail("no space");
        }
        Cmd count{ Op::SpaceCount };
        const int spaces = submit(count);
        std::string folder;
        bool found = false;
        for (int i = 0; i < spaces; ++i)
        {
            char spaceName[128];
            char spaceFolder[512];
            Cmd at{ Op::SpaceAt };
            at.a = i;
            at.out = spaceName;
            at.outCap = static_cast<int>(sizeof spaceName);
            at.out2 = spaceFolder;
            at.out2Cap = static_cast<int>(sizeof spaceFolder);
            submit(at);
            if (at.ok && name == spaceName)
            {
                folder = spaceFolder;
                found = true;
                break;
            }
        }
        if (!found)
        {
            return fail("no space");
        }
        int running = 0;
        Cmd sessions{ Op::SessionCount };
        const int sessionCount = submit(sessions);
        for (int i = 0; i < sessionCount; ++i)
        {
            int id = -1;
            int alive = 0;
            int exitCode = -1;
            char space[128];
            Cmd at{ Op::SessionAt };
            at.a = i;
            at.idOut = &id;
            at.aliveOut = &alive;
            at.exitOut = &exitCode;
            at.out = space;
            at.outCap = static_cast<int>(sizeof space);
            submit(at);
            if (at.ok && name == space && alive != 0)
            {
                ++running;
            }
        }
        std::ostringstream out;
        out << "{\"ok\":true,\"name\":\"" << jsonEscape(name) << "\",\"folder\":\"" << jsonEscape(folder)
            << "\",\"running\":" << running << ",\"selected\":" << (name == selected ? "true" : "false") << "}\n";
        return out.str();
    }
    if (op == "session.list")
    {
        Cmd count{ Op::SessionCount };
        const int n = submit(count);
        std::ostringstream out;
        out << "{\"ok\":true,\"sessions\":[";
        for (int i = 0; i < n; ++i)
        {
            int id = -1;
            int alive = 0;
            int exitCode = -1;
            char space[128];
            Cmd at{ Op::SessionAt };
            at.a = i;
            at.idOut = &id;
            at.aliveOut = &alive;
            at.exitOut = &exitCode;
            at.out = space;
            at.outCap = static_cast<int>(sizeof space);
            submit(at);
            if (i != 0)
            {
                out << ',';
            }
            out << "{\"id\":" << id << ",\"space\":\"" << jsonEscape(space) << "\",\"alive\":" << alive
                << ",\"exit\":" << exitCode << "}";
        }
        out << "]}\n";
        return out.str();
    }
    if (op == "session.spawn")
    {
        Cmd cmd{ Op::Spawn };
        cmd.text = field(json, "space");
        cmd.text2 = field(json, "folder");
        const int id = submit(cmd);
        if (id < 0)
        {
            return fail("spawn failed");
        }
        return std::string("{\"ok\":true,\"id\":") + std::to_string(id) + "}\n";
    }
    if (op == "session.close")
    {
        Cmd cmd{ Op::Close };
        cmd.session = fieldInt(json, "id", -1);
        submit(cmd);
        return cmd.ok ? "{\"ok\":true}\n" : fail("close failed");
    }
    if (op == "session.write" || op == "session.paste")
    {
        Cmd cmd{ Op::Write };
        cmd.session = fieldInt(json, "id", -1);
        cmd.text = field(json, "text");
        submit(cmd);
        return cmd.ok ? "{\"ok\":true}\n" : fail("write failed");
    }
    if (op == "session.resize")
    {
        Cmd cmd{ Op::Resize };
        cmd.session = fieldInt(json, "id", -1);
        cmd.a = fieldInt(json, "rows", 24);
        cmd.b = fieldInt(json, "cols", 80);
        submit(cmd);
        return cmd.ok ? "{\"ok\":true}\n" : fail("resize failed");
    }
    if (op == "session.key")
    {
        Cmd cmd{ Op::Key };
        cmd.session = fieldInt(json, "id", -1);
        cmd.a = fieldInt(json, "key", 0);
        cmd.b = fieldInt(json, "mods", 0);
        submit(cmd);
        return cmd.ok ? "{\"ok\":true}\n" : fail("key failed");
    }
    if (op == "session.char")
    {
        Cmd cmd{ Op::Char };
        cmd.session = fieldInt(json, "id", -1);
        cmd.codepoint = static_cast<uint32_t>(fieldInt(json, "code", 0));
        cmd.a = fieldInt(json, "mods", 0);
        submit(cmd);
        return cmd.ok ? "{\"ok\":true}\n" : fail("char failed");
    }
    if (op == "session.cwd")
    {
        char path[4096] = {};
        Cmd cmd{ Op::Cwd };
        cmd.session = fieldInt(json, "id", -1);
        cmd.out = path;
        cmd.outCap = static_cast<int>(sizeof path);
        submit(cmd);
        if (!cmd.ok)
        {
            return fail("dead session");
        }
        return std::string("{\"ok\":true,\"cwd\":\"") + jsonEscape(path) + "\"}\n";
    }
    if (op == "session.mouse")
    {
        Cmd cmd{ Op::Mouse };
        cmd.session = fieldInt(json, "id", -1);
        cmd.a = fieldInt(json, "row", 0);
        cmd.b = fieldInt(json, "col", 0);
        cmd.codepoint = static_cast<uint32_t>((fieldInt(json, "button", 0) & 0xff) | ((fieldInt(json, "mods", 0) & 0xff) << 8));
        submit(cmd);
        if (!cmd.ok)
        {
            return fail("dead session");
        }
        return std::string("{\"ok\":true,\"tracked\":") + (cmd.result != 0 ? "true" : "false") + "}\n";
    }
    if (op == "app.quit" || op == "app.reload" || op == "layout.save" || op == "console.read" || op == "console.copy" ||
        op == "console.clear")
    {
        return waitWindowRequest(op, "");
    }
    if (op == "session.select")
    {
        Cmd cmd{ Op::SelectSession };
        cmd.session = fieldInt(json, "id", -1);
        submit(cmd);
        return cmd.ok ? "{\"ok\":true}\n" : fail("select failed");
    }
    if (op == "session.selected")
    {
        Cmd cmd{ Op::Selected };
        const int id = submit(cmd);
        return std::string("{\"ok\":true,\"id\":") + std::to_string(id) + "}\n";
    }
    if (op == "session.screen" || op == "session.output" || op == "session.scrollback")
    {
        Cmd cmd{ op == "session.screen" ? Op::Screen : op == "session.output" ? Op::Recent : Op::Scrollback };
        cmd.session = fieldInt(json, "id", -1);
        std::vector<char> buffer(1024 * 64);
        cmd.out = buffer.data();
        cmd.outCap = static_cast<int>(buffer.size());
        submit(cmd);
        if (!cmd.ok)
        {
            return fail("dead session");
        }
        return std::string("{\"ok\":true,\"text\":\"") + jsonEscape(buffer.data()) + "\"}\n";
    }
    if (op == "session.cells")
    {
        const int id = fieldInt(json, "id", -1);
        const int only = fieldInt(json, "row", -1);
        const int first = only >= 0 ? only : 0;
        const int last = only >= 0 ? only + 1 : 200;
        std::ostringstream out;
        out << "{\"ok\":true,\"rows\":[";
        bool any = false;
        for (int row = first; row < last; ++row)
        {
            Cell cells[512];
            Cmd cmd{ Op::Row };
            cmd.session = id;
            cmd.a = row;
            cmd.b = 512;
            cmd.cells = cells;
            submit(cmd);
            if (!cmd.ok)
            {
                if (!any)
                {
                    return fail("dead session");
                }
                break;
            }
            if (any)
            {
                out << ',';
            }
            any = true;
            out << "{\"row\":" << row << ",\"cells\":[";
            for (int col = 0; col < cmd.result; ++col)
            {
                if (col != 0)
                {
                    out << ',';
                }
                out << "{\"c\":" << cells[col].codepoint << ",\"fg\":" << cells[col].fg << ",\"bg\":" << cells[col].bg
                    << ",\"f\":" << cells[col].flags << '}';
            }
            out << "]}";
        }
        out << "]}\n";
        return out.str();
    }
    if (op == "session.save")
    {
        Cmd cmd{ Op::SaveShells };
        submit(cmd);
        if (!cmd.ok)
        {
            return fail("save failed");
        }
        return std::string("{\"ok\":true,\"shells\":") + std::to_string(cmd.result) + "}\n";
    }
    if (op == "session.dirty")
    {
        int rows[256];
        Cmd cmd{ Op::PeekDirty };
        cmd.session = fieldInt(json, "id", -1);
        cmd.rows = rows;
        cmd.outCap = 256;
        submit(cmd);
        if (!cmd.ok)
        {
            return fail("dead session");
        }
        std::ostringstream out;
        out << "{\"ok\":true,\"rows\":[";
        for (int i = 0; i < cmd.result; ++i)
        {
            if (i != 0)
            {
                out << ',';
            }
            out << rows[i];
        }
        out << "]}\n";
        return out.str();
    }
    if (op == "session.wait")
    {
        const int id = fieldInt(json, "id", -1);
        const std::string needle = field(json, "needle");
        const int millis = fieldInt(json, "millis", 3000);
        return waitMatch(id, needle.c_str(), millis) ? "{\"ok\":true}\n" : fail("timeout");
    }
    if (op == "session.waitexit")
    {
        const int id = fieldInt(json, "id", -1);
        const int millis = fieldInt(json, "millis", 3000);
        int code = -1;
        if (!waitExit(id, millis, &code))
        {
            return fail("timeout");
        }
        return std::string("{\"ok\":true,\"exit\":") + std::to_string(code) + "}\n";
    }
    if (op == "window.list" || op == "window.show" || op == "window.hide" || op == "window.focus")
    {
        const char* action = op.c_str() + 7;
        return waitWindowRequest(action, field(json, "title"));
    }
    if (op == "browser.open")
    {
        const std::string url = field(json, "url");
        // The browser would read a leading dash as one of its own options.
        if (!url.empty() && url[0] == '-')
        {
            return fail("bad url");
        }
        return waitBrowserRequest("open", url);
    }
    // The UI thread takes one string of up to 2047 bytes with each browser command.
    if (op == "browser.screenshot")
    {
        return waitBrowserRequest("screenshot", "");
    }
    if (op == "browser.mouse")
    {
        return waitBrowserRequest("mouse", std::to_string(fieldInt(json, "button", 0)) + " " +
                                               std::to_string(fieldInt(json, "x", -1)) + " " +
                                               std::to_string(fieldInt(json, "y", -1)));
    }
    if (op == "browser.type")
    {
        const std::string text = field(json, "text");
        if (text.size() > 2000)
        {
            return fail("text is longer than 2000 bytes");
        }
        return waitBrowserRequest("type", text);
    }
    if (op == "browser.press")
    {
        return waitBrowserRequest("press", std::to_string(fieldInt(json, "mods", 0)) + " " + field(json, "keyName"));
    }
    if (op == "browser.status")
    {
        return waitBrowserRequest("status", "");
    }
    return fail("unknown op");
}

void serve()
{
    while (!g_stop.load())
    {
        const int client = accept(g_listen, nullptr, nullptr);
        if (client < 0)
        {
            continue;
        }
        std::string message;
        char buffer[4096];
        while (message.find('\n') == std::string::npos && message.size() < 1024 * 1024)
        {
            const ssize_t n = ::read(client, buffer, sizeof buffer);
            if (n <= 0)
            {
                break;
            }
            message.append(buffer, buffer + n);
        }
        const std::string response = handle(message);
        ::write(client, response.data(), response.size());
        close(client);
    }
}

} // namespace

namespace
{

struct WindowSlot
{
    std::mutex mu;
    std::condition_variable cv;
    int epoch = 0;
    bool pending = false;
    bool finished = false;
    std::string action;
    std::string title;
    std::string result;
};

WindowSlot g_window;
WindowSlot g_browser;

void copyField(char* dest, int cap, const std::string& text)
{
    if (dest == nullptr || cap <= 0)
    {
        return;
    }
    const size_t n = text.size() < static_cast<size_t>(cap - 1) ? text.size() : static_cast<size_t>(cap - 1);
    std::memcpy(dest, text.data(), n);
    dest[n] = '\0';
}

} // namespace

int takeWindowRequest(char* action, int actionCap, char* title, int titleCap)
{
    std::lock_guard<std::mutex> lock(g_window.mu);
    if (!g_window.pending || g_window.finished)
    {
        return 0;
    }
    copyField(action, actionCap, g_window.action);
    copyField(title, titleCap, g_window.title);
    return 1;
}

void finishWindowRequest(const char* resultJson)
{
    std::lock_guard<std::mutex> lock(g_window.mu);
    if (!g_window.pending)
    {
        return;
    }
    g_window.result = resultJson != nullptr ? resultJson : "{\"ok\":false,\"error\":\"empty\"}\n";
    g_window.finished = true;
    g_window.pending = false;
    g_window.cv.notify_all();
}

std::string waitWindowRequest(const std::string& action, const std::string& title)
{
    std::unique_lock<std::mutex> lock(g_window.mu);
    if (g_window.pending)
    {
        return "{\"ok\":false,\"error\":\"busy\"}\n";
    }
    ++g_window.epoch;
    const int mine = g_window.epoch;
    g_window.action = action;
    g_window.title = title;
    g_window.result.clear();
    g_window.finished = false;
    g_window.pending = true;
    g_window.cv.wait_for(lock, std::chrono::seconds(1), [&] { return g_window.finished && g_window.epoch == mine; });
    if (!g_window.finished || g_window.epoch != mine)
    {
        if (g_window.epoch == mine)
        {
            g_window.pending = false;
        }
        return "{\"ok\":false,\"error\":\"timeout\"}\n";
    }
    return g_window.result;
}

int takeBrowserRequest(char* action, int actionCap, char* url, int urlCap)
{
    std::lock_guard<std::mutex> lock(g_browser.mu);
    if (!g_browser.pending || g_browser.finished)
    {
        return 0;
    }
    copyField(action, actionCap, g_browser.action);
    copyField(url, urlCap, g_browser.title);
    return 1;
}

void finishBrowserRequest(const char* resultJson)
{
    std::lock_guard<std::mutex> lock(g_browser.mu);
    if (!g_browser.pending)
    {
        return;
    }
    g_browser.result = resultJson != nullptr ? resultJson : "{\"ok\":false,\"error\":\"empty\"}\n";
    g_browser.finished = true;
    g_browser.pending = false;
    g_browser.cv.notify_all();
}

std::string waitBrowserRequest(const std::string& action, const std::string& url)
{
    std::unique_lock<std::mutex> lock(g_browser.mu);
    if (g_browser.pending)
    {
        return "{\"ok\":false,\"error\":\"busy\"}\n";
    }
    ++g_browser.epoch;
    const int mine = g_browser.epoch;
    g_browser.action = action;
    g_browser.title = url;
    g_browser.result.clear();
    g_browser.finished = false;
    g_browser.pending = true;
    g_browser.cv.wait_for(lock, std::chrono::seconds(12), [&] { return g_browser.finished && g_browser.epoch == mine; });
    if (!g_browser.finished || g_browser.epoch != mine)
    {
        if (g_browser.epoch == mine)
        {
            g_browser.pending = false;
        }
        return "{\"ok\":false,\"error\":\"timeout\"}\n";
    }
    return g_browser.result;
}

void startSocket()
{
    if (g_listen >= 0)
    {
        return;
    }
    g_listen = socket(AF_UNIX, SOCK_STREAM, 0);
    if (g_listen < 0)
    {
        return;
    }
    const int cloexec = fcntl(g_listen, F_GETFD);
    if (cloexec >= 0)
    {
        fcntl(g_listen, F_SETFD, cloexec | FD_CLOEXEC);
    }
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const char* path = "/tmp/h4ck.sock";
    std::snprintf(address.sun_path, sizeof address.sun_path, "%s", path);
    unlink(path);
    if (bind(g_listen, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0 || listen(g_listen, 4) != 0)
    {
        close(g_listen);
        g_listen = -1;
        return;
    }
    g_stop.store(false);
    g_thread = std::thread(serve);
}

void stopSocket()
{
    g_stop.store(true);
    if (g_listen >= 0)
    {
        shutdown(g_listen, SHUT_RDWR);
        close(g_listen);
        g_listen = -1;
    }
    unlink("/tmp/h4ck.sock");
    if (g_thread.joinable())
    {
        g_thread.join();
    }
}

} // namespace h4ck
