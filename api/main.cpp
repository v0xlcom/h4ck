#include "../voice/link.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include <fcntl.h>
#include <png.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace
{

void usage()
{
    std::fprintf(stderr,
                 "usage: h4ck space list|create|rename|remove|select|status ...\n"
                 "       h4ck session list|spawn|close|write|paste|resize|key|char|screen|cells|dirty|output|scrollback|select|selected|save|cwd|mouse|wait|wait-exit ...\n"
                 "       h4ck window list|show|hide|focus ...\n"
                 "       h4ck browser open|status|screenshot|wait|mouse|type|press ...\n"
                 "       h4ck voice status|say|read|stop ...\n"
                 "       h4ck app status|start|quit|reload\n"
                 "       h4ck layout save\n"
                 "       h4ck console read|copy|clear\n"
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
        else
        {
            char code[8];
            std::snprintf(code, sizeof code, "\\u%04x", c);
            out += code;
        }
    }
    return out;
}

// Modifiers as a bit sum from 0 to 7 or names such as ctrl+shift. Empty when they are neither.
std::string modBits(const std::string& mods)
{
    if (mods.size() == 1 && mods[0] >= '0' && mods[0] <= '7')
    {
        return mods;
    }
    int bits = 0;
    std::istringstream parts(mods);
    std::string part;
    while (std::getline(parts, part, '+'))
    {
        const int bit = part == "shift" ? 1 : part == "alt" ? 2 : part == "ctrl" ? 4 : 0;
        if (bit == 0)
        {
            return {};
        }
        bits |= bit;
    }
    return mods.empty() || mods.back() == '+' ? std::string() : std::to_string(bits);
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
        const char* folder = argc >= 5 ? argv[4] : "";
        return std::string("{\"op\":\"session.spawn\",\"space\":\"") + jsonEscape(space) + "\",\"folder\":\"" +
               jsonEscape(folder) + "\"}\n";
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
        const std::string mods = modBits(argv[5]);
        if (mods.empty())
        {
            return {};
        }
        return std::string("{\"op\":\"session.key\",\"id\":") + argv[3] + ",\"key\":" + argv[4] + ",\"mods\":" + mods + "}\n";
    }
    if (group == "session" && action == "char" && argc >= 5)
    {
        const std::string mods = modBits(argc >= 6 ? argv[5] : "0");
        if (mods.empty())
        {
            return {};
        }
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
    if (group == "session" && action == "cwd" && argc >= 4)
    {
        return std::string("{\"op\":\"session.cwd\",\"id\":") + argv[3] + "}\n";
    }
    if (group == "session" && action == "mouse" && argc >= 7)
    {
        const std::string mods = modBits(argc >= 8 ? argv[7] : "0");
        if (mods.empty())
        {
            return {};
        }
        return std::string("{\"op\":\"session.mouse\",\"id\":") + argv[3] + ",\"button\":" + argv[4] + ",\"row\":" + argv[5] +
               ",\"col\":" + argv[6] + ",\"mods\":" + mods + "}\n";
    }
    if ((group == "app" && (action == "quit" || action == "reload")) || (group == "layout" && action == "save") ||
        (group == "console" && (action == "read" || action == "copy" || action == "clear")))
    {
        return "{\"op\":\"" + group + "." + action + "\"}\n";
    }
    if (group == "session" && action == "selected")
    {
        return "{\"op\":\"session.selected\"}\n";
    }
    if (group == "session" && action == "save")
    {
        return "{\"op\":\"session.save\"}\n";
    }
    if (group == "browser" && (action == "status" || action == "screenshot"))
    {
        return "{\"op\":\"browser." + action + "\"}\n";
    }
    if (group == "browser" && action == "mouse" && argc >= 6)
    {
        return std::string("{\"op\":\"browser.mouse\",\"button\":") + argv[3] + ",\"x\":" + argv[4] + ",\"y\":" + argv[5] +
               "}\n";
    }
    if (group == "browser" && action == "type" && argc >= 4)
    {
        return std::string("{\"op\":\"browser.type\",\"text\":\"") + jsonEscape(argv[3]) + "\"}\n";
    }
    if (group == "browser" && action == "press" && argc >= 4)
    {
        const std::string mods = modBits(argc >= 5 ? argv[4] : "0");
        if (mods.empty())
        {
            return {};
        }
        return std::string("{\"op\":\"browser.press\",\"mods\":") + mods + ",\"keyName\":\"" + jsonEscape(argv[3]) + "\"}\n";
    }
    return {};
}

bool appRunning()
{
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
    {
        return false;
    }
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::snprintf(address.sun_path, sizeof address.sun_path, "/tmp/h4ck.sock");
    const bool up = connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0;
    // Send an empty line so the server does not wait on this probe.
    if (up && write(fd, "\n", 1) == 1)
    {
        char reply[256];
        const ssize_t ignored = read(fd, reply, sizeof reply);
        (void)ignored;
    }
    close(fd);
    return up;
}

// The launch script sits in the repository, three folders above this binary.
std::string launchScript()
{
    if (const char* root = std::getenv("H4CK_ROOT"); root != nullptr && root[0] != '\0')
    {
        return std::string(root) + "/tools/launch-h4ck.sh";
    }
    char path[4096];
    const ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1);
    if (n <= 0)
    {
        return {};
    }
    path[n] = '\0';
    std::string dir(path);
    dir.resize(dir.rfind('/'));
    return dir + "/../../../tools/launch-h4ck.sh";
}

int startApp()
{
    if (appRunning())
    {
        std::puts("{\"ok\":true,\"running\":true,\"started\":false}");
        return 0;
    }
    const std::string script = launchScript();
    if (script.empty() || access(script.c_str(), X_OK) != 0)
    {
        std::puts("{\"ok\":false,\"error\":\"launch script not found\"}");
        return 1;
    }
    const pid_t pid = fork();
    if (pid == 0)
    {
        setsid();
        const int sink = open("/dev/null", O_RDWR);
        dup2(sink, STDIN_FILENO);
        dup2(sink, STDOUT_FILENO);
        dup2(sink, STDERR_FILENO);
        execl(script.c_str(), script.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    if (pid < 0)
    {
        std::puts("{\"ok\":false,\"error\":\"fork\"}");
        return 1;
    }
    for (int i = 0; i < 600; ++i)
    {
        if (appRunning())
        {
            std::puts("{\"ok\":true,\"running\":true,\"started\":true}");
            return 0;
        }
        usleep(100000);
    }
    std::puts("{\"ok\":false,\"error\":\"h4ck did not open its socket within 60 s\"}");
    return 1;
}

bool okResponse(const std::string& body)
{
    return body.find("\"ok\":true") != std::string::npos || body.find("\"ok\": true") != std::string::npos;
}

// One request line to the app and its reply line. Empty when the app cannot be reached.
std::string exchange(const std::string& body)
{
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
    {
        return {};
    }
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::snprintf(address.sun_path, sizeof address.sun_path, "/tmp/h4ck.sock");
    std::string response;
    if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0 &&
        write(fd, body.data(), body.size()) == static_cast<ssize_t>(body.size()))
    {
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
    }
    close(fd);
    return response;
}

int report(const std::string& response)
{
    if (response.empty())
    {
        std::fprintf(stderr, "{\"ok\":false,\"error\":\"h4ck is not running\"}\n");
        return 1;
    }
    std::fputs(response.c_str(), stdout);
    if (response.back() != '\n')
    {
        std::fputc('\n', stdout);
    }
    return okResponse(response) ? 0 : 1;
}

long long nowMillis()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<long long>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}

bool readPng(const std::string& path, std::vector<unsigned char>& rgb, int& width, int& height)
{
    png_image png{};
    png.version = PNG_IMAGE_VERSION;
    if (png_image_begin_read_from_file(&png, path.c_str()) == 0)
    {
        return false;
    }
    png.format = PNG_FORMAT_RGB;
    rgb.resize(PNG_IMAGE_SIZE(png));
    width = static_cast<int>(png.width);
    height = static_cast<int>(png.height);
    const bool good = png_image_finish_read(&png, nullptr, rgb.data(), 0, nullptr) != 0;
    png_image_free(&png);
    return good;
}

struct Watch
{
    std::string shot; // the last screenshot reply, or the error
    bool settled = false;
    bool drawn = false; // something other than one flat colour is on the display
    long long waited = 0;
};

// Take screenshots until the display has held still for `quiet` ms, or for `millis` ms. A blinking
// caret changes fewer pixels than the limit; video and animation never settle and end at the timeout.
// With needDrawn, a flat display does not count as still: no window is on it yet.
Watch watchBrowser(int millis, int quiet, bool needDrawn)
{
    const size_t kCaretPixels = 100;
    const long long start = nowMillis();
    long long still = start;
    std::vector<unsigned char> last;
    int lastWidth = 0;
    Watch watch;
    while (true)
    {
        watch.shot = exchange("{\"op\":\"browser.screenshot\"}\n");
        if (!okResponse(watch.shot))
        {
            return watch;
        }
        const size_t at = watch.shot.find("\"path\":\"");
        const size_t end = at == std::string::npos ? at : watch.shot.find('"', at + 8);
        std::vector<unsigned char> rgb;
        int width = 0;
        int height = 0;
        if (end == std::string::npos || !readPng(watch.shot.substr(at + 8, end - at - 8), rgb, width, height))
        {
            watch.shot = "{\"ok\":false,\"error\":\"cannot read screenshot\"}\n";
            return watch;
        }
        const long long now = nowMillis();
        size_t changed = 0;
        const bool sameSize = rgb.size() == last.size() && width == lastWidth;
        for (size_t i = 0; sameSize && i < rgb.size(); i += 3)
        {
            changed += std::memcmp(&rgb[i], &last[i], 3) != 0 ? 1 : 0;
        }
        watch.drawn = false;
        for (size_t i = 3; !watch.drawn && i < rgb.size(); i += 3)
        {
            watch.drawn = std::memcmp(&rgb[i], rgb.data(), 3) != 0;
        }
        if (!sameSize || changed > kCaretPixels || (needDrawn && !watch.drawn))
        {
            still = now;
        }
        watch.settled = now - still >= quiet;
        watch.waited = now - start;
        if (watch.settled || watch.waited >= millis)
        {
            return watch;
        }
        last.swap(rgb);
        lastWidth = width;
        usleep(300000);
    }
}

int waitBrowser(int millis, int quiet)
{
    const Watch watch = watchBrowser(millis, quiet, false);
    if (!okResponse(watch.shot))
    {
        return report(watch.shot);
    }
    // The screenshot's own reply, with the outcome added after its "ok".
    std::string reply = watch.shot;
    reply.insert(reply.find("\"ok\":true") + 9, std::string(",\"settled\":") + (watch.settled ? "true" : "false") +
                                                    ",\"waited\":" + std::to_string(watch.waited));
    return report(reply);
}

// Open a URL in the tab in front, through the address bar. A second launch of the browser would add a tab.
int openBrowser(const std::string& url, bool newTab)
{
    const std::string open = "{\"op\":\"browser.open\",\"url\":\"" + jsonEscape(url) + "\"}\n";
    const std::string status = exchange("{\"op\":\"browser.status\"}\n");
    const bool running = okResponse(status) && status.find("\"browser\":-1") == std::string::npos;
    if (!running)
    {
        // The process exists before its window does, and an open sent in between types into nothing.
        const std::string started = exchange(open);
        if (!okResponse(started))
        {
            return report(started);
        }
        const Watch watch = watchBrowser(20000, 1500, true);
        if (!okResponse(watch.shot))
        {
            return report(watch.shot);
        }
        return report(watch.drawn ? started : "{\"ok\":false,\"error\":\"browser window did not appear\"}\n");
    }
    if (newTab || url.empty())
    {
        return report(exchange(open));
    }
    for (const unsigned char c : url)
    {
        if (c < 0x20 || c == 0x7F)
        {
            return report("{\"ok\":false,\"error\":\"bad url\"}\n");
        }
    }
    // Shows and focuses the Browser window without loading anything.
    const std::string shown = exchange("{\"op\":\"browser.open\",\"url\":\"\"}\n");
    if (!okResponse(shown))
    {
        return report(shown);
    }
    std::string reply = exchange("{\"op\":\"browser.press\",\"mods\":4,\"keyName\":\"l\"}\n");
    if (okResponse(reply))
    {
        usleep(200000);
        reply = exchange("{\"op\":\"browser.type\",\"text\":\"" + jsonEscape(url) + "\"}\n");
    }
    if (okResponse(reply))
    {
        // Delete drops the completion the address bar selects after the typed text.
        usleep(300000);
        reply = exchange("{\"op\":\"browser.press\",\"mods\":0,\"keyName\":\"delete\"}\n");
    }
    if (okResponse(reply))
    {
        reply = exchange("{\"op\":\"browser.press\",\"mods\":0,\"keyName\":\"enter\"}\n");
    }
    return report(okResponse(reply) ? shown : reply);
}

} // namespace

// The voice engine has its own socket, which exists while the Voice window is open.
int voice(const std::string& action, const std::string& text)
{
    std::string known;
    const bool open = h4ck::tellVoice("", &known);
    if (action == "status")
    {
        std::printf("{\"ok\":true,\"open\":%s}\n", open ? "true" : "false");
        return 0;
    }
    if (action == "read")
    {
        std::string reply;
        const bool sent = known == h4ck::kEngine && h4ck::tellVoice(h4ck::kReadAnswer + text, &reply);
        std::printf(reply == "yes" ? "{\"ok\":true}\n" : "{\"ok\":false,\"error\":\"%s\"}\n",
                    sent ? "no answer arrived there since the Voice window was opened" : open ? "the voice is of an older version: close and open the Voice window" :
                           "the Voice window is closed or still loading: h4ck window show Voice");
        return reply == "yes" ? 0 : 1;
    }
    if ((action != "say" || text.empty()) && action != "stop")
    {
        usage();
        return 2;
    }
    if (!open || !h4ck::tellVoice(action == "stop" ? h4ck::kStopVoice : text))
    {
        std::printf("{\"ok\":false,\"error\":\"the Voice window is closed or still loading: h4ck window show Voice\"}\n");
        return 1;
    }
    std::printf("{\"ok\":true}\n");
    return 0;
}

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
    if (argc >= 3 && std::strcmp(argv[1], "app") == 0 && std::strcmp(argv[2], "status") == 0)
    {
        std::printf("{\"ok\":true,\"running\":%s}\n", appRunning() ? "true" : "false");
        return 0;
    }
    if (argc >= 3 && std::strcmp(argv[1], "app") == 0 && std::strcmp(argv[2], "start") == 0)
    {
        return startApp();
    }
    if (argc >= 3 && std::strcmp(argv[1], "browser") == 0 && std::strcmp(argv[2], "open") == 0)
    {
        return openBrowser(argc >= 4 ? argv[3] : "", argc >= 5 && std::strcmp(argv[4], "true") == 0);
    }
    if (argc >= 3 && std::strcmp(argv[1], "browser") == 0 && std::strcmp(argv[2], "wait") == 0)
    {
        const int millis = argc >= 4 ? std::atoi(argv[3]) : 15000;
        const int quiet = argc >= 5 ? std::atoi(argv[4]) : 1500;
        return waitBrowser(millis, quiet);
    }
    if (std::strcmp(argv[1], "voice") == 0)
    {
        return voice(argv[2], argc >= 4 ? argv[3] : "");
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
