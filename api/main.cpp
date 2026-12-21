#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace
{

void usage()
{
    std::fprintf(stderr,
                 "usage: h4ck space list|create|rename|remove|select|status ...\n"
                 "       h4ck session list|spawn|close|write|paste|resize|key|char|screen|cells|dirty|output|scrollback|select|selected|save|wait|wait-exit ...\n"
                 "       h4ck window list|show|hide|focus ...\n"
                 "       h4ck browser open|status ...\n"
                 "Shell windows use the visible path (~ for $HOME, ~/… under it). Shared paths are #1, #2.\n"
                 "window show, hide, and focus use that visible title.\n"
                 "session spawn opens in the space folder. The Terminal + button copies the front shell's directory.\n"
                 "session write and session select use the shell id even when its tab is behind.\n");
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

std::string request(int argc, char** argv)
{
    const std::string group = argv[1];
    const std::string action = argc > 2 ? argv[2] : "";
    if (group == "space" && action == "list")
    {
        return "{\"op\":\"space.list\"}\n";
    }
    if (group == "space" && action == "create" && argc >= 5)
    {
        return std::string("{\"op\":\"space.create\",\"name\":\"") + jsonEscape(argv[3]) + "\",\"folder\":\"" +
               jsonEscape(argv[4]) + "\"}\n";
    }
    if (group == "space" && action == "rename" && argc >= 5)
    {
        return std::string("{\"op\":\"space.rename\",\"name\":\"") + jsonEscape(argv[3]) + "\",\"newName\":\"" +
               jsonEscape(argv[4]) + "\"}\n";
    }
    if (group == "space" && action == "remove" && argc >= 4)
    {
        return std::string("{\"op\":\"space.remove\",\"name\":\"") + jsonEscape(argv[3]) + "\"}\n";
    }
    if (group == "space" && action == "select" && argc >= 4)
    {
        return std::string("{\"op\":\"space.select\",\"name\":\"") + jsonEscape(argv[4 - 1]) + "\"}\n";
    }
    if (group == "space" && action == "status")
    {
        if (argc >= 4)
        {
            return std::string("{\"op\":\"space.status\",\"name\":\"") + jsonEscape(argv[3]) + "\"}\n";
        }
        return "{\"op\":\"space.status\"}\n";
    }
    if (group == "session" && action == "list")
    {
        return "{\"op\":\"session.list\"}\n";
    }
    if (group == "session" && action == "spawn")
    {
        const char* space = argc >= 4 ? argv[3] : "";
        return std::string("{\"op\":\"session.spawn\",\"space\":\"") + jsonEscape(space) + "\"}\n";
    }
    if (group == "session" && action == "close" && argc >= 4)
    {
        return std::string("{\"op\":\"session.close\",\"id\":") + argv[3] + "}\n";
    }
    if (group == "session" && (action == "write" || action == "paste") && argc >= 4)
    {
        std::string text;
        if (argc >= 5)
        {
            for (int i = 4; i < argc; ++i)
            {
                if (i != 4)
                {
                    text.push_back(' ');
                }
                text += argv[i];
            }
        }
        else
        {
            std::ostringstream in;
            in << std::cin.rdbuf();
            text = in.str();
        }
        const char* opName = action == "paste" ? "session.paste" : "session.write";
        return std::string("{\"op\":\"") + opName + "\",\"id\":" + argv[3] + ",\"text\":\"" + jsonEscape(text) + "\"}\n";
    }
    if (group == "session" && action == "cells" && argc >= 4)
    {
        if (argc >= 5)
        {
            return std::string("{\"op\":\"session.cells\",\"id\":") + argv[3] + ",\"row\":" + argv[4] + "}\n";
        }
        return std::string("{\"op\":\"session.cells\",\"id\":") + argv[3] + "}\n";
    }
    if (group == "session" && action == "dirty" && argc >= 4)
    {
        return std::string("{\"op\":\"session.dirty\",\"id\":") + argv[3] + "}\n";
    }
    if (group == "session" && action == "wait" && argc >= 5)
    {
        const char* millis = argc >= 6 ? argv[5] : "3000";
        return std::string("{\"op\":\"session.wait\",\"id\":") + argv[3] + ",\"needle\":\"" + jsonEscape(argv[4]) +
               "\",\"millis\":" + millis + "}\n";
    }
    if (group == "session" && action == "wait-exit" && argc >= 4)
    {
        const char* millis = argc >= 5 ? argv[4] : "3000";
        return std::string("{\"op\":\"session.waitexit\",\"id\":") + argv[3] + ",\"millis\":" + millis + "}\n";
    }
    if (group == "session" && action == "resize" && argc >= 6)
    {
        return std::string("{\"op\":\"session.resize\",\"id\":") + argv[3] + ",\"rows\":" + argv[4] + ",\"cols\":" + argv[5] +
               "}\n";
    }
    if (group == "session" && action == "key" && argc >= 6)
    {
        return std::string("{\"op\":\"session.key\",\"id\":") + argv[3] + ",\"key\":" + argv[4] + ",\"mods\":" + argv[5] + "}\n";
    }
    if (group == "session" && action == "char" && argc >= 5)
    {
        const char* mods = argc >= 6 ? argv[5] : "0";
        return std::string("{\"op\":\"session.char\",\"id\":") + argv[3] + ",\"code\":" + argv[4] + ",\"mods\":" + mods + "}\n";
    }
    if (group == "window" && action == "list")
    {
        return "{\"op\":\"window.list\"}\n";
    }
    if (group == "window" && (action == "show" || action == "hide" || action == "focus") && argc >= 4)
    {
        return std::string("{\"op\":\"window.") + action + "\",\"title\":\"" + jsonEscape(argv[3]) + "\"}\n";
    }
    if (group == "session" && action == "screen" && argc >= 4)
    {
        return std::string("{\"op\":\"session.screen\",\"id\":") + argv[3] + "}\n";
    }
    if (group == "session" && action == "output" && argc >= 4)
    {
        return std::string("{\"op\":\"session.output\",\"id\":") + argv[3] + "}\n";
    }
    if (group == "session" && action == "scrollback" && argc >= 4)
    {
        return std::string("{\"op\":\"session.scrollback\",\"id\":") + argv[3] + "}\n";
    }
    if (group == "session" && action == "select" && argc >= 4)
    {
        return std::string("{\"op\":\"session.select\",\"id\":") + argv[3] + "}\n";
    }
    if (group == "session" && action == "selected")
    {
        return "{\"op\":\"session.selected\"}\n";
    }
    if (group == "session" && action == "save")
    {
        return "{\"op\":\"session.save\"}\n";
    }
    if (group == "browser" && action == "open")
    {
        const char* url = argc >= 4 ? argv[3] : "";
        return std::string("{\"op\":\"browser.open\",\"url\":\"") + jsonEscape(url) + "\"}\n";
    }
    if (group == "browser" && action == "status")
    {
        return "{\"op\":\"browser.status\"}\n";
    }
    return {};
}

bool okResponse(const std::string& body)
{
    return body.find("\"ok\":true") != std::string::npos || body.find("\"ok\": true") != std::string::npos;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 3 && !(argc == 3 && std::strcmp(argv[1], "session") == 0 && std::strcmp(argv[2], "selected") == 0) &&
        !(argc >= 3 && std::strcmp(argv[2], "list") == 0))
    {
        if (argc < 3)
        {
            usage();
            return 2;
        }
    }
    const std::string body = request(argc, argv);
    if (body.empty())
    {
        usage();
        return 2;
    }
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
    {
        std::fprintf(stderr, "{\"ok\":false,\"error\":\"socket\"}\n");
        return 1;
    }
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::snprintf(address.sun_path, sizeof address.sun_path, "/tmp/h4ck.sock");
    if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0)
    {
        std::fprintf(stderr, "{\"ok\":false,\"error\":\"h4ck is not running\"}\n");
        close(fd);
        return 1;
    }
    if (write(fd, body.data(), body.size()) < 0)
    {
        close(fd);
        return 1;
    }
    std::string response;
    char buffer[4096];
    while (response.find('\n') == std::string::npos)
    {
        const ssize_t n = read(fd, buffer, sizeof buffer);
        if (n <= 0)
        {
            break;
        }
        response.append(buffer, buffer + n);
    }
    close(fd);
    std::fputs(response.c_str(), stdout);
    if (response.empty() || response.back() != '\n')
    {
        std::fputc('\n', stdout);
    }
    return okResponse(response) ? 0 : 1;
}
