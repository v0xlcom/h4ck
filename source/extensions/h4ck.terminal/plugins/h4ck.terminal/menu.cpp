#include "menu.h"

#include <h4ck/core/IHarness.h>

#include <carb/Framework.h>
#include <carb/eventdispatcher/IEventDispatcher.h>
#include <carb/logging/Log.h>
#include <carb/settings/ISettings.h>
#include <carb/windowing/IWindowing.h>

#include <omni/kit/IApp.h>
#include <omni/kit/IAppWindow.h>
#include <omni/ui/Window.h>
#include <omni/ui/Workspace.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <spawn.h>
#include <string>
#include <unistd.h>

extern char** environ;

namespace
{

carb::eventdispatcher::ObserverGuard g_layoutTick;
bool g_layoutDone = false;
bool g_consoleDocked = false;
bool g_reloading = false;
bool g_titleSet = false;
int g_layoutReady = 0;
int g_consoleTries = 0;
int g_consoleFrame = 0;
bool g_consoleWasVisible = false;

bool testRun()
{
    auto* settings = carb::getCachedInterface<carb::settings::ISettings>();
    return settings != nullptr && settings->getAsBool("/app/isTestRun");
}

std::shared_ptr<omni::ui::Window> asWindow(const std::shared_ptr<omni::ui::WindowHandle>& handle)
{
    return std::static_pointer_cast<omni::ui::Window>(handle);
}

bool reservedWindow(const std::string& title)
{
    return title.empty() || title == "DockSpace" || title == "Terminal" || title == "Console" || title == "Browser" ||
           title.rfind("Debug", 0) == 0;
}

std::shared_ptr<omni::ui::WindowHandle> findShellWindow()
{
    std::shared_ptr<omni::ui::WindowHandle> hidden;
    for (const auto& handle : omni::ui::Workspace::getWindows())
    {
        if (!handle || reservedWindow(handle->getTitle()))
        {
            continue;
        }
        auto window = asWindow(handle);
        if (window && window->isVisible())
        {
            return handle;
        }
        if (!hidden)
        {
            hidden = handle;
        }
    }
    return hidden;
}

void autosaveShells();
void reloadApp();
void dockConsole();

void pollMenuCommands()
{
    auto* settings = carb::getCachedInterface<carb::settings::ISettings>();
    if (settings == nullptr)
    {
        return;
    }
    if (settings->getAsBool("/exts/h4ck/menu/reload"))
    {
        settings->setBool("/exts/h4ck/menu/reload", false);
        reloadApp();
    }
}

h4ck::IHarness* g_menuHarness = nullptr;

void autosaveShells()
{
    if (testRun() || g_menuHarness == nullptr || g_menuHarness->sessionCount() <= 0)
    {
        return;
    }
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    if (now - last < std::chrono::seconds(30))
    {
        return;
    }
    last = now;
    g_menuHarness->saveShells();
}

void setAppTitle()
{
    if (g_titleSet)
    {
        return;
    }
    auto* appWindow = omni::kit::getDefaultAppWindow();
    if (appWindow == nullptr || appWindow->getWindow() == nullptr)
    {
        return;
    }
    auto* windowing = carb::getCachedInterface<carb::windowing::IWindowing>();
    if (windowing == nullptr || windowing->setWindowTitle == nullptr)
    {
        return;
    }
    windowing->setWindowTitle(appWindow->getWindow(), "h4ck");
    g_titleSet = true;
}

void reloadApp()
{
    if (g_reloading)
    {
        return;
    }
    std::string relaunchPath;
    if (const char* root = std::getenv("H4CK_ROOT"); root != nullptr && root[0] != '\0')
    {
        relaunchPath = std::string(root) + "/tools/reload-h4ck.sh";
    }
    else
    {
        char exe[4096];
        const ssize_t n = ::readlink("/proc/self/exe", exe, sizeof(exe) - 1);
        if (n > 0)
        {
            exe[n] = '\0';
            std::string path(exe);
            for (;;)
            {
                const size_t slash = path.rfind('/');
                if (slash == std::string::npos || slash == 0)
                {
                    break;
                }
                path.resize(slash);
                const std::string candidate = path + "/tools/reload-h4ck.sh";
                if (::access(candidate.c_str(), X_OK) == 0)
                {
                    relaunchPath = candidate;
                    break;
                }
            }
        }
    }
    if (relaunchPath.empty() || ::access(relaunchPath.c_str(), X_OK) != 0)
    {
        CARB_LOG_WARN("h4ck reload: tools/reload-h4ck.sh is not executable");
        return;
    }
    const char* relaunch = relaunchPath.c_str();
    g_reloading = true;
    char pidText[32];
    std::snprintf(pidText, sizeof pidText, "%d", static_cast<int>(::getpid()));
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    if (posix_spawn_file_actions_init(&actions) != 0 || posix_spawnattr_init(&attr) != 0)
    {
        g_reloading = false;
        CARB_LOG_WARN("h4ck reload: could not prepare relaunch");
        return;
    }
    const short flags = POSIX_SPAWN_SETSID;
    bool ok = posix_spawnattr_setflags(&attr, flags) == 0;
    ok = ok && posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) == 0;
    ok = ok && posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/tmp/h4ck-reload.log",
                                                O_WRONLY | O_CREAT | O_APPEND, 0644) == 0;
    ok = ok && posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO) == 0;
    ok = ok && posix_spawn_file_actions_addclosefrom_np(&actions, 3) == 0;
    char* argv[] = { const_cast<char*>("reload-h4ck.sh"), pidText, nullptr };
    pid_t child = 0;
    ok = ok && posix_spawn(&child, relaunch, &actions, &attr, argv, environ) == 0;
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    if (!ok)
    {
        g_reloading = false;
        CARB_LOG_WARN("h4ck reload: could not schedule relaunch");
        return;
    }
    auto* app = carb::getCachedInterface<omni::kit::IApp>();
    if (app != nullptr)
    {
        app->postUncancellableQuit(0);
    }
}

void dockDefault()
{
    auto dock = omni::ui::Workspace::getWindow("DockSpace");
    auto spaces = omni::ui::Workspace::getWindow("Terminal");
    auto terminal = findShellWindow();
    if (spaces)
    {
        spaces->undock();
    }
    if (terminal)
    {
        terminal->undock();
        auto terminalWindow = asWindow(terminal);
        if (terminalWindow)
        {
            terminalWindow->setVisible(true);
        }
    }
    if (spaces && dock)
    {
        spaces->dockIn(dock, omni::ui::WindowHandle::DockPosition::eSame, 0.5f);
        dockConsole();
    }
    if (terminal && spaces)
    {
        terminal->dockIn(spaces, omni::ui::WindowHandle::DockPosition::eRight, 0.78f);
    }
    else if (terminal && dock)
    {
        terminal->dockIn(dock, omni::ui::WindowHandle::DockPosition::eSame, 0.5f);
    }
}

bool consoleSpansBottom()
{
    auto console = omni::ui::Workspace::getWindow("Console");
    if (!console || !console->isDocked())
    {
        return false;
    }
    if (omni::ui::Workspace::getDockPosition(console->getDockId()) != omni::ui::WindowHandle::DockPosition::eBottom)
    {
        return false;
    }
    const float width = omni::ui::Workspace::getDockIdWidth(console->getDockId());
    const float main = omni::ui::Workspace::getMainWindowWidth();
    return main <= 1.f || width + 8.f >= main;
}

void dockConsole()
{
    auto console = omni::ui::Workspace::getWindow("Console");
    if (!console)
    {
        return;
    }
    if (consoleSpansBottom())
    {
        g_consoleDocked = true;
        return;
    }
    auto windowNow = asWindow(console);
    const bool visibleNow = windowNow && windowNow->isVisible();
    if (visibleNow && !g_consoleWasVisible)
    {
        g_consoleTries = 0;
    }
    g_consoleWasVisible = visibleNow;
    if (g_consoleTries >= 6 || (++g_consoleFrame % 15) != 1)
    {
        return;
    }
    auto dock = omni::ui::Workspace::getWindow("DockSpace");
    auto spaces = omni::ui::Workspace::getWindow("Terminal");
    std::shared_ptr<omni::ui::WindowHandle> anchor = spaces && spaces->isDocked() ? spaces : dock;
    if (!anchor)
    {
        return;
    }
    const float anchorWidth = omni::ui::Workspace::getDockIdWidth(anchor->getDockId());
    const float main = omni::ui::Workspace::getMainWindowWidth();
    if (main > 1.f && anchorWidth + 8.f < main)
    {
        return;
    }
    ++g_consoleTries;
    console->dockIn(anchor, omni::ui::WindowHandle::DockPosition::eBottom, 0.5f);
}

// h4ck.console is loading the saved layout. Docking anything now would undo it.
bool restoringSavedLayout()
{
    auto* settings = carb::getCachedInterface<carb::settings::ISettings>();
    if (settings == nullptr || !settings->getAsBool("/exts/h4ck/layout/restoring"))
    {
        return false;
    }
    // The saved layout places Terminal and Console, so the default docking is not needed afterwards.
    g_layoutDone = true;
    g_consoleTries = 6;
    auto console = omni::ui::Workspace::getWindow("Console");
    auto window = console ? asWindow(console) : nullptr;
    g_consoleWasVisible = window && window->isVisible();
    return true;
}

void tickLayout()
{
    setAppTitle();
    pollMenuCommands();
    if (restoringSavedLayout())
    {
        return;
    }
    if (!g_layoutDone)
    {
        auto spaces = omni::ui::Workspace::getWindow("Terminal");
        auto dock = omni::ui::Workspace::getWindow("DockSpace");
        if (spaces && dock && ++g_layoutReady >= 2)
        {
            if (g_layoutReady == 2)
            {
                dockDefault();
            }
            else if (!spaces->isDocked())
            {
                spaces->dockIn(dock, omni::ui::WindowHandle::DockPosition::eSame, 0.5f);
            }
            if (spaces->isDocked() || g_layoutReady > 45)
            {
                g_layoutDone = true;
            }
        }
        return;
    }
    dockConsole();
    autosaveShells();
}

} // namespace

namespace h4ck
{

void installAppMenu(IHarness* harness)
{
    g_menuHarness = harness;
    auto* dispatcher = carb::getCachedInterface<carb::eventdispatcher::IEventDispatcher>();
    if (dispatcher != nullptr)
    {
        g_layoutTick = dispatcher->observeEvent(carb::RStringKey("h4ck.terminal.layout"), 0, omni::kit::kGlobalEventUpdate,
                                                [](const carb::eventdispatcher::Event&) { tickLayout(); });
    }
}

void removeAppMenu()
{
    g_layoutTick.reset();
}

} // namespace h4ck
