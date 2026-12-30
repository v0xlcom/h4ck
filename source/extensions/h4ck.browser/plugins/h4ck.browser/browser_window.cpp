#include <h4ck/core/IHarness.h>
#include <h4ck/core/ResizeSettle.h>

#include "nested_input.h"

#include <carb/PluginUtils.h>
#include <carb/eventdispatcher/IEventDispatcher.h>
#include <carb/logging/Log.h>
#include <carb/windowing/IWindowing.h>

#include <omni/ext/IExt.h>
#include <omni/kit/IApp.h>
#include <omni/kit/IAppWindow.h>
#include <omni/ui/ContainerScope.h>
#include <omni/ui/Frame.h>
#include <omni/ui/Window.h>
#include <omni/ui/Workspace.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <poll.h>
#include <spawn.h>
#include <sstream>
#include <string>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace
{
Display* g_nestedErrorDisplay = nullptr;
XErrorHandler g_prevXError = nullptr;
bool g_nestedHandlerInstalled = false;

int nestedXErrorHandler(Display* dpy, XErrorEvent* event)
{
    if (g_nestedErrorDisplay != nullptr && dpy == g_nestedErrorDisplay)
    {
        return 0;
    }
    if (g_prevXError != nullptr && g_prevXError != nestedXErrorHandler)
    {
        return g_prevXError(dpy, event);
    }
    return 0;
}

// Xlib calls exit() when a connection drops, and Kit segfaults on the way out. For the nested
// display both handlers return instead: the connection stays dead, later calls on it fail, and
// XCloseDisplay is safe. Other displays keep the previous behaviour.
Display* g_nestedIODisplay = nullptr;
XIOErrorHandler g_prevXIOError = nullptr;

int nestedXIOErrorHandler(Display* dpy)
{
    if (dpy != g_nestedIODisplay && g_prevXIOError != nullptr)
    {
        return g_prevXIOError(dpy);
    }
    return 0;
}

void keepRunningWithoutNested(Display*, void*)
{
}

void guardNestedDisplay(Display* dpy)
{
    g_nestedIODisplay = dpy;
    const XIOErrorHandler previous = XSetIOErrorHandler(nestedXIOErrorHandler);
    if (previous != nestedXIOErrorHandler)
    {
        g_prevXIOError = previous;
    }
    XSetIOErrorExitHandler(dpy, keepRunningWithoutNested, nullptr);
}

void installNestedXErrorHandler()
{
    if (!g_nestedHandlerInstalled)
    {
        g_prevXError = XSetErrorHandler(nestedXErrorHandler);
        g_nestedHandlerInstalled = true;
    }
}
}

#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif

namespace
{

int pidfdOpen(pid_t pid)
{
    return static_cast<int>(syscall(SYS_pidfd_open, pid, 0));
}

std::string homeDirectory()
{
    const char* home = std::getenv("HOME");
    return (home != nullptr && home[0] != '\0') ? std::string(home) : std::string("/tmp");
}

std::string dataDirectory()
{
    const std::string root = homeDirectory();
    mkdir((root + "/.local").c_str(), 0755);
    mkdir((root + "/.local/share").c_str(), 0755);
    mkdir((root + "/.local/share/h4ck").c_str(), 0755);
    return root + "/.local/share/h4ck";
}

std::string profileDirectory()
{
    const std::string dir = dataDirectory() + "/browser-profile";
    mkdir(dir.c_str(), 0755);
    return dir;
}

std::string sessionPath()
{
    return dataDirectory() + "/browser-session";
}

bool processAlive(pid_t pid)
{
    return pid > 1 && ::kill(pid, 0) == 0;
}

std::string readFile(const std::string& path)
{
    std::ifstream in(path);
    if (!in)
    {
        return {};
    }
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::string trim(std::string text)
{
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ' || text.back() == '\t'))
    {
        text.pop_back();
    }
    size_t start = 0;
    while (start < text.size() && (text[start] == ' ' || text[start] == '\t'))
    {
        ++start;
    }
    return text.substr(start);
}

std::string runCapture(const char* file, char* const argv[])
{
    int pipefd[2];
    if (pipe(pipefd) != 0)
    {
        return {};
    }
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0)
    {
        close(pipefd[0]);
        close(pipefd[1]);
        return {};
    }
    posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, pipefd[0]);
    posix_spawn_file_actions_addclose(&actions, pipefd[1]);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    pid_t child = 0;
    const int spawned = posix_spawnp(&child, file, &actions, nullptr, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(pipefd[1]);
    if (spawned != 0)
    {
        close(pipefd[0]);
        return {};
    }
    std::string out;
    char buf[256];
    for (;;)
    {
        const ssize_t n = ::read(pipefd[0], buf, sizeof buf);
        if (n > 0)
        {
            out.append(buf, static_cast<size_t>(n));
            continue;
        }
        break;
    }
    close(pipefd[0]);
    int status = 0;
    waitpid(child, &status, 0);
    return trim(out);
}

std::string desktopExec(const std::string& desktopId)
{
    std::string name = desktopId;
    if (name.size() > 8 && name.substr(name.size() - 8) == ".desktop")
    {
        name.resize(name.size() - 8);
    }
    const std::string file = name + ".desktop";
    const std::string candidates[] = {
        homeDirectory() + "/.local/share/applications/" + file,
        std::string("/usr/local/share/applications/") + file,
        std::string("/usr/share/applications/") + file,
    };
    std::string text;
    for (const auto& path : candidates)
    {
        text = readFile(path);
        if (!text.empty())
        {
            break;
        }
    }
    if (text.empty())
    {
        return {};
    }
    std::istringstream in(text);
    std::string line;
    bool inDesktop = false;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        if (line == "[Desktop Entry]")
        {
            inDesktop = true;
            continue;
        }
        if (!line.empty() && line[0] == '[')
        {
            inDesktop = false;
            continue;
        }
        if (!inDesktop || line.rfind("Exec=", 0) != 0)
        {
            continue;
        }
        std::string exec = line.substr(5);
        std::string token;
        bool quoted = false;
        for (size_t i = 0; i < exec.size(); ++i)
        {
            const char c = exec[i];
            if (c == '"')
            {
                quoted = !quoted;
                continue;
            }
            if (!quoted && (c == ' ' || c == '\t'))
            {
                break;
            }
            if (c == '%' && i + 1 < exec.size())
            {
                ++i;
                continue;
            }
            token.push_back(c);
        }
        return token;
    }
    return {};
}

std::string findOnPath(const std::string& name)
{
    if (name.empty())
    {
        return {};
    }
    if (name.find('/') != std::string::npos)
    {
        return ::access(name.c_str(), X_OK) == 0 ? name : std::string();
    }
    const char* path = std::getenv("PATH");
    if (path == nullptr || path[0] == '\0')
    {
        path = "/usr/bin:/bin";
    }
    std::string walk = path;
    size_t start = 0;
    while (start <= walk.size())
    {
        const size_t end = walk.find(':', start);
        const std::string dir = walk.substr(start, end == std::string::npos ? std::string::npos : end - start);
        const std::string candidate = (dir.empty() ? std::string(".") : dir) + "/" + name;
        if (::access(candidate.c_str(), X_OK) == 0)
        {
            return candidate;
        }
        if (end == std::string::npos)
        {
            break;
        }
        start = end + 1;
    }
    return {};
}

std::string resolveBrowser()
{
    char* argv[] = { const_cast<char*>("xdg-settings"), const_cast<char*>("get"),
                     const_cast<char*>("default-web-browser"), nullptr };
    const std::string desktop = runCapture("xdg-settings", argv);
    const std::string exec = desktop.empty() ? std::string() : desktopExec(desktop);
    const std::string found = findOnPath(exec);
    if (!found.empty())
    {
        return found;
    }
    const std::string firefox = findOnPath("firefox");
    if (!firefox.empty())
    {
        return firefox;
    }
    return "/usr/bin/firefox";
}

// Xephyr has no GPU, so Firefox inside it renders in software unless VirtualGL
// renders on the host GPU. Returns vglrun, or empty to start the browser as is.
std::string resolveVirtualGl(const std::string& browser)
{
    if (browser.substr(browser.rfind('/') + 1).find("firefox") == std::string::npos)
    {
        return {};
    }
    const std::string vglrun = findOnPath("vglrun");
    if (vglrun.empty())
    {
        CARB_LOG_WARN("h4ck.browser: vglrun not found, the browser renders in software");
    }
    return vglrun;
}

int pickDisplay()
{
    for (int n = 20; n < 80; ++n)
    {
        char lock[64];
        char sock[64];
        std::snprintf(lock, sizeof lock, "/tmp/.X%d-lock", n);
        std::snprintf(sock, sizeof sock, "/tmp/.X11-unix/X%d", n);
        if (::access(lock, F_OK) != 0 && ::access(sock, F_OK) != 0)
        {
            return n;
        }
    }
    return -1;
}

void writeSession(int display, pid_t pgid, pid_t xephyr, pid_t browser)
{
    FILE* file = std::fopen(sessionPath().c_str(), "w");
    if (file == nullptr)
    {
        return;
    }
    std::fprintf(file, "%d %d %d %d\n", display, static_cast<int>(pgid), static_cast<int>(xephyr),
                 static_cast<int>(browser));
    std::fclose(file);
}

void clearSessionFile()
{
    ::unlink(sessionPath().c_str());
}

void killGroup(pid_t pgid, int signal)
{
    if (pgid > 1)
    {
        ::kill(-pgid, signal);
    }
}

bool h4ckKitRunning()
{
    DIR* proc = opendir("/proc");
    if (proc == nullptr)
    {
        return false;
    }
    bool found = false;
    while (const dirent* entry = readdir(proc))
    {
        if (entry->d_name[0] < '1' || entry->d_name[0] > '9')
        {
            continue;
        }
        const std::string path = std::string("/proc/") + entry->d_name + "/cmdline";
        FILE* file = std::fopen(path.c_str(), "rb");
        if (file == nullptr)
        {
            continue;
        }
        char buffer[512];
        const size_t n = std::fread(buffer, 1, sizeof buffer - 1, file);
        std::fclose(file);
        if (n == 0)
        {
            continue;
        }
        buffer[n] = '\0';
        bool hasKit = false;
        bool hasApp = false;
        for (size_t i = 0; i < n; ++i)
        {
            if (buffer[i] == '\0')
            {
                continue;
            }
            if (std::strstr(buffer + i, "kit") != nullptr)
            {
                hasKit = true;
            }
            if (std::strstr(buffer + i, "h4ck.app") != nullptr)
            {
                hasApp = true;
            }
        }
        if (hasKit && hasApp)
        {
            found = true;
            break;
        }
    }
    closedir(proc);
    return found;
}

void reclaimOrphanHarnessSocket()
{
    if (h4ckKitRunning())
    {
        return;
    }
    ::unlink("/tmp/h4ck.sock");
}

void waitPid(pid_t pid, int millis)
{
    if (pid <= 1)
    {
        return;
    }
    const int fd = pidfdOpen(pid);
    if (fd < 0)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(millis);
        while (processAlive(pid) && std::chrono::steady_clock::now() < deadline)
        {
            usleep(20000);
        }
        return;
    }
    pollfd pfd{ fd, POLLIN, 0 };
    poll(&pfd, 1, millis);
    close(fd);
}

void reapPid(pid_t pid)
{
    if (pid > 1)
    {
        waitpid(pid, nullptr, WNOHANG);
    }
}

void cleanupStale()
{
    const std::string text = readFile(sessionPath());
    int display = -1;
    int pgid = 0;
    int xephyr = 0;
    int browser = 0;
    if (std::sscanf(text.c_str(), "%d %d %d %d", &display, &pgid, &xephyr, &browser) < 2)
    {
        reclaimOrphanHarnessSocket();
        return;
    }
    const bool groupAlive = processAlive(static_cast<pid_t>(pgid)) || processAlive(static_cast<pid_t>(xephyr)) ||
                            processAlive(static_cast<pid_t>(browser));
    if (groupAlive)
    {
        killGroup(static_cast<pid_t>(pgid), SIGTERM);
        waitPid(static_cast<pid_t>(browser), 800);
        waitPid(static_cast<pid_t>(xephyr), 800);
        killGroup(static_cast<pid_t>(pgid), SIGKILL);
        waitPid(static_cast<pid_t>(xephyr), 400);
    }
    if (display >= 20)
    {
        char lock[64];
        char sock[64];
        std::snprintf(lock, sizeof lock, "/tmp/.X%d-lock", display);
        std::snprintf(sock, sizeof sock, "/tmp/.X11-unix/X%d", display);
        const std::string lockText = trim(readFile(lock));
        const int lockPid = std::atoi(lockText.c_str());
        if (lockPid <= 1 || !processAlive(static_cast<pid_t>(lockPid)))
        {
            ::unlink(lock);
            ::unlink(sock);
        }
    }
    clearSessionFile();
    reclaimOrphanHarnessSocket();
}

bool waitForSocket(int display, int millis)
{
    char sock[64];
    std::snprintf(sock, sizeof sock, "/tmp/.X11-unix/X%d", display);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(millis);
    while (std::chrono::steady_clock::now() < deadline)
    {
        if (::access(sock, F_OK) == 0)
        {
            return true;
        }
        usleep(20000);
    }
    return ::access(sock, F_OK) == 0;
}

char** copyEnviron(const std::string& display, std::vector<std::string>& store, std::vector<char*>& ptrs)
{
    store.clear();
    ptrs.clear();
    bool replaced = false;
    for (char** env = environ; env != nullptr && *env != nullptr; ++env)
    {
        if (std::strncmp(*env, "DISPLAY=", 8) == 0)
        {
            store.push_back(std::string("DISPLAY=") + display);
            replaced = true;
        }
        else
        {
            store.emplace_back(*env);
        }
    }
    if (!replaced)
    {
        store.push_back(std::string("DISPLAY=") + display);
    }
    for (auto& item : store)
    {
        ptrs.push_back(item.data());
    }
    ptrs.push_back(nullptr);
    return ptrs.data();
}

pid_t spawnArgv(const char* path, char* const argv[], char** env, pid_t pgroup, bool newGroup)
{
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    if (posix_spawn_file_actions_init(&actions) != 0 || posix_spawnattr_init(&attr) != 0)
    {
        return -1;
    }
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/tmp/h4ck-browser.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    short flags = 0;
    if (newGroup)
    {
        flags = static_cast<short>(flags | POSIX_SPAWN_SETPGROUP);
        posix_spawnattr_setpgroup(&attr, 0);
    }
    else if (pgroup > 1)
    {
        flags = static_cast<short>(flags | POSIX_SPAWN_SETPGROUP);
        posix_spawnattr_setpgroup(&attr, pgroup);
    }
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
    flags = static_cast<short>(flags | POSIX_SPAWN_CLOEXEC_DEFAULT);
#endif
    posix_spawnattr_setflags(&attr, flags);
    pid_t child = 0;
    const int rc = posix_spawnp(&child, path, &actions, &attr, argv, env != nullptr ? env : environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    return rc == 0 ? child : -1;
}

class BrowserExtension : public omni::ext::IExt
{
public:
    void onStartup(const char*) override
    {
        m_harness = carb::getCachedInterface<h4ck::IHarness>();
        installNestedXErrorHandler();
        cleanupStale();
        m_browserBin = resolveBrowser();
        m_vglrun = resolveVirtualGl(m_browserBin);
        auto* dispatcher = carb::getCachedInterface<carb::eventdispatcher::IEventDispatcher>();
        if (dispatcher != nullptr)
        {
            m_update = dispatcher->observeEvent(carb::RStringKey("h4ck.browser.frame"), 0, omni::kit::kGlobalEventUpdate,
                                                [this](const carb::eventdispatcher::Event&) { onFrame(); });
        }
        omni::ui::Workspace::setShowWindowFn("Browser", [this](bool visible) {
            if (visible && !m_window)
            {
                build();
            }
            if (m_window)
            {
                m_window->setVisible(visible);
            }
            if (!visible)
            {
                unmapChild();
            }
        });
        build();
        if (m_window)
        {
            m_window->setVisible(false);
        }
    }

    void onShutdown() override
    {
        m_update.reset();
        unmapChild();
        leaveProcesses();
        destroyChild();
        // Leave the Browser window alive so h4ck.terminal can still save its
        // layout after this extension has stopped Xephyr and Firefox.
        m_window.reset();
        if (m_dpy != nullptr)
        {
            XCloseDisplay(m_dpy);
            m_dpy = nullptr;
        }
    }

private:
    void build()
    {
        if (m_window)
        {
            return;
        }
        m_window = omni::ui::Window::create("Browser");
        m_window->setFlags(omni::ui::Window::kWindowFlagNoSavedSettings | omni::ui::Window::kWindowFlagNoScrollbar |
                           omni::ui::Window::kWindowFlagNoScrollWithMouse);
        m_window->setPaddingX(0.f);
        m_window->setPaddingY(0.f);
        m_window->setWidth(960);
        m_window->setHeight(700);
        m_window->setExclusiveKeyboard(false);
        m_window->setFocusPolicy(omni::ui::Window::FocusPolicy::eFocusOnAnyMouseDown);
        m_window->setRasterPolicy(omni::ui::RasterPolicy::eNever);
        auto frame = m_window->getFrame();
        frame->setBuildFn([this, frame]() {
            omni::ui::ContainerStack::instance().push(frame);
            m_content = omni::ui::Frame::create();
            m_content->setMousePressedFn([this](float, float, int32_t, carb::input::KeyboardModifierFlags) { takeFocus(); });
            omni::ui::ContainerStack::instance().pop();
        });
        m_window->setVisibilityChangedFn([this](const bool& visible) {
            if (!visible)
            {
                unmapChild();
            }
        });
        auto spaces = omni::ui::Workspace::getWindow("Terminal");
        auto dock = omni::ui::Workspace::getWindow("DockSpace");
        if (spaces)
        {
            m_window->deferredDockIn("Terminal");
        }
        else if (dock)
        {
            m_window->deferredDockIn("DockSpace");
        }
    }

    bool nativeHandles()
    {
        auto* app = omni::kit::getDefaultAppWindow();
        auto* windowing = carb::getCachedInterface<carb::windowing::IWindowing>();
        if (app == nullptr || windowing == nullptr || app->getWindow() == nullptr)
        {
            return false;
        }
        if (windowing->getNativeDisplay == nullptr || windowing->getNativeWindow == nullptr)
        {
            return false;
        }
        m_kitDisplay = static_cast<Display*>(windowing->getNativeDisplay(app->getWindow()));
        m_kitWindow = static_cast<Window>(reinterpret_cast<uintptr_t>(windowing->getNativeWindow(app->getWindow())));
        if (m_dpy == nullptr)
        {
            m_dpy = XOpenDisplay(nullptr);
        }
        return m_dpy != nullptr && m_kitWindow != 0;
    }

    bool ensureChild()
    {
        if (!nativeHandles())
        {
            return false;
        }
        if (m_child != 0)
        {
            return true;
        }
        XSetWindowAttributes attrs{};
        attrs.override_redirect = True;
        attrs.background_pixel = BlackPixel(m_dpy, DefaultScreen(m_dpy));
        attrs.event_mask = StructureNotifyMask;
        m_child = XCreateWindow(m_dpy, m_kitWindow, 0, 0, 64, 64, 0, CopyFromParent, InputOutput, CopyFromParent,
                                CWOverrideRedirect | CWBackPixel | CWEventMask, &attrs);
        if (m_child == 0)
        {
            CARB_LOG_WARN("h4ck.browser: could not create the embed child");
            return false;
        }
        XFlush(m_dpy);
        return true;
    }

    void unmapChild()
    {
        if (m_dpy != nullptr && m_child != 0 && m_mapped)
        {
            XUnmapWindow(m_dpy, m_child);
            XFlush(m_dpy);
        }
        m_mapped = false;
        m_haveFocus = false;
        restoreKitFocus();
    }

    void destroyChild()
    {
        unmapChild();
        if (m_dpy != nullptr && m_child != 0)
        {
            XDestroyWindow(m_dpy, m_child);
            XFlush(m_dpy);
        }
        m_child = 0;
    }

    bool tabInFront() const
    {
        if (!m_window || !m_window->isVisible())
        {
            return false;
        }
        if (m_window->getHeight() < 8.f || m_window->getWidth() < 8.f)
        {
            return false;
        }
        if (!m_window->isDocked())
        {
            return true;
        }
        return m_window->isSelectedInDock();
    }

    // The page stays visible while the top bar is used. Top bar menus open at the
    // top left, away from the page, so they do not need to hide it.
    bool menuOpen() const
    {
        return false;
    }

    float dpiScale() const
    {
        const float scale = omni::ui::Workspace::getDpiScale();
        return scale > 0.1f ? scale : 1.f;
    }

    int chromeHeight() const
    {
        return static_cast<int>(std::ceil(28.f * dpiScale()));
    }

    bool queryPointer(int& winX, int& winY, unsigned& mask) const
    {
        if (m_dpy == nullptr || m_kitWindow == 0)
        {
            return false;
        }
        Window rootRet = 0;
        Window childRet = 0;
        int rootX = 0;
        int rootY = 0;
        if (!XQueryPointer(m_dpy, m_kitWindow, &rootRet, &childRet, &rootX, &rootY, &winX, &winY, &mask))
        {
            return false;
        }
        return true;
    }

    bool contentRect(int& x, int& y, int& w, int& h)
    {
        if (!m_window)
        {
            return false;
        }
        const float scale = dpiScale();
        const int chrome = chromeHeight();
        const float winX = m_window->getPositionX();
        const float winY = m_window->getPositionY();
        const float winW = m_window->getWidth() * scale;
        const float winH = m_window->getHeight() * scale;
        float sx = winX;
        float sy = winY + static_cast<float>(chrome);
        float sw = winW;
        float sh = winH - static_cast<float>(chrome);
        bool fromContent = false;
        if (m_content)
        {
            const float cx = m_content->getScreenPositionX();
            const float cy = m_content->getScreenPositionY();
            const float cw = m_content->getComputedWidth();
            const float ch = m_content->getComputedHeight();
            if (cw > 8.f && ch > 8.f)
            {
                sx = cx;
                sy = cy;
                sw = cw * scale;
                sh = ch * scale;
                fromContent = true;
            }
        }
        // Keep the raised X11 overlay out of the title bar and dock tab strip.
        // If the content frame already starts below the window top, trust that inset.
        const float minY = winY + static_cast<float>(chrome);
        if ((!fromContent || sy < winY + 8.f) && sy < minY)
        {
            const float delta = minY - sy;
            sy = minY;
            sh -= delta;
        }
        x = static_cast<int>(sx);
        y = static_cast<int>(sy);
        w = static_cast<int>(sw);
        h = static_cast<int>(sh);
        if (w < 32)
        {
            w = 32;
        }
        if (h < 32)
        {
            h = 32;
        }
        return true;
    }

    bool chromePointer()
    {
        int winX = 0;
        int winY = 0;
        unsigned mask = 0;
        if (!queryPointer(winX, winY, mask) || !m_window)
        {
            return m_chromeDrag;
        }
        const bool button = (mask & Button1Mask) != 0;
        if (m_chromeDrag)
        {
            if (!button)
            {
                m_chromeDrag = false;
            }
            return m_chromeDrag;
        }
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;
        if (!contentRect(x, y, w, h))
        {
            return false;
        }
        const float scale = dpiScale();
        const int winLeft = static_cast<int>(m_window->getPositionX());
        const int winTop = static_cast<int>(m_window->getPositionY());
        const int winRight = winLeft + static_cast<int>(m_window->getWidth() * scale);
        const int chromeTop = std::min(winTop, y - chromeHeight());
        const bool inWindowX = winX >= winLeft && winX < winRight;
        const bool onChrome = inWindowX && winY >= chromeTop && winY < y;
        if (onChrome && button)
        {
            m_chromeDrag = true;
        }
        return onChrome;
    }

    void applyGeometry()
    {
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;
        if (!contentRect(x, y, w, h) || !ensureChild())
        {
            return;
        }
        if (x == m_x && y == m_y && w == m_w && h == m_h && m_mapped)
        {
            fillNested();
            return;
        }
        XMoveResizeWindow(m_dpy, m_child, x, y, static_cast<unsigned>(w), static_cast<unsigned>(h));
        XRaiseWindow(m_dpy, m_child);
        XFlush(m_dpy);
        m_x = x;
        m_y = y;
        m_w = w;
        m_h = h;
        fillNested();
    }

    void abandonNested()
    {
        // XCloseDisplay() syncs the nested server. If Xephyr is already gone,
        // that raises a fatal X IO error and Kit exits.
        g_nestedErrorDisplay = nullptr;
        m_nested = nullptr;
        m_nestedDisplay = -1;
    }

    void closeNested()
    {
        Display* dpy = m_nested;
        const bool xephyrAlive = m_xephyr > 1 && processAlive(m_xephyr);
        abandonNested();
        if (dpy != nullptr && xephyrAlive)
        {
            XCloseDisplay(dpy);
        }
    }

    bool openNested()
    {
        installNestedXErrorHandler();
        if (m_display < 20 || m_xephyr <= 1 || !processAlive(m_xephyr))
        {
            closeNested();
            return false;
        }
        if (m_nested != nullptr && m_nestedDisplay == m_display)
        {
            return true;
        }
        closeNested();
        char name[16];
        std::snprintf(name, sizeof name, ":%d", m_display);
        m_nested = XOpenDisplay(name);
        if (m_nested != nullptr)
        {
            guardNestedDisplay(m_nested);
        }
        m_nestedDisplay = m_nested != nullptr ? m_display : -1;
        g_nestedErrorDisplay = m_nested;
        return m_nested != nullptr;
    }

    void stretchXephyr()
    {
        if (m_dpy == nullptr || m_child == 0 || m_w < 32 || m_h < 32)
        {
            return;
        }
        const Window xephyr = xephyrWindow();
        if (xephyr == 0 || xephyr == m_child)
        {
            return;
        }
        XWindowAttributes attr{};
        if (XGetWindowAttributes(m_dpy, xephyr, &attr) != 0 && attr.x == 0 && attr.y == 0 && attr.width == m_w &&
            attr.height == m_h)
        {
            return;
        }
        // Parenting Xephyr does not resize it when the overlay changes. The nested
        // screen follows the Xephyr window, so stretch that window to the overlay.
        XMoveResizeWindow(m_dpy, xephyr, 0, 0, static_cast<unsigned>(m_w), static_cast<unsigned>(m_h));
        XFlush(m_dpy);
    }

    void stretchBrowser()
    {
        if (!openNested() || m_w < 32 || m_h < 32)
        {
            return;
        }
        const Window root = DefaultRootWindow(m_nested);
        XWindowAttributes rootAttr{};
        if (XGetWindowAttributes(m_nested, root, &rootAttr) == 0)
        {
            return;
        }
        // Wait until Xephyr has grown the nested screen to the overlay.
        if (rootAttr.width != m_w || rootAttr.height != m_h)
        {
            return;
        }
        Window rootRet = 0;
        Window parentRet = 0;
        Window* children = nullptr;
        unsigned count = 0;
        if (XQueryTree(m_nested, root, &rootRet, &parentRet, &children, &count) == 0 || children == nullptr)
        {
            return;
        }
        Window best = 0;
        int bestArea = 0;
        for (unsigned i = 0; i < count; ++i)
        {
            XWindowAttributes attr{};
            if (XGetWindowAttributes(m_nested, children[i], &attr) == 0 || attr.map_state != IsViewable)
            {
                continue;
            }
            if (attr.width < 64 || attr.height < 64)
            {
                continue;
            }
            const int area = attr.width * attr.height;
            if (area > bestArea)
            {
                bestArea = area;
                best = children[i];
            }
        }
        XFree(children);
        if (best == 0)
        {
            return;
        }
        XWindowAttributes attr{};
        if (XGetWindowAttributes(m_nested, best, &attr) != 0 && attr.x == 0 && attr.y == 0 && attr.width == m_w &&
            attr.height == m_h)
        {
            return;
        }
        XMoveResizeWindow(m_nested, best, 0, 0, static_cast<unsigned>(m_w), static_cast<unsigned>(m_h));
        XRaiseWindow(m_nested, best);
        XFlush(m_nested);
    }

    void fillNested()
    {
        if (!m_mapped || m_xephyr <= 1 || !processAlive(m_xephyr))
        {
            if (m_nested != nullptr)
            {
                abandonNested();
            }
            return;
        }
        stretchXephyr();
        stretchBrowser();
    }

    void mapChild()
    {
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;
        if (!contentRect(x, y, w, h) || !ensureChild())
        {
            return;
        }
        // Once mapped, only onFrame() changes the geometry, after the size has settled.
        if (!m_mapped)
        {
            applyGeometry();
            XMapRaised(m_dpy, m_child);
            XFlush(m_dpy);
            m_mapped = true;
            m_settle.reset();
        }
    }

    Window xephyrWindow() const
    {
        if (m_dpy == nullptr || m_child == 0)
        {
            return 0;
        }
        Window root = 0;
        Window parent = 0;
        Window* children = nullptr;
        unsigned count = 0;
        if (!XQueryTree(m_dpy, m_child, &root, &parent, &children, &count) || children == nullptr)
        {
            return m_child;
        }
        const Window found = count > 0 ? children[0] : m_child;
        XFree(children);
        return found;
    }

    void takeFocus()
    {
        if (m_dpy == nullptr || m_child == 0 || !m_mapped)
        {
            return;
        }
        if (m_window)
        {
            m_window->focus();
            m_window->setExclusiveKeyboard(true);
        }
        const Window target = xephyrWindow();
        XSetInputFocus(m_dpy, target, RevertToParent, CurrentTime);
        XFlush(m_dpy);
        m_haveFocus = true;
    }

    void restoreKitFocus()
    {
        if (m_dpy == nullptr || m_kitWindow == 0)
        {
            return;
        }
        XSetInputFocus(m_dpy, m_kitWindow, RevertToParent, CurrentTime);
        XFlush(m_dpy);
        m_haveFocus = false;
        if (m_window)
        {
            m_window->setExclusiveKeyboard(false);
        }
    }

    bool startXephyr()
    {
        if (m_xephyr > 1 && processAlive(m_xephyr) && m_display >= 20)
        {
            return true;
        }
        cleanupStale();
        m_display = pickDisplay();
        if (m_display < 20 || !ensureChild())
        {
            CARB_LOG_WARN("h4ck.browser: no free display or embed child");
            return false;
        }
        applyGeometry();
        mapChild();
        char display[16];
        char parent[32];
        char screen[32];
        std::snprintf(display, sizeof display, ":%d", m_display);
        std::snprintf(parent, sizeof parent, "%lu", static_cast<unsigned long>(m_child));
        std::snprintf(screen, sizeof screen, "%dx%d", m_w > 0 ? m_w : 800, m_h > 0 ? m_h : 600);
        char* argv[] = { const_cast<char*>("Xephyr"),
                         display,
                         const_cast<char*>("-parent"),
                         parent,
                         const_cast<char*>("-screen"),
                         screen,
                         const_cast<char*>("-resizeable"),
                         const_cast<char*>("-no-host-grab"),
                         const_cast<char*>("-nolisten"),
                         const_cast<char*>("tcp"),
                         const_cast<char*>("-ac"),
                         nullptr };
        m_xephyr = spawnArgv("/usr/bin/Xephyr", argv, nullptr, 0, true);
        if (m_xephyr <= 1)
        {
            CARB_LOG_WARN("h4ck.browser: could not start Xephyr");
            return false;
        }
        m_pgid = m_xephyr;
        if (!waitForSocket(m_display, 4000))
        {
            CARB_LOG_WARN("h4ck.browser: Xephyr display :%d did not appear", m_display);
            stopProcesses();
            return false;
        }
        writeSession(m_display, m_pgid, m_xephyr, m_browser);
        return true;
    }

    bool startBrowser(const std::string& url)
    {
        if (!startXephyr())
        {
            return false;
        }
        char display[16];
        std::snprintf(display, sizeof display, ":%d", m_display);
        std::vector<std::string> envStore;
        std::vector<char*> envPtrs;
        char** env = copyEnviron(display, envStore, envPtrs);
        const std::string profile = profileDirectory();
        std::vector<std::string> args;
        const bool running = m_browser > 1 && processAlive(m_browser);
        // A running Firefox only receives the URL, so that launch needs no VirtualGL.
        // vglrun execs the browser, so m_browser stays the browser's own process.
        if (!running && !m_vglrun.empty())
        {
            // The EGL back end needs no access to the host X display.
            args = { m_vglrun, "-d", "egl" };
        }
        args.push_back(m_browserBin);
        if (!running)
        {
            args.emplace_back("--new-instance");
        }
        args.emplace_back("--profile");
        args.push_back(profile);
        if (!url.empty())
        {
            args.push_back(url);
        }
        else if (!running)
        {
            args.emplace_back("about:blank");
        }
        std::vector<char*> argv;
        for (auto& arg : args)
        {
            argv.push_back(arg.data());
        }
        argv.push_back(nullptr);
        if (running && !url.empty())
        {
            // A second launch with the same profile asks the live Firefox to open the URL.
            spawnArgv(m_browserBin.c_str(), argv.data(), env, m_pgid, false);
            return true;
        }
        if (running)
        {
            return true;
        }
        m_browser = spawnArgv(argv[0], argv.data(), env, m_pgid, false);
        if (m_browser <= 1)
        {
            CARB_LOG_WARN("h4ck.browser: could not start %s", m_browserBin.c_str());
            return false;
        }
        writeSession(m_display, m_pgid, m_xephyr, m_browser);
        m_url = url;
        return true;
    }

    // Kit is closing. Waiting here for Firefox, 1.2 to 1.5 s, held up Kit's renderer, and the graphics driver timed out
    // (Xid 109). So a small shell waits instead, ends what is left, and removes the files of the display.
    void leaveProcesses()
    {
        closeNested();
        if (m_pgid > 1)
        {
            killGroup(m_pgid, SIGTERM);
            const std::string group = std::to_string(m_pgid);
            const std::string display = std::to_string(m_display);
            const std::string session = sessionPath();
            const char* script =
                "i=0; while [ $i -lt 15 ] && kill -0 -- \"-$1\"; do sleep 0.1; i=$((i+1)); done; kill -KILL -- \"-$1\"; "
                "[ \"$2\" -ge 20 ] && rm -f \"/tmp/.X$2-lock\" \"/tmp/.X11-unix/X$2\"; rm -f \"$3\"";
            char* argv[] = { const_cast<char*>("sh"),
                             const_cast<char*>("-c"),
                             const_cast<char*>(script),
                             const_cast<char*>("h4ck-browser-end"),
                             const_cast<char*>(group.c_str()),
                             const_cast<char*>(display.c_str()),
                             const_cast<char*>(session.c_str()),
                             nullptr };
            spawnArgv("/bin/sh", argv, nullptr, 0, true); // Should this fail, cleanupStale() does it at the next start.
        }
        m_browser = -1;
        m_xephyr = -1;
        m_pgid = -1;
        m_display = -1;
    }

    void stopProcesses()
    {
        closeNested();
        if (m_browser > 1)
        {
            ::kill(m_browser, SIGTERM);
        }
        if (m_xephyr > 1)
        {
            ::kill(m_xephyr, SIGTERM);
        }
        killGroup(m_pgid, SIGTERM);
        waitPid(m_browser, 1500);
        waitPid(m_xephyr, 1500);
        if (processAlive(m_browser) || processAlive(m_xephyr) || processAlive(m_pgid))
        {
            killGroup(m_pgid, SIGKILL);
            if (m_browser > 1)
            {
                ::kill(m_browser, SIGKILL);
            }
            if (m_xephyr > 1)
            {
                ::kill(m_xephyr, SIGKILL);
            }
            waitPid(m_browser, 400);
            waitPid(m_xephyr, 400);
        }
        reapPid(m_browser);
        reapPid(m_xephyr);
        if (m_display >= 20)
        {
            char lock[64];
            char sock[64];
            std::snprintf(lock, sizeof lock, "/tmp/.X%d-lock", m_display);
            std::snprintf(sock, sizeof sock, "/tmp/.X11-unix/X%d", m_display);
            ::unlink(lock);
            ::unlink(sock);
        }
        m_browser = -1;
        m_xephyr = -1;
        m_pgid = -1;
        m_display = -1;
        abandonNested();
        clearSessionFile();
    }

    bool showAndStart(const std::string& url)
    {
        if (!m_window)
        {
            build();
        }
        if (m_window)
        {
            m_window->setVisible(true);
            omni::ui::Workspace::showWindow("Browser", true);
            m_window->focus();
        }
        return startBrowser(url);
    }

    std::string statusJson() const
    {
        std::ostringstream out;
        const bool xephyr = m_xephyr > 1 && processAlive(m_xephyr);
        const bool browser = m_browser > 1 && processAlive(m_browser);
        out << "{\"ok\":true,\"display\":" << m_display << ",\"xephyr\":" << (xephyr ? m_xephyr : -1)
            << ",\"browser\":" << (browser ? m_browser : -1) << ",\"width\":" << m_w << ",\"height\":" << m_h
            << ",\"visible\":" << (m_window && m_window->isVisible() ? "true" : "false") << "}\n";
        return out.str();
    }

    // Screenshot and input act on the private nested display only.
    std::string nestedRequest(const std::string& op, const std::string& args)
    {
        if (!openNested())
        {
            return "{\"ok\":false,\"error\":\"browser is not running\"}\n";
        }
        std::string error;
        std::ostringstream reply;
        reply << "{\"ok\":true";
        if (op == "screenshot")
        {
            const std::string path = dataDirectory() + "/browser-screenshot.png";
            int width = 0;
            int height = 0;
            error = h4ck_browser::screenshot(m_nested, path, width, height);
            std::string escaped;
            for (const char c : path)
            {
                if (c == '"' || c == '\\')
                {
                    escaped.push_back('\\');
                }
                escaped.push_back(c);
            }
            reply << ",\"path\":\"" << escaped << "\",\"width\":" << width << ",\"height\":" << height;
        }
        else if (op == "mouse")
        {
            int button = 0;
            int x = 0;
            int y = 0;
            error = std::sscanf(args.c_str(), "%d %d %d", &button, &x, &y) == 3 ?
                        h4ck_browser::mouse(m_nested, button, x, y) :
                        std::string("bad mouse request");
        }
        else if (op == "type")
        {
            error = h4ck_browser::typeText(m_nested, args);
        }
        else
        {
            // "<mods> <keyName>"
            const size_t space = args.find(' ');
            error = space == std::string::npos ?
                        std::string("bad key request") :
                        h4ck_browser::press(m_nested, args.substr(space + 1), std::atoi(args.c_str()));
        }
        if (!error.empty())
        {
            return "{\"ok\":false,\"error\":\"" + error + "\"}\n";
        }
        reply << "}\n";
        return reply.str();
    }

    void serveRequests()
    {
        if (m_harness == nullptr)
        {
            return;
        }
        char action[32];
        char url[2048];
        if (m_harness->takeBrowserRequest(action, static_cast<int>(sizeof action), url, static_cast<int>(sizeof url)) == 0)
        {
            return;
        }
        const std::string op = action;
        std::string result = "{\"ok\":false,\"error\":\"unknown browser command\"}\n";
        if (op == "open")
        {
            if (showAndStart(url))
            {
                result = statusJson();
            }
            else
            {
                result = "{\"ok\":false,\"error\":\"browser did not start\"}\n";
            }
        }
        else if (op == "status")
        {
            result = statusJson();
        }
        else if (op == "screenshot" || op == "mouse" || op == "type" || op == "press")
        {
            result = nestedRequest(op, url);
        }
        m_harness->finishBrowserRequest(result.c_str());
    }

    void onFrame()
    {
        serveRequests();
        if (!m_window)
        {
            return;
        }
        chromePointer();                  // updates m_chromeDrag on press
        const bool chrome = m_chromeDrag; // hide only while dragging the title bar
        const bool show = tabInFront() && !menuOpen() && !chrome;
        if (!show)
        {
            if (m_mapped)
            {
                unmapChild();
            }
            else if (chrome && m_haveFocus)
            {
                restoreKitFocus();
            }
            if (m_xephyr <= 1 || !processAlive(m_xephyr))
            {
                if (tabInFront() && !menuOpen())
                {
                    startBrowser(m_url);
                }
            }
            return;
        }
        if (m_xephyr <= 1 || !processAlive(m_xephyr))
        {
            startBrowser(m_url);
        }
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;
        contentRect(x, y, w, h);
        ++m_frame;
        if (m_mapped && (x != m_x || y != m_y || w != m_w || h != m_h))
        {
            int mouseX = 0;
            int mouseY = 0;
            unsigned mask = 0;
            const bool down = queryPointer(mouseX, mouseY, mask) && (mask & Button1Mask) != 0;
            if (m_settle.step(m_frame, { x, y, w, h }, down, mouseX, mouseY))
            {
                applyGeometry();
            }
        }
        else
        {
            m_settle.reset();
        }
        mapChild();
        fillNested();
        const bool focused = m_window->getFocused();
        if (focused && !m_haveFocus)
        {
            takeFocus();
        }
        else if (!focused && m_haveFocus)
        {
            restoreKitFocus();
        }
        if (m_browser > 1)
        {
            reapPid(m_browser);
        }
        if (m_xephyr > 1)
        {
            reapPid(m_xephyr);
        }
    }

    h4ck::IHarness* m_harness = nullptr;
    std::shared_ptr<omni::ui::Window> m_window;
    std::shared_ptr<omni::ui::Frame> m_content;
    carb::eventdispatcher::ObserverGuard m_update;
    Display* m_dpy = nullptr;
    Display* m_nested = nullptr;
    Display* m_kitDisplay = nullptr;
    Window m_kitWindow = 0;
    Window m_child = 0;
    std::string m_browserBin = "/usr/bin/firefox";
    std::string m_vglrun;
    std::string m_url;
    pid_t m_xephyr = -1;
    pid_t m_browser = -1;
    pid_t m_pgid = -1;
    int m_display = -1;
    int m_nestedDisplay = -1;
    int m_x = 0;
    int m_y = 0;
    int m_w = 0;
    int m_h = 0;
    int m_frame = 0;
    h4ck::ResizeSettle m_settle;
    bool m_mapped = false;
    bool m_haveFocus = false;
    bool m_chromeDrag = false;
};

const carb::PluginImplDesc kPluginImpl = {
    "h4ck.browser.plugin",
    "Browser window.",
    "NVIDIA",
    carb::PluginHotReload::eDisabled,
    "dev",
};

} // namespace

CARB_PLUGIN_IMPL(kPluginImpl, BrowserExtension)
CARB_PLUGIN_IMPL_DEPS(omni::kit::IApp, omni::kit::IAppWindowFactory, carb::logging::ILogging, carb::windowing::IWindowing,
                      h4ck::IHarness)

void fillInterface(BrowserExtension&)
{
}
