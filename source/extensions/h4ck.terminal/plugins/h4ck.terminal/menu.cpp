#include "menu.h"

#include <h4ck/core/IHarness.h>

#include <carb/Framework.h>
#include <carb/dictionary/IDictionary.h>
#include <carb/dictionary/ISerializer.h>
#include <carb/eventdispatcher/IEventDispatcher.h>
#include <carb/logging/Log.h>
#include <carb/settings/ISettings.h>
#include <carb/windowing/IWindowing.h>

#include <omni/kit/IApp.h>
#include <omni/kit/IAppWindow.h>
#include <omni/ui/Button.h>
#include <omni/ui/HStack.h>
#include <omni/ui/Label.h>
#include <omni/ui/Menu.h>
#include <omni/ui/MenuBar.h>
#include <omni/ui/MenuDelegate.h>
#include <omni/ui/MenuItem.h>
#include <omni/ui/Spacer.h>
#include <omni/ui/StyleContainer.h>
#include <omni/ui/VStack.h>
#include <omni/ui/Window.h>
#include <omni/ui/Workspace.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <spawn.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

extern char** environ;

namespace
{

std::shared_ptr<omni::ui::Window> g_menuWindow;
carb::eventdispatcher::ObserverGuard g_layoutTick;
bool g_layoutDone = false;
bool g_consoleDocked = false;
bool g_consolePlaced = false;
bool g_reloading = false;
bool g_titleSet = false;
int g_layoutReady = 0;
int g_menuPhase = 0;
int g_menuDocks = 0;
int g_consoleTries = 0;
int g_consoleFrame = 0;
bool g_menuLogged = false;

std::string layoutPath()
{
    const char* home = std::getenv("HOME");
    const std::string root = home != nullptr && home[0] != '\0' ? home : "/tmp";
    const std::string dir = root + "/.local/share/h4ck";
    mkdir((root + "/.local").c_str(), 0755);
    mkdir((root + "/.local/share").c_str(), 0755);
    mkdir(dir.c_str(), 0755);
    return dir + "/layout.json";
}

const char* positionName(omni::ui::WindowHandle::DockPosition position)
{
    using DockPosition = omni::ui::WindowHandle::DockPosition;
    switch (position)
    {
        case DockPosition::eLeft: return "left";
        case DockPosition::eRight: return "right";
        case DockPosition::eTop: return "top";
        case DockPosition::eBottom: return "bottom";
        default: return "";
    }
}

bool positionFromName(const char* name, omni::ui::WindowHandle::DockPosition& position)
{
    using DockPosition = omni::ui::WindowHandle::DockPosition;
    if (name == nullptr)
    {
        return false;
    }
    if (std::strcmp(name, "left") == 0)
    {
        position = DockPosition::eLeft;
        return true;
    }
    if (std::strcmp(name, "right") == 0)
    {
        position = DockPosition::eRight;
        return true;
    }
    if (std::strcmp(name, "top") == 0)
    {
        position = DockPosition::eTop;
        return true;
    }
    if (std::strcmp(name, "bottom") == 0)
    {
        position = DockPosition::eBottom;
        return true;
    }
    return false;
}

constexpr const char* kReapplyAfterShellRestore = "/exts/h4ck/layout/reapplyAfterShellRestore";
constexpr const char* kLayoutReady = "/exts/h4ck/layout/ready";
constexpr const char* kHasTerminal = "/exts/h4ck/layout/hasTerminal";
constexpr const char* kTerminalDocked = "/exts/h4ck/layout/terminalDocked";
constexpr const char* kTerminalRatio = "/exts/h4ck/layout/terminalRatio";
constexpr const char* kTerminalPosition = "/exts/h4ck/layout/terminalPosition";
constexpr const char* kTerminalX = "/exts/h4ck/layout/terminalX";
constexpr const char* kTerminalY = "/exts/h4ck/layout/terminalY";
constexpr const char* kTerminalW = "/exts/h4ck/layout/terminalW";
constexpr const char* kTerminalH = "/exts/h4ck/layout/terminalH";
constexpr const char* kHasConsole = "/exts/h4ck/layout/hasConsole";
constexpr const char* kConsoleDocked = "/exts/h4ck/layout/consoleDocked";
constexpr const char* kConsoleRatio = "/exts/h4ck/layout/consoleRatio";
constexpr const char* kConsolePosition = "/exts/h4ck/layout/consolePosition";
constexpr const char* kConsoleX = "/exts/h4ck/layout/consoleX";
constexpr const char* kConsoleY = "/exts/h4ck/layout/consoleY";
constexpr const char* kConsoleW = "/exts/h4ck/layout/consoleW";
constexpr const char* kConsoleH = "/exts/h4ck/layout/consoleH";

void publishLayout(bool hasTerminal,
                   bool terminalDocked,
                   float terminalRatio,
                   const char* terminalPosition,
                   float tx,
                   float ty,
                   float tw,
                   float th,
                   bool hasConsole,
                   bool consoleDocked,
                   float consoleRatio,
                   const char* consolePosition,
                   float cx,
                   float cy,
                   float cw,
                   float ch)
{
    auto* settings = carb::getCachedInterface<carb::settings::ISettings>();
    if (settings == nullptr)
    {
        return;
    }
    settings->setBool(kLayoutReady, true);
    settings->setBool(kHasTerminal, hasTerminal);
    settings->setBool(kTerminalDocked, terminalDocked);
    settings->setFloat(kTerminalRatio, terminalRatio);
    settings->setString(kTerminalPosition, terminalPosition != nullptr ? terminalPosition : "right");
    settings->setFloat(kTerminalX, tx);
    settings->setFloat(kTerminalY, ty);
    settings->setFloat(kTerminalW, tw);
    settings->setFloat(kTerminalH, th);
    settings->setBool(kHasConsole, hasConsole);
    settings->setBool(kConsoleDocked, consoleDocked);
    settings->setFloat(kConsoleRatio, consoleRatio);
    settings->setString(kConsolePosition, consolePosition != nullptr ? consolePosition : "bottom");
    settings->setFloat(kConsoleX, cx);
    settings->setFloat(kConsoleY, cy);
    settings->setFloat(kConsoleW, cw);
    settings->setFloat(kConsoleH, ch);
}

float clampRatio(float ratio)
{
    if (ratio < 0.05f)
    {
        return 0.05f;
    }
    if (ratio > 0.95f)
    {
        return 0.95f;
    }
    return ratio;
}

std::shared_ptr<omni::ui::Window> asWindow(const std::shared_ptr<omni::ui::WindowHandle>& handle)
{
    return std::static_pointer_cast<omni::ui::Window>(handle);
}

bool reservedWindow(const std::string& title)
{
    return title.empty() || title == "DockSpace" || title == "Terminal" || title == "Console" || title == "Browser" ||
           title == "h4ck" || title.rfind("Debug", 0) == 0;
}

void dockExtraShellTabs(const std::shared_ptr<omni::ui::WindowHandle>& anchor)
{
    if (!anchor)
    {
        return;
    }
    for (const auto& handle : omni::ui::Workspace::getWindows())
    {
        if (!handle || handle == anchor || reservedWindow(handle->getTitle()))
        {
            continue;
        }
        if (handle->getDockId() != anchor->getDockId())
        {
            handle->dockIn(anchor, omni::ui::WindowHandle::DockPosition::eSame, 0.5f);
        }
    }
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

bool nodeContains(uint32_t node, uint32_t target, int depth)
{
    if (depth > 16 || node == 0)
    {
        return false;
    }
    if (node == target)
    {
        return true;
    }
    uint32_t first = 0;
    uint32_t second = 0;
    if (!omni::ui::Workspace::getDockNodeChildrenId(node, first, second))
    {
        return false;
    }
    return nodeContains(first, target, depth + 1) || nodeContains(second, target, depth + 1);
}

bool findSplit(uint32_t moved, uint32_t other, omni::ui::WindowHandle::DockPosition& position, float& ratio)
{
    uint32_t node = moved;
    for (int depth = 0; depth < 16; ++depth)
    {
        const uint32_t parent = omni::ui::Workspace::getParentDockId(node);
        if (parent == 0 || parent == node)
        {
            return false;
        }
        uint32_t first = 0;
        uint32_t second = 0;
        if (!omni::ui::Workspace::getDockNodeChildrenId(parent, first, second))
        {
            return false;
        }
        const uint32_t sibling = node == first ? second : first;
        if (sibling == other || nodeContains(sibling, other, 0))
        {
            position = omni::ui::Workspace::getDockPosition(node);
            const float movedW = omni::ui::Workspace::getDockIdWidth(node);
            const float otherW = omni::ui::Workspace::getDockIdWidth(sibling);
            const float movedH = omni::ui::Workspace::getDockIdHeight(node);
            const float otherH = omni::ui::Workspace::getDockIdHeight(sibling);
            float share = 0.5f;
            if (position == omni::ui::WindowHandle::DockPosition::eLeft ||
                position == omni::ui::WindowHandle::DockPosition::eRight)
            {
                const float sum = movedW + otherW;
                if (sum > 1.f)
                {
                    share = movedW / sum;
                }
            }
            else if (position == omni::ui::WindowHandle::DockPosition::eTop ||
                     position == omni::ui::WindowHandle::DockPosition::eBottom)
            {
                const float sum = movedH + otherH;
                if (sum > 1.f)
                {
                    share = movedH / sum;
                }
            }
            else
            {
                return false;
            }
            ratio = clampRatio(share);
            return true;
        }
        node = parent;
    }
    return false;
}

bool saveLayoutFile(bool announce = true);
bool applyLayoutFile();
void autosaveLayout();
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
    if (settings->getAsBool("/exts/h4ck/menu/saveLayout"))
    {
        settings->setBool("/exts/h4ck/menu/saveLayout", false);
        saveLayoutFile();
    }
    if (settings->getAsBool("/exts/h4ck/menu/reload"))
    {
        settings->setBool("/exts/h4ck/menu/reload", false);
        reloadApp();
    }
}

struct Pane
{
    bool visible = true;
    float x = 0.f;
    float y = 0.f;
    float width = 0.f;
    float height = 0.f;
    bool docked = false;
    int dockOrder = 0;
    bool selected = false;
};

bool readBool(carb::dictionary::IDictionary* dict, const carb::dictionary::Item* root, const char* path, bool& out)
{
    const carb::dictionary::Item* item = dict->getItem(root, path);
    if (item == nullptr)
    {
        return false;
    }
    out = dict->getAsBool(item);
    return true;
}

bool readFloat(carb::dictionary::IDictionary* dict, const carb::dictionary::Item* root, const char* path, float& out)
{
    const carb::dictionary::Item* item = dict->getItem(root, path);
    if (item == nullptr)
    {
        return false;
    }
    out = dict->getAsFloat(item);
    return true;
}

bool readInt(carb::dictionary::IDictionary* dict, const carb::dictionary::Item* root, const char* path, int& out)
{
    const carb::dictionary::Item* item = dict->getItem(root, path);
    if (item == nullptr)
    {
        return false;
    }
    out = dict->getAsInt(item);
    return true;
}

bool readPane(carb::dictionary::IDictionary* dict, const carb::dictionary::Item* root, const char* prefix, Pane& pane)
{
    const std::string base = prefix;
    int order = 0;
    if (!readBool(dict, root, (base + "/visible").c_str(), pane.visible) ||
        !readFloat(dict, root, (base + "/x").c_str(), pane.x) ||
        !readFloat(dict, root, (base + "/y").c_str(), pane.y) ||
        !readFloat(dict, root, (base + "/width").c_str(), pane.width) ||
        !readFloat(dict, root, (base + "/height").c_str(), pane.height) ||
        !readBool(dict, root, (base + "/docked").c_str(), pane.docked) ||
        !readInt(dict, root, (base + "/dockOrder").c_str(), order) ||
        !readBool(dict, root, (base + "/selected").c_str(), pane.selected))
    {
        return false;
    }
    pane.dockOrder = order;
    return true;
}

void writePane(carb::dictionary::IDictionary* dict, carb::dictionary::Item* root, const char* prefix, const Pane& pane)
{
    const std::string base = prefix;
    dict->makeBoolAtPath(root, (base + "/visible").c_str(), pane.visible);
    dict->makeFloatAtPath(root, (base + "/x").c_str(), pane.x);
    dict->makeFloatAtPath(root, (base + "/y").c_str(), pane.y);
    dict->makeFloatAtPath(root, (base + "/width").c_str(), pane.width);
    dict->makeFloatAtPath(root, (base + "/height").c_str(), pane.height);
    dict->makeBoolAtPath(root, (base + "/docked").c_str(), pane.docked);
    dict->makeIntAtPath(root, (base + "/dockOrder").c_str(), pane.dockOrder);
    dict->makeBoolAtPath(root, (base + "/selected").c_str(), pane.selected);
}

Pane capturePane(const std::shared_ptr<omni::ui::WindowHandle>& handle)
{
    Pane pane;
    pane.x = handle->getPositionX();
    pane.y = handle->getPositionY();
    pane.width = handle->getWidth();
    pane.height = handle->getHeight();
    pane.docked = handle->isDocked();
    pane.dockOrder = handle->getDockOrder();
    pane.selected = handle->isSelectedInDock();
    auto window = asWindow(handle);
    if (window)
    {
        pane.visible = window->isVisible();
    }
    return pane;
}

void placeFloating(const std::shared_ptr<omni::ui::WindowHandle>& handle, const Pane& pane)
{
    handle->undock();
    handle->setPositionX(pane.x);
    handle->setPositionY(pane.y);
    if (pane.width > 1.f)
    {
        handle->setWidth(pane.width);
    }
    if (pane.height > 1.f)
    {
        handle->setHeight(pane.height);
    }
}

void showPane(const char* title, const Pane& pane, const std::shared_ptr<omni::ui::WindowHandle>& handle)
{
    if (!pane.visible)
    {
        h4ck::HideKeepsShell keep;
        omni::ui::Workspace::showWindow(title, false);
        return;
    }
    omni::ui::Workspace::showWindow(title, true);
    if (pane.selected && handle)
    {
        handle->focus();
    }
}

bool saveLayoutFile(bool announce)
{
    auto spaces = omni::ui::Workspace::getWindow("Terminal");
    auto terminal = findShellWindow();
    if (!spaces)
    {
        CARB_LOG_WARN("h4ck layout: Terminal is not open");
        return false;
    }
    auto* dict = carb::getCachedInterface<carb::dictionary::IDictionary>();
    auto* framework = carb::getFramework();
    if (dict == nullptr || framework == nullptr)
    {
        return false;
    }
    auto* serializer = framework->tryAcquireInterface<carb::dictionary::ISerializer>("carb.dictionary.serializer-json.plugin");
    if (serializer == nullptr)
    {
        return false;
    }
    carb::dictionary::Item* root = dict->createItem(nullptr, "", carb::dictionary::ItemType::eDictionary);
    auto* app = omni::kit::getDefaultAppWindow();
    if (app != nullptr)
    {
        dict->makeIntAtPath(root, "appWidth", static_cast<int32_t>(app->getWidth()));
        dict->makeIntAtPath(root, "appHeight", static_cast<int32_t>(app->getHeight()));
    }
    writePane(dict, root, "terminals", capturePane(spaces));
    bool terminalDocked = false;
    float terminalRatio = 0.78f;
    const char* terminalPosition = "right";
    float tx = 0.f;
    float ty = 0.f;
    float tw = 0.f;
    float th = 0.f;
    if (terminal)
    {
        const Pane terminalPane = capturePane(terminal);
        writePane(dict, root, "terminal", terminalPane);
        tx = terminalPane.x;
        ty = terminalPane.y;
        tw = terminalPane.width;
        th = terminalPane.height;
        terminalDocked = terminal->isDocked();
        const bool bothDocked = spaces->isDocked() && terminalDocked;
        const bool tabs = bothDocked && spaces->getDockId() != 0 && spaces->getDockId() == terminal->getDockId();
        dict->makeBoolAtPath(root, "tabs", tabs);
        if (bothDocked && !tabs)
        {
            omni::ui::WindowHandle::DockPosition position = omni::ui::WindowHandle::DockPosition::eRight;
            float ratio = 0.78f;
            if (findSplit(terminal->getDockId(), spaces->getDockId(), position, ratio))
            {
                terminalPosition = positionName(position);
                terminalRatio = ratio;
                dict->makeStringAtPath(root, "splitPosition", terminalPosition);
                dict->makeFloatAtPath(root, "splitRatio", terminalRatio);
            }
        }
    }
    auto console = omni::ui::Workspace::getWindow("Console");
    bool consoleDocked = false;
    float consoleRatio = 0.22f;
    const char* consolePosition = "bottom";
    float cx = 0.f;
    float cy = 0.f;
    float cw = 0.f;
    float ch = 0.f;
    if (console)
    {
        const Pane consolePane = capturePane(console);
        writePane(dict, root, "console", consolePane);
        cx = consolePane.x;
        cy = consolePane.y;
        cw = consolePane.width;
        ch = consolePane.height;
        consoleDocked = console->isDocked();
        if (consoleDocked)
        {
            omni::ui::WindowHandle::DockPosition position = omni::ui::WindowHandle::DockPosition::eBottom;
            float ratio = 0.22f;
            if (findSplit(console->getDockId(), spaces->getDockId(), position, ratio))
            {
                consolePosition = positionName(position);
                consoleRatio = ratio;
                dict->makeStringAtPath(root, "consoleSplit", consolePosition);
                dict->makeFloatAtPath(root, "consoleRatio", consoleRatio);
            }
        }
    }
    auto browser = omni::ui::Workspace::getWindow("Browser");
    if (browser)
    {
        writePane(dict, root, "browser", capturePane(browser));
    }
    publishLayout(terminal != nullptr, terminalDocked, terminalRatio, terminalPosition, tx, ty, tw, th, console != nullptr,
                  consoleDocked, consoleRatio, consolePosition, cx, cy, cw, ch);
    const char* text = serializer->createStringBufferFromDictionary(root, carb::dictionary::SerializerOptions(0));
    dict->destroyItem(root);
    if (text == nullptr)
    {
        return false;
    }
    const std::string path = layoutPath();
    const std::string tmp = path + ".tmp";
    FILE* file = std::fopen(tmp.c_str(), "w");
    bool ok = false;
    if (file != nullptr)
    {
        ok = std::fputs(text, file) >= 0 && std::fclose(file) == 0;
        if (ok)
        {
            ok = std::rename(tmp.c_str(), path.c_str()) == 0;
        }
    }
    serializer->destroyStringBuffer(text);
    if (!ok)
    {
        CARB_LOG_WARN("h4ck layout: could not write %s", path.c_str());
    }
    else if (announce)
    {
        CARB_LOG_INFO("h4ck layout: saved %s", path.c_str());
    }
    return ok;
}

h4ck::IHarness* g_menuHarness = nullptr;

void autosaveShells()
{
    if (g_menuHarness == nullptr || g_menuHarness->sessionCount() <= 0)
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

void autosaveLayout()
{
    auto spaces = omni::ui::Workspace::getWindow("Terminal");
    auto shell = findShellWindow();
    if (!spaces || !shell || !spaces->isDocked() || !shell->isDocked())
    {
        return;
    }
    char signature[160];
    std::snprintf(signature, sizeof signature, "%u:%u:%.0f:%.0f:%.0f:%.0f", spaces->getDockId(), shell->getDockId(),
                  shell->getPositionX(), shell->getPositionY(), shell->getWidth(), shell->getHeight());
    static std::string pending;
    static std::string saved;
    static int stable = 0;
    if (signature == saved)
    {
        pending.clear();
        stable = 0;
        return;
    }
    if (pending != signature)
    {
        pending = signature;
        stable = 0;
        return;
    }
    if (++stable < 30)
    {
        return;
    }
    if (saveLayoutFile(false))
    {
        saved = pending;
        pending.clear();
        stable = 0;
    }
}

void tryReapplyLayoutAfterShellRestore()
{
    auto* settings = carb::getCachedInterface<carb::settings::ISettings>();
    if (settings == nullptr || !settings->getAsBool(kReapplyAfterShellRestore))
    {
        return;
    }
    auto spaces = omni::ui::Workspace::getWindow("Terminal");
    auto shell = findShellWindow();
    if (!spaces || !shell || !spaces->isDocked() || !shell->isDocked())
    {
        return;
    }
    static int stable = 0;
    char signature[160];
    std::snprintf(signature, sizeof signature, "%u:%u:%.0f:%.0f", spaces->getDockId(), shell->getDockId(),
                  shell->getWidth(), shell->getHeight());
    static std::string pending;
    if (pending != signature)
    {
        pending = signature;
        stable = 0;
        return;
    }
    if (++stable < 30)
    {
        return;
    }
    if (applyLayoutFile())
    {
        settings->setBool(kReapplyAfterShellRestore, false);
        pending.clear();
        stable = 0;
    }
}

bool applyLayoutFile()
{
    auto spaces = omni::ui::Workspace::getWindow("Terminal");
    auto terminal = findShellWindow();
    auto dock = omni::ui::Workspace::getWindow("DockSpace");
    if (!spaces || !dock)
    {
        return false;
    }
    std::ifstream in(layoutPath());
    if (!in)
    {
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto* dict = carb::getCachedInterface<carb::dictionary::IDictionary>();
    auto* framework = carb::getFramework();
    if (dict == nullptr || framework == nullptr)
    {
        return false;
    }
    auto* serializer = framework->tryAcquireInterface<carb::dictionary::ISerializer>("carb.dictionary.serializer-json.plugin");
    if (serializer == nullptr)
    {
        return false;
    }
    carb::dictionary::Item* root = serializer->createDictionaryFromStringBuffer(text.c_str(), text.size());
    if (root == nullptr)
    {
        return false;
    }
    Pane spacesPane;
    Pane terminalPane;
    Pane consolePane;
    Pane browserPane;
    const bool spacesOk = readPane(dict, root, "terminals", spacesPane) || readPane(dict, root, "spaces", spacesPane);
    const bool terminalOk = readPane(dict, root, "terminal", terminalPane);
    const bool consoleOk = readPane(dict, root, "console", consolePane);
    const bool browserOk = readPane(dict, root, "browser", browserPane);
    const bool panes = spacesOk;
    bool tabs = false;
    readBool(dict, root, "tabs", tabs);
    int appWidth = 0;
    int appHeight = 0;
    readInt(dict, root, "appWidth", appWidth);
    readInt(dict, root, "appHeight", appHeight);
    const carb::dictionary::Item* splitItem = dict->getItem(root, "splitPosition");
    const char* splitName = splitItem != nullptr ? dict->getStringBuffer(splitItem) : nullptr;
    omni::ui::WindowHandle::DockPosition splitPosition = omni::ui::WindowHandle::DockPosition::eRight;
    const bool hasSplit = positionFromName(splitName, splitPosition);
    float splitRatio = 0.78f;
    if (hasSplit)
    {
        readFloat(dict, root, "splitRatio", splitRatio);
        splitRatio = clampRatio(splitRatio);
    }
    float consoleRatio = 0.22f;
    readFloat(dict, root, "consoleRatio", consoleRatio);
    consoleRatio = clampRatio(consoleRatio);
    const carb::dictionary::Item* consoleSplitItem = dict->getItem(root, "consoleSplit");
    const char* consoleSplitBuffer = consoleSplitItem != nullptr ? dict->getStringBuffer(consoleSplitItem) : nullptr;
    const std::string consoleSplitName = consoleSplitBuffer != nullptr ? consoleSplitBuffer : "bottom";
    omni::ui::WindowHandle::DockPosition consolePosition = omni::ui::WindowHandle::DockPosition::eBottom;
    const bool hasConsoleSplit = positionFromName(consoleSplitName.c_str(), consolePosition);
    publishLayout(terminalOk, terminalOk && terminalPane.docked, splitRatio, splitName != nullptr ? splitName : "right",
                  terminalPane.x, terminalPane.y, terminalPane.width, terminalPane.height, consoleOk, consoleOk && consolePane.docked,
                  consoleRatio, consoleSplitName.c_str(), consolePane.x, consolePane.y, consolePane.width, consolePane.height);
    dict->destroyItem(root);
    if (!panes)
    {
        return false;
    }
    if (appWidth >= 200 && appHeight >= 200)
    {
        auto* app = omni::kit::getDefaultAppWindow();
        if (app != nullptr)
        {
            app->resize(static_cast<uint32_t>(appWidth), static_cast<uint32_t>(appHeight));
        }
    }
    const bool placeTerminal = terminal && terminalOk;
    auto console = omni::ui::Workspace::getWindow("Console");
    if (spacesPane.docked && placeTerminal && terminalPane.docked && tabs)
    {
        spaces->dockIn(dock, omni::ui::WindowHandle::DockPosition::eSame, 0.5f);
        terminal->dockIn(spaces, omni::ui::WindowHandle::DockPosition::eSame, 0.5f);
        spaces->setDockOrder(spacesPane.dockOrder);
        terminal->setDockOrder(terminalPane.dockOrder);
        dockExtraShellTabs(terminal);
    }
    else if (spacesPane.docked && placeTerminal && terminalPane.docked && hasSplit)
    {
        spaces->dockIn(dock, omni::ui::WindowHandle::DockPosition::eSame, 0.5f);
        if (console && consoleOk && consolePane.docked && hasConsoleSplit)
        {
            console->dockIn(spaces, consolePosition, consoleRatio);
            g_consolePlaced = console->isDocked();
        }
        terminal->dockIn(spaces, splitPosition, splitRatio);
    }
    else
    {
        if (spacesPane.docked)
        {
            spaces->dockIn(dock, omni::ui::WindowHandle::DockPosition::eSame, 0.5f);
        }
        else
        {
            placeFloating(spaces, spacesPane);
        }
        if (placeTerminal && terminalPane.docked)
        {
            terminal->dockIn(dock, omni::ui::WindowHandle::DockPosition::eSame, 0.5f);
        }
        else if (placeTerminal)
        {
            placeFloating(terminal, terminalPane);
        }
    }
    showPane("Terminal", spacesPane, spaces);
    if (placeTerminal)
    {
        const std::string title = terminal->getTitle();
        showPane(title.c_str(), terminalPane, terminal);
    }
    if (console && consoleOk)
    {
        if (!g_consolePlaced)
        {
            if (consolePane.docked && hasConsoleSplit)
            {
                console->dockIn(dock, consolePosition, consoleRatio);
                g_consolePlaced = console->isDocked();
            }
            else if (!consolePane.docked)
            {
                placeFloating(console, consolePane);
                g_consolePlaced = true;
            }
        }
        showPane("Console", consolePane, console);
    }
    auto browser = omni::ui::Workspace::getWindow("Browser");
    if (browser && browserOk)
    {
        if (browserPane.docked)
        {
            browser->dockIn(spaces, omni::ui::WindowHandle::DockPosition::eSame, 0.5f);
        }
        else
        {
            placeFloating(browser, browserPane);
        }
        showPane("Browser", browserPane, browser);
    }
    return true;
}

void dockTerminalDefault()
{
    auto spaces = omni::ui::Workspace::getWindow("Terminal");
    auto dock = omni::ui::Workspace::getWindow("DockSpace");
    if (!spaces)
    {
        return;
    }
    if (dock)
    {
        dockConsole();
        spaces->dockIn(dock, omni::ui::WindowHandle::DockPosition::eLeft, 0.22f);
    }
    else
    {
        auto window = asWindow(spaces);
        if (window)
        {
            window->deferredDockIn("DockSpace");
        }
    }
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

void buildMenuBar()
{
    using omni::ui::Window;
    g_menuWindow = Window::create("h4ck");
    const Window::Flags flags = Window::kWindowFlagNoTitleBar | Window::kWindowFlagNoResize | Window::kWindowFlagNoMove |
                                Window::kWindowFlagNoScrollbar | Window::kWindowFlagNoCollapse | Window::kWindowFlagNoClose |
                                Window::kWindowFlagNoSavedSettings | Window::kWindowFlagNoFocusOnAppearing |
                                Window::kWindowFlagMenuBar;
    g_menuWindow->setFlags(flags);
    g_menuWindow->setNoTabBar(true);
    g_menuWindow->setPaddingX(0.f);
    g_menuWindow->setPaddingY(0.f);
    g_menuWindow->setHeight(1.f);
    auto bar = g_menuWindow->getMenuBar();
    if (!bar)
    {
        CARB_LOG_WARN("h4ck menu: menu bar is missing");
        return;
    }
    bar->setVisible(true);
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

bool spansApp(uint32_t id)
{
    const float width = omni::ui::Workspace::getDockIdWidth(id);
    const float mainWidth = omni::ui::Workspace::getMainWindowWidth();
    if (width < 1.f || mainWidth < 1.f)
    {
        return false;
    }
    return width + 8.f >= mainWidth;
}

void hideMenuChrome()
{
    if (!g_menuWindow)
    {
        return;
    }
    g_menuWindow->setDockTabBarVisible(false);
    g_menuWindow->setDockTabBarEnabled(false);
    g_menuWindow->setNoTabBar(true);
}

bool menuNodeAlone(uint32_t id)
{
    for (const auto& handle : omni::ui::Workspace::getWindows())
    {
        if (!handle || !handle->isDocked() || handle->getDockId() != id)
        {
            continue;
        }
        const std::string title = handle->getTitle();
        if (title.empty() || title == "h4ck" || title == "DockSpace")
        {
            continue;
        }
        return false;
    }
    return true;
}

// A real top bar is its own short dock strip across the app, not a tab in a content pane.
bool menuIsStrip()
{
    if (!g_menuWindow || !g_menuWindow->isDocked())
    {
        return false;
    }
    const uint32_t id = g_menuWindow->getDockId();
    if (id == 0 || omni::ui::Workspace::getDockPosition(id) != omni::ui::WindowHandle::DockPosition::eTop)
    {
        return false;
    }
    const float height = omni::ui::Workspace::getDockIdHeight(id);
    if (height < 1.f || height > 80.f || !spansApp(id) || !menuNodeAlone(id))
    {
        return false;
    }
    return true;
}

void logMenuOnce()
{
    if (g_menuLogged || !g_menuWindow)
    {
        return;
    }
    const uint32_t id = g_menuWindow->getDockId();
    CARB_LOG_INFO("h4ck menu: top strip %.0fx%.0f of %.0f", omni::ui::Workspace::getDockIdWidth(id),
                  omni::ui::Workspace::getDockIdHeight(id), omni::ui::Workspace::getMainWindowWidth());
    g_menuLogged = true;
}

// Content windows join whichever node DockSpace reports, which is the menu's node.
// Split the menu out of that full-width node so later side-by-side docks stay underneath it.
void peelMenu()
{
    if (g_menuPhase == 1 || g_menuPhase == 4)
    {
        const int phase = g_menuPhase;
        g_menuPhase = 0;
        if (phase == 1)
        {
            return;
        }
    }
    if (g_menuDocks >= 6 || !g_menuWindow)
    {
        return;
    }
    auto spaces = omni::ui::Workspace::getWindow("Terminal");
    if (!spaces || !spaces->isDocked())
    {
        return;
    }
    if (!spansApp(spaces->getDockId()))
    {
        auto shell = findShellWindow();
        if (shell && shell->isDocked())
        {
            shell->undock();
        }
        return;
    }
    if (!g_menuWindow->isDocked())
    {
        g_menuWindow->setPositionX(0.f);
        g_menuWindow->setPositionY(0.f);
        const float main = omni::ui::Workspace::getMainWindowWidth();
        if (main > 1.f)
        {
            g_menuWindow->setWidth(main);
        }
        g_menuWindow->setHeight(32.f);
    }
    if (g_menuWindow->isDocked() && g_menuWindow->getDockId() == spaces->getDockId())
    {
        g_menuWindow->undock();
        g_menuPhase = 4;
        return;
    }
    const float height = omni::ui::Workspace::getDockIdHeight(spaces->getDockId());
    float ratio = height > 32.f ? 32.f / height : 0.08f;
    if (ratio < 0.02f)
    {
        ratio = 0.02f;
    }
    if (ratio > 0.25f)
    {
        ratio = 0.25f;
    }
    g_menuWindow->dockIn(spaces, omni::ui::WindowHandle::DockPosition::eTop, ratio);
    hideMenuChrome();
    ++g_menuDocks;
    g_menuPhase = 1;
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
        g_consolePlaced = true;
        return;
    }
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
    float ratio = 0.5f;
    omni::ui::WindowHandle::DockPosition position = omni::ui::WindowHandle::DockPosition::eBottom;
    auto* settings = carb::getCachedInterface<carb::settings::ISettings>();
    if (settings != nullptr && settings->getAsBool(kLayoutReady) && settings->getAsBool(kHasConsole) &&
        settings->getAsBool(kConsoleDocked))
    {
        const float saved = settings->getAsFloat(kConsoleRatio);
        if (saved >= 0.05f && saved <= 0.95f)
        {
            ratio = saved;
        }
        const char* name = settings->getStringBuffer(kConsolePosition);
        positionFromName(name, position);
    }
    console->dockIn(anchor, position, ratio);
    auto window = asWindow(console);
    if (window)
    {
        window->setVisible(true);
    }
}

void tickLayout()
{
    setAppTitle();
    pollMenuCommands();
    if (!g_menuWindow)
    {
        buildMenuBar();
    }
    if (!g_layoutDone)
    {
        auto spaces = omni::ui::Workspace::getWindow("Terminal");
        auto dock = omni::ui::Workspace::getWindow("DockSpace");
        if (spaces && dock && ++g_layoutReady >= 2)
        {
            if (g_layoutReady == 2)
            {
                if (!h4ck::layoutFileExists() || !applyLayoutFile())
                {
                    if (h4ck::layoutFileExists())
                    {
                        dockTerminalDefault();
                    }
                    else
                    {
                        dockDefault();
                    }
                }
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
    if (menuIsStrip())
    {
        hideMenuChrome();
        logMenuOnce();
        autosaveLayout();
        autosaveShells();
        tryReapplyLayoutAfterShellRestore();
    }
    else
    {
        peelMenu();
    }
}

} // namespace

namespace h4ck
{

bool layoutFileExists()
{
    struct stat info
    {
    };
    return stat(layoutPath().c_str(), &info) == 0 && S_ISREG(info.st_mode);
}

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
    if (g_menuWindow)
    {
        g_menuWindow->destroy();
        g_menuWindow.reset();
    }
}

void saveDefaultLayout()
{
    saveLayoutFile(false);
}

void requestLayoutReapplyAfterShellRestore()
{
    auto* settings = carb::getCachedInterface<carb::settings::ISettings>();
    if (settings != nullptr)
    {
        settings->setBool(kReapplyAfterShellRestore, true);
    }
}

} // namespace h4ck
