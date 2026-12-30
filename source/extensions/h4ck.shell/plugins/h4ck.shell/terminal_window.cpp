#include "frame.h"
#include "glyph_atlas.h"

#include <h4ck/core/EraseWalk.h>
#include <h4ck/core/ResizeSettle.h>

#include <carb/PluginUtils.h>
#include <carb/eventdispatcher/IEventDispatcher.h>
#include <carb/input/IInput.h>
#include <carb/input/InputTypes.h>
#include <carb/logging/Log.h>
#include <carb/settings/ISettings.h>
#include <carb/windowing/IWindowing.h>

#include <omni/ext/IExt.h>
#include <omni/kit/IApp.h>
#include <omni/kit/IAppWindow.h>
#include <omni/ui/Frame.h>
#include <omni/ui/ImageWithProvider.h>
#include <omni/ui/Menu.h>
#include <omni/ui/MenuItem.h>
#include <omni/ui/ZStack.h>
#include <omni/ui/StyleContainer.h>
#include <omni/ui/Window.h>
#include <omni/ui/Workspace.h>

#include <vterm_keycodes.h>

#include <nvToolsExt.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

struct H4ckFrameRange
{
    H4ckFrameRange()
    {
        nvtxRangePushA("h4ck.frame");
    }
    ~H4ckFrameRange()
    {
        nvtxRangePop();
    }
};

namespace
{

int vtermKey(carb::input::KeyboardInput key)
{
    using carb::input::KeyboardInput;
    switch (key)
    {
        case KeyboardInput::eEnter: return VTERM_KEY_ENTER;
        case KeyboardInput::eTab: return VTERM_KEY_TAB;
        case KeyboardInput::eBackspace: return VTERM_KEY_BACKSPACE;
        case KeyboardInput::eEscape: return VTERM_KEY_ESCAPE;
        case KeyboardInput::eUp: return VTERM_KEY_UP;
        case KeyboardInput::eDown: return VTERM_KEY_DOWN;
        case KeyboardInput::eLeft: return VTERM_KEY_LEFT;
        case KeyboardInput::eRight: return VTERM_KEY_RIGHT;
        case KeyboardInput::eInsert: return VTERM_KEY_INS;
        case KeyboardInput::eDel: return VTERM_KEY_DEL;
        case KeyboardInput::eHome: return VTERM_KEY_HOME;
        case KeyboardInput::eEnd: return VTERM_KEY_END;
        case KeyboardInput::ePageUp: return VTERM_KEY_PAGEUP;
        case KeyboardInput::ePageDown: return VTERM_KEY_PAGEDOWN;
        default: return VTERM_KEY_NONE;
    }
}

struct Vec2
{
    float x = 0.f;
    float y = 0.f;
};

float loadFloat(const void* base, int offset)
{
    float value = 0.f;
    std::memcpy(&value, static_cast<const char*>(base) + offset, sizeof value);
    return value;
}

int loadInt(const void* base, int offset)
{
    int value = 0;
    std::memcpy(&value, static_cast<const char*>(base) + offset, sizeof value);
    return value;
}

void* loadPtr(const void* base, int offset)
{
    void* value = nullptr;
    std::memcpy(&value, static_cast<const char*>(base) + offset, sizeof value);
    return value;
}

struct ImGuiDraw
{
    void* (*findWindow)(const char*) = nullptr;
    unsigned char* (*context)() = nullptr;
    void* (*foreground)() = nullptr;
    void (*addText)(void*, const Vec2&, unsigned int, const char*, const char*) = nullptr;
    void (*addRect)(void*, const Vec2&, const Vec2&, unsigned int, float, int) = nullptr;
    void (*pushFull)(void*) = nullptr;
    void (*popClip)(void*) = nullptr;
    Vec2 (*textSize)(const char*, const char*, bool, float) = nullptr;
    unsigned int (*colorOf)(int, float) = nullptr;
    Vec2 (*contentRegion)() = nullptr;
    bool (*windowHovered)(int) = nullptr;
    bool (*mouseClicked)(int, bool) = nullptr;
    bool ready = false;

    bool bind()
    {
        if (ready)
        {
            return findWindow != nullptr;
        }
        ready = true;
        void* lib = nullptr;
        std::ifstream maps("/proc/self/maps");
        std::string line;
        while (std::getline(maps, line))
        {
            const size_t pathAt = line.find('/');
            if (pathAt == std::string::npos || line.find("libimgui.so") == std::string::npos)
            {
                continue;
            }
            std::string path = line.substr(pathAt);
            const size_t space = path.find(' ');
            if (space != std::string::npos)
            {
                path.resize(space);
            }
            lib = dlopen(path.c_str(), RTLD_LAZY | RTLD_NOLOAD);
            if (lib != nullptr)
            {
                break;
            }
        }
        if (lib == nullptr)
        {
            return false;
        }
        findWindow = reinterpret_cast<void* (*)(const char*)>(dlsym(lib, "_ZN5ImGui16FindWindowByNameEPKc"));
        context = reinterpret_cast<unsigned char* (*)()>(dlsym(lib, "_ZN5ImGui17GetCurrentContextEv"));
        foreground = reinterpret_cast<void* (*)()>(dlsym(lib, "_ZN5ImGui21GetForegroundDrawListEv"));
        addText = reinterpret_cast<void (*)(void*, const Vec2&, unsigned int, const char*, const char*)>(
            dlsym(lib, "_ZN10ImDrawList7AddTextERK6ImVec2jPKcS4_"));
        addRect = reinterpret_cast<void (*)(void*, const Vec2&, const Vec2&, unsigned int, float, int)>(
            dlsym(lib, "_ZN10ImDrawList13AddRectFilledERK6ImVec2S2_jfi"));
        pushFull = reinterpret_cast<void (*)(void*)>(dlsym(lib, "_ZN10ImDrawList22PushClipRectFullScreenEv"));
        popClip = reinterpret_cast<void (*)(void*)>(dlsym(lib, "_ZN10ImDrawList11PopClipRectEv"));
        textSize = reinterpret_cast<Vec2 (*)(const char*, const char*, bool, float)>(
            dlsym(lib, "_ZN5ImGui12CalcTextSizeEPKcS1_bf"));
        colorOf = reinterpret_cast<unsigned int (*)(int, float)>(dlsym(lib, "_ZN5ImGui11GetColorU32Eif"));
        contentRegion = reinterpret_cast<Vec2 (*)()>(dlsym(lib, "_ZN5ImGui21GetContentRegionAvailEv"));
        windowHovered = reinterpret_cast<bool (*)(int)>(dlsym(lib, "_ZN5ImGui15IsWindowHoveredEi"));
        mouseClicked = reinterpret_cast<bool (*)(int, bool)>(dlsym(lib, "_ZN5ImGui14IsMouseClickedEib"));
        return findWindow && context && foreground && addText && addRect && pushFull && popClip && textSize && colorOf &&
               contentRegion;
    }

    // Visible client box of the window currently being drawn. Empty when draw
    // is outside Begin, so callers keep the previous size.
    Vec2 contentAvail()
    {
        if (!bind())
        {
            return {};
        }
        unsigned char* ctx = context();
        // ImGuiContext::CurrentWindow in this Kit's libimgui.so.
        if (ctx == nullptr || loadPtr(ctx, 0x1c28) == nullptr)
        {
            return {};
        }
        return contentRegion();
    }

    // True when button went down this frame over the window being drawn, with no menu or window on top.
    bool clickedHere(int button)
    {
        if (!bind() || windowHovered == nullptr || mouseClicked == nullptr)
        {
            return false;
        }
        unsigned char* ctx = context();
        if (ctx == nullptr || loadPtr(ctx, 0x1c28) == nullptr)
        {
            return false;
        }
        // ImGuiHoveredFlags_RootAndChildWindows
        return mouseClicked(button, false) && windowHovered(3);
    }
};

Vec2 contentAvail()
{
    static ImGuiDraw draw;
    return draw.contentAvail();
}

bool clickedHere(int button)
{
    static ImGuiDraw draw;
    return draw.clickedHere(button);
}

// This Kit build has no per-tab text color. Dock tabs and title bars are drawn
// with the global text color, so the foreground title is painted again in magenta.
// Field offsets match libimgui.so shipped with this Kit.
void paintMagentaTitle(const std::string& imguiName, const std::string& visible, bool docked, bool focused)
{
    if (visible.empty() || imguiName.empty())
    {
        return;
    }
    static ImGuiDraw draw;
    if (!draw.bind())
    {
        return;
    }
    void* window = draw.findWindow(imguiName.c_str());
    void* list = draw.foreground();
    if (window == nullptr || list == nullptr)
    {
        return;
    }
    const Vec2 size = draw.textSize(visible.c_str(), nullptr, true, -1.f);
    if (!(size.x > 0.f && size.y > 0.f && size.x < 2000.f && size.y < 80.f))
    {
        return;
    }
    float textX = 0.f;
    float textY = 0.f;
    int background = focused ? 35 : 37;
    bool placed = false;
    void* node = loadPtr(window, 0x420);
    if (node != nullptr)
    {
        // TabBar* is DockNode+0x38 in this Kit's libimgui.so. +0x10 is the parent link.
        unsigned char* bar = static_cast<unsigned char*>(loadPtr(node, 0x38));
        const int tabs = bar == nullptr ? 0 : loadInt(bar, 0);
        unsigned char* items = bar == nullptr ? nullptr : static_cast<unsigned char*>(loadPtr(bar, 8));
        unsigned char* mine = nullptr;
        const unsigned id = static_cast<unsigned>(loadInt(window, 8));
        if (tabs > 0 && tabs <= 64 && items != nullptr)
        {
            for (int i = 0; i < tabs; ++i)
            {
                unsigned char* tab = items + static_cast<size_t>(i) * 0x28;
                if (loadPtr(tab, 8) == window || static_cast<unsigned>(loadInt(tab, 0)) == id)
                {
                    mine = tab;
                    break;
                }
            }
        }
        if (mine != nullptr)
        {
            const float offset = loadFloat(mine, 0x1c);
            const float width = loadFloat(mine, 0x20);
            const float scroll = loadFloat(bar, 0x48);
            const float barX = loadFloat(bar, 0x28);
            const float barY = loadFloat(bar, 0x2c);
            const float padX = loadFloat(bar, 0x68);
            const float padY = loadFloat(bar, 0x6c);
            const float winX = loadFloat(window, 0x48);
            const float winY = loadFloat(window, 0x4c);
            const float winW = loadFloat(window, 0x50);
            const float left = barX + static_cast<float>(static_cast<int>(offset - scroll));
            const float winH = loadFloat(window, 0x54);
            // This Kit places the dock tab on the window's top edge. A tab drawn
            // just above the content is accepted as well.
            const bool nearWindow = barY > winY - 80.f && barY < winY + winH && left < winX + winW &&
                                    left + width > winX - 20.f;
            if (width > 8.f && width < 4000.f && winW > 8.f && winW < 8000.f && winH > 8.f && winH < 8000.f &&
                nearWindow && barX > -2000.f && barX < 16000.f && barY > -2000.f && barY < 16000.f &&
                padX >= 0.f && padX < 40.f && padY >= 0.f && padY < 40.f)
            {
                textX = left + padX;
                textY = barY + padY;
                placed = true;
            }
        }
    }
    if (!placed && !docked)
    {
        unsigned char* ctx = draw.context();
        const unsigned flags = static_cast<unsigned>(loadInt(window, 0xC));
        if (ctx != nullptr && (flags & 1u) == 0)
        {
            const float posX = loadFloat(window, 0x48);
            const float posY = loadFloat(window, 0x4c);
            const float winW = loadFloat(window, 0x50);
            const float font = loadFloat(ctx, 0x1ac0);
            const float padX = loadFloat(ctx, 0x1680);
            const float padY = loadFloat(ctx, 0x1684);
            const float alignX = loadFloat(ctx, 0x1664);
            const float alignY = loadFloat(ctx, 0x1668);
            const float inner = loadFloat(ctx, 0x1698);
            const int menuSide = loadInt(ctx, 0x166C);
            const bool collapse = (flags & (1u << 5)) == 0 && (menuSide == 0 || menuSide == 1);
            const bool hasClose = (flags & 0x80000000u) == 0;
            float minX = posX + padX;
            float maxX = posX + winW - padX;
            if (collapse && menuSide == 0)
            {
                minX += font + inner;
            }
            if (collapse && menuSide == 1)
            {
                maxX -= font + inner;
            }
            if (hasClose)
            {
                maxX -= font + inner;
            }
            const float barH = font + padY * 2.f;
            const float ax = alignX < 0.f ? 0.f : (alignX > 1.f ? 1.f : alignX);
            const float ay = alignY < 0.f ? 0.f : (alignY > 1.f ? 1.f : alignY);
            const float x = minX + (maxX - minX - size.x) * ax;
            const float y = posY + (barH - size.y) * ay;
            if (font > 4.f && font < 64.f && padX >= 0.f && padX < 40.f && winW > 40.f && x >= posX &&
                x + 4.f < posX + winW && y >= posY && y < posY + barH + 2.f)
            {
                textX = x;
                textY = y;
                background = focused ? 11 : 10;
                placed = true;
            }
        }
    }
    static int logs = 0;
    if (logs < 8)
    {
        ++logs;
        std::ofstream out("/tmp/h4ck-tab.log", std::ios::app);
        out << "placed=" << placed << " docked=" << docked << " vis=" << visible << " x=" << textX << " y=" << textY
            << " node=" << (node != nullptr) << "\n";
    }
    if (!placed)
    {
        return;
    }
    const Vec2 min{textX - 1.f, textY - 1.f};
    const Vec2 max{textX + size.x + 1.f, textY + size.y + 1.f};
    const Vec2 pos{textX, textY};
    const unsigned int magenta = 0xFFFF00FFu;
    const unsigned int fill = draw.colorOf(background, 1.f);
    // The tab sits outside the window content clip, so the repaint has to open the clip.
    void* lists[2] = {loadPtr(window, 0x308), list};
    for (int i = 0; i < 2; ++i)
    {
        void* target = lists[i];
        if (target == nullptr || (i == 1 && target == lists[0]))
        {
            continue;
        }
        draw.pushFull(target);
        draw.addRect(target, min, max, fill, 0.f, 0);
        draw.addText(target, pos, magenta, visible.c_str(), visible.c_str() + visible.size());
        draw.popClip(target);
    }
}

class ShellExtension : public omni::ext::IExt
{
public:
    void onStartup(const char*) override
    {
        m_harness = carb::getCachedInterface<h4ck::IHarness>();
        auto* dispatcher = carb::getCachedInterface<carb::eventdispatcher::IEventDispatcher>();
        if (dispatcher == nullptr)
        {
            return;
        }
        m_update = dispatcher->observeEvent(carb::RStringKey("h4ck.shell.frame"), 0, omni::kit::kGlobalEventUpdate,
                                            [this](const carb::eventdispatcher::Event&) { onFrame(); });
        if (auto* settings = carb::getCachedInterface<carb::settings::ISettings>())
        {
            const int warmup = settings->getAsInt("/exts/h4ck/shell/gpuWarmupFrames");
            if (warmup > 0)
            {
                m_gpuWarmupFrames = warmup;
            }
        }
        auto* input = carb::getCachedInterface<carb::input::IInput>();
        if (input != nullptr)
        {
            m_input = input;
            m_keys = input->subscribeToKeyboardEvents(nullptr, &ShellExtension::onChar, this);
        }
        omni::ui::Workspace::setShowWindowFn("Terminal", [this](bool visible) {
            const bool saved = m_suppressClose;
            if (!visible)
            {
                m_suppressClose = true;
            }
            for (auto& pane : m_panes)
            {
                if (pane.window)
                {
                    pane.window->setVisible(visible);
                }
            }
            m_suppressClose = saved;
        });
    }

    void onShutdown() override
    {
        m_suppressClose = true;
        m_quit.clear();
        m_update.reset();
        m_menu.reset();
        if (m_input != nullptr && m_keys != 0)
        {
            m_input->unsubscribeToKeyboardEvents(nullptr, m_keys);
        }
        for (auto& pane : m_panes)
        {
            if (pane.window)
            {
                pane.window->destroy();
            }
            h4ck::presenterDestroy(pane.presenter);
        }
        m_panes.clear();
        m_window.reset();
        m_presenter = nullptr;
    }

private:
    // A place between two cells. The line number is the one IHarness::viewState counts.
    struct Point
    {
        int64_t line = 0;
        int col = 0;

        bool operator<(const Point& other) const
        {
            return line != other.line ? line < other.line : col < other.col;
        }
        bool operator==(const Point& other) const
        {
            return line == other.line && col == other.col;
        }
    };

    struct Span
    {
        Point from;
        Point to;
    };

    enum class MarkBy
    {
        eCell,
        eWord,
        eLine,
    };

    struct Pane
    {
        int session = -1;
        std::string leaf;
        std::string title;
        std::shared_ptr<omni::ui::Window> window;
        std::shared_ptr<omni::ui::ByteImageProvider> provider;
        std::shared_ptr<omni::ui::ImageWithProvider> image;
        h4ck::Presenter* presenter = nullptr;
        int cols = 80;
        int rows = 24;
        int bringForward = 0;
        int placeBeside = 0;
        int dockSame = -1;
        int dockWait = 0;
        float viewW = 0.f;
        float viewH = 0.f;
        bool sized = false;
        h4ck::ResizeSettle settle;
        int scroll = 0;
        int seenHistory = -1;
        bool repaint = false;
        // Marked text runs from the earlier start to the later end of these two.
        Span markAnchor;
        Span markHead;
        MarkBy markBy = MarkBy::eCell;
        bool marking = false;
        std::string markText;
        std::chrono::steady_clock::time_point markSameAt{};
        int clicks = 0;
        int clickFrame = -1;
        Point clickCell;
        std::chrono::steady_clock::time_point clickAt{};
    };

    // The shell tab shows only the last folder of the cwd.
    static std::string displayPath(const std::string& path)
    {
        if (path.empty())
        {
            return "terminal";
        }
        std::string trimmed = path;
        while (trimmed.size() > 1 && trimmed.back() == '/')
        {
            trimmed.pop_back();
        }
        if (trimmed.empty() || trimmed == "/")
        {
            return "/";
        }
        const size_t slash = trimmed.rfind('/');
        if (slash == std::string::npos)
        {
            return trimmed;
        }
        const std::string leaf = trimmed.substr(slash + 1);
        return leaf.empty() ? trimmed : leaf;
    }

    // ImGui docks by window name. Text after "###" is the id, so the tab can follow
    // the folder while `cd` keeps the same dock, size, and position.
    static std::string shellWindowTitle(const std::string& display, int session)
    {
        return display + "###h4ck-" + std::to_string(session);
    }

    static std::string tabLabel(const std::string& imguiName)
    {
        const auto cut = imguiName.find("##");
        if (cut == std::string::npos)
        {
            return imguiName;
        }
        return imguiName.substr(0, cut);
    }

    Pane* findPane(int session)
    {
        for (auto& pane : m_panes)
        {
            if (pane.session == session)
            {
                return &pane;
            }
        }
        return nullptr;
    }

    void bind(Pane& pane)
    {
        m_session = pane.session;
        m_window = pane.window;
        m_presenter = pane.presenter;
        m_provider = pane.provider;
        m_image = pane.image;
        m_cols = pane.cols;
        m_rows = pane.rows;
    }

    void remember(Pane& pane)
    {
        pane.window = m_window;
        pane.presenter = m_presenter;
        pane.provider = m_provider;
        pane.image = m_image;
        pane.cols = m_cols;
        pane.rows = m_rows;
    }

    std::string cwdOf(int session) const
    {
        char path[4096];
        path[0] = '\0';
        if (m_harness == nullptr || m_harness->copySessionCwd(session, path, static_cast<int>(sizeof path)) < 0)
        {
            return {};
        }
        return path;
    }

    void retitleAll()
    {
        std::unordered_map<std::string, int> totals;
        for (auto& pane : m_panes)
        {
            pane.leaf = displayPath(cwdOf(pane.session));
            totals[pane.leaf] += 1;
        }
        std::unordered_map<std::string, int> seen;
        for (auto& pane : m_panes)
        {
            std::string title = pane.leaf;
            if (totals[pane.leaf] > 1)
            {
                title += " #" + std::to_string(++seen[pane.leaf]);
            }
            if (pane.window && title != pane.title)
            {
                pane.title = title;
                pane.window->setTitle(shellWindowTitle(title, pane.session));
            }
        }
    }

    void syncPanes()
    {
        std::vector<int> alive;
        const int sessions = m_harness->sessionCount();
        for (int i = 0; i < sessions; ++i)
        {
            int id = 0;
            int live = 0;
            int exitCode = 0;
            char space[8];
            if (m_harness->sessionAt(i, &id, space, static_cast<int>(sizeof space), &live, &exitCode) && live != 0)
            {
                alive.push_back(id);
            }
        }
        for (auto it = m_panes.begin(); it != m_panes.end();)
        {
            bool keep = false;
            for (int id : alive)
            {
                if (id == it->session)
                {
                    keep = true;
                    break;
                }
            }
            if (keep)
            {
                ++it;
                continue;
            }
            if (it->window)
            {
                m_suppressClose = true;
                it->window->destroy();
                m_suppressClose = false;
            }
            if (m_presenter == it->presenter)
            {
                m_presenter = nullptr;
            }
            h4ck::presenterDestroy(it->presenter);
            if (m_session == it->session)
            {
                m_session = -1;
            }
            it = m_panes.erase(it);
        }
        for (int id : alive)
        {
            if (findPane(id) == nullptr)
            {
                openPane(id);
            }
        }
    }

    bool tabIsFront(const Pane& pane) const
    {
        if (!pane.window || !pane.window->isVisible())
        {
            return false;
        }
        if (!pane.window->isDocked())
        {
            return pane.window->getFocused();
        }
        if (pane.window->isSelectedInDock())
        {
            return true;
        }
        // Kit's getSelectedWindowIndex() reads the dock tab bar with no null
        // check. After layout restore that pointer can be garbage and crash.
        return pane.window->getFocused();
    }

    int frontSession() const
    {
        int selected = -1;
        int focused = -1;
        for (const auto& pane : m_panes)
        {
            if (!tabIsFront(pane))
            {
                continue;
            }
            selected = pane.session;
            if (pane.window->getFocused())
            {
                focused = pane.session;
            }
        }
        return focused >= 0 ? focused : selected;
    }

    void showInFront(Pane& pane)
    {
        if (!pane.window)
        {
            return;
        }
        pane.window->setVisible(true);
        const std::string title = pane.window->getTitle();
        omni::ui::Workspace::showWindow(title, true);
        if (pane.window->isDocked())
        {
            std::string neighbor;
            for (const auto& other : m_panes)
            {
                if (other.session == pane.session || !other.window || !other.window->isDocked())
                {
                    continue;
                }
                if (other.window->getDockId() == pane.window->getDockId())
                {
                    neighbor = other.window->getTitle();
                    break;
                }
            }
            if (!neighbor.empty())
            {
                pane.window->deferredDockIn(neighbor, omni::ui::Window::DockPolicy::eCurrentWindowIsActive);
            }
        }
        pane.window->focus();
        pane.bringForward = 45;
        m_session = pane.session;
        m_latched = pane.session;
    }

    void takeShowRequest()
    {
        auto* settings = carb::getCachedInterface<carb::settings::ISettings>();
        if (settings == nullptr)
        {
            return;
        }
        const int show = settings->getAsInt("/exts/h4ck/terminals/show");
        if (show <= 0)
        {
            return;
        }
        settings->setInt("/exts/h4ck/terminals/show", 0);
        if (Pane* pane = findPane(show))
        {
            showInFront(*pane);
        }
    }

    void followSelection()
    {
        const Pane* pending = nullptr;
        for (const auto& pane : m_panes)
        {
            if (pane.bringForward > 0 && !tabIsFront(pane) &&
                (pending == nullptr || pane.bringForward > pending->bringForward))
            {
                pending = &pane;
            }
        }
        if (pending != nullptr)
        {
            m_session = pending->session;
            m_latched = pending->session;
            m_seenFront = pending->session;
            if (m_harness->selectedSession() != pending->session)
            {
                m_harness->selectSession(pending->session);
            }
            return;
        }
        const int front = frontSession();
        if (front < 0)
        {
            return;
        }
        m_session = front;
        m_latched = front;
        m_seenFront = front;
        if (m_harness->selectedSession() != front)
        {
            m_harness->selectSession(front);
        }
    }

    bool paneInFront(const Pane& pane) const
    {
        return tabIsFront(pane);
    }

    bool advanceBlink(int session)
    {
        const auto now = std::chrono::steady_clock::now();
        if (session < 0)
        {
            m_blinkSession = -1;
            m_cursorOn = true;
            m_phaseChanged = false;
            return true;
        }
        if (session != m_blinkSession)
        {
            m_blinkSession = session;
            m_cursorOn = true;
            m_blinkAt = now;
            m_phaseChanged = true;
            return true;
        }
        m_phaseChanged = false;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_blinkAt).count();
        if (elapsed >= 600)
        {
            m_cursorOn = !m_cursorOn;
            m_blinkAt = now;
            m_phaseChanged = true;
        }
        return m_cursorOn;
    }

    bool hideKeepsShell() const
    {
        auto* settings = carb::getCachedInterface<carb::settings::ISettings>();
        return settings != nullptr && settings->getAsInt("/exts/h4ck/terminals/hideDepth") > 0;
    }

    void noteTabClosed(int session)
    {
        if (m_suppressClose || hideKeepsShell() || session < 0)
        {
            return;
        }
        for (int id : m_quit)
        {
            if (id == session)
            {
                return;
            }
        }
        m_quit.push_back(session);
    }

    // Closing the tab matches typing exit: the shell quits and leaves the Terminal list.
    void quitClosedTabs()
    {
        if (m_quit.empty() || m_harness == nullptr)
        {
            return;
        }
        std::vector<int> ids;
        ids.swap(m_quit);
        for (int id : ids)
        {
            const char bytes[] = "exit\n";
            m_harness->writeBytes(id, bytes, static_cast<int>(sizeof bytes) - 1);
            m_harness->closeSession(id);
        }
    }

    void onFrame()
    {
        ++m_frame;
        if (m_harness == nullptr)
        {
            return;
        }
        quitClosedTabs();
        syncPanes();
        for (auto& pane : m_panes)
        {
            ensurePresenter(pane);
        }
        pollMarking();
        stepErase();
        dropStaleMarks();
        openMenu();
        retitleAll();
        takeShowRequest();
        followSelection();
        const int interactive = frontSession();
        if (interactive >= 0)
        {
            m_session = interactive;
        }
        // The content frame is built when it is dirty. The dock tab is drawn in that
        // same pass, so the front frame is rebuilt every update and the title is
        // painted there. A one-shot build is cleared on the next ImGui frame.
        // Shells docked side by side are rebuilt too, because that pass is where a pane sees a click.
        for (auto& pane : m_panes)
        {
            if (pane.session != interactive && !paneInFront(pane))
            {
                continue;
            }
            if (auto content = pane.window ? pane.window->getFrame() : nullptr)
            {
                content->rebuild();
            }
        }
        int blinkSession = -1;
        if (Pane* active = findPane(interactive))
        {
            if (paneInFront(*active))
            {
                blinkSession = active->session;
            }
        }
        const int previousBlink = m_blinkDrawn;
        const bool cursorOn = advanceBlink(blinkSession);
        m_blinkDrawn = blinkSession;
        for (auto& pane : m_panes)
        {
            if (pane.placeBeside > 0 && pane.window)
            {
                if (splitFromTerminal(pane.window) || dockRightOfTerminal(pane.window))
                {
                    pane.placeBeside = 0;
                }
                else
                {
                    --pane.placeBeside;
                }
            }
            if (pane.dockWait > 0)
            {
                --pane.dockWait;
                if (pane.dockWait == 0 && pane.window)
                {
                    if (Pane* host = findPane(pane.dockSame))
                    {
                        if (host->window)
                        {
                            pane.window->dockIn(host->window, omni::ui::WindowHandle::DockPosition::eSame, 0.5f);
                        }
                    }
                    pane.dockSame = -1;
                }
            }
            bind(pane);
            resizeSoon();
            fitImage();
            const bool blinks = pane.session == blinkSession;
            const bool restore = pane.session == previousBlink && blinkSession != previousBlink;
            paintBound(!blinks || cursorOn, (blinks && m_phaseChanged) || restore);
            remember(pane);
        }
        for (auto& pane : m_panes)
        {
            if (pane.bringForward > 0)
            {
                --pane.bringForward;
            }
        }
        const int active = interactive >= 0 ? interactive : m_session;
        if (Pane* pane = findPane(active))
        {
            bind(*pane);
        }
        pollKeys();
        wakeCursor();
    }

    void stickToLive()
    {
        if (Pane* pane = findPane(m_session))
        {
            if (pane->scroll != 0)
            {
                pane->scroll = 0;
                pane->repaint = true;
            }
        }
    }

    // Size of one cell on screen. The image has no computed size between its rebuild and its first draw.
    static Vec2 cellPixels()
    {
        const float scale = omni::ui::Workspace::getDpiScale();
        const float safe = scale > 0.1f ? scale : 1.f;
        return { static_cast<float>(h4ck::atlasCellWidth()) * safe, static_cast<float>(h4ck::atlasCellHeight()) * safe };
    }

    bool cellAt(const Pane& pane, float screenX, float screenY, int& row, int& col) const
    {
        row = 0;
        col = 0;
        if (pane.image == nullptr || pane.cols < 1 || pane.rows < 1)
        {
            return false;
        }
        const Vec2 cell = cellPixels();
        if (cell.x < 1.f || cell.y < 1.f)
        {
            return false;
        }
        const float localX = screenX - pane.image->getScreenPositionX();
        const float localY = screenY - pane.image->getScreenPositionY();
        col = static_cast<int>(localX / cell.x);
        row = static_cast<int>(localY / cell.y);
        if (col < 0)
        {
            col = 0;
        }
        if (row < 0)
        {
            row = 0;
        }
        if (col >= pane.cols)
        {
            col = pane.cols - 1;
        }
        if (row >= pane.rows)
        {
            row = pane.rows - 1;
        }
        return true;
    }

    carb::input::Mouse* mouseDevice() const
    {
        auto* window = omni::kit::getDefaultAppWindow();
        return m_input != nullptr && window != nullptr ? window->getMouse() : nullptr;
    }

    void wheelCell(const Pane& pane, int& row, int& col) const
    {
        carb::input::Mouse* mouse = mouseDevice();
        if (mouse == nullptr)
        {
            return;
        }
        const carb::Float2 point = m_input->getMouseCoordsPixel(mouse);
        cellAt(pane, point.x, point.y, row, col);
    }

    static Span markSpan(const Pane& pane)
    {
        return { std::min(pane.markAnchor.from, pane.markHead.from), std::max(pane.markAnchor.to, pane.markHead.to) };
    }

    static bool hasMark(const Pane& pane)
    {
        const Span span = markSpan(pane);
        return span.from < span.to;
    }

    static void clearMark(Pane& pane)
    {
        if (hasMark(pane))
        {
            pane.repaint = true;
        }
        pane.markAnchor = {};
        pane.markHead = {};
        pane.marking = false;
        pane.markText.clear();
    }

    // Number of the line drawn in the pane's top row.
    int64_t topLine(const Pane& pane) const
    {
        int64_t first = 0;
        const int history = m_harness->viewState(pane.session, &first, nullptr);
        return history < 0 ? 0 : first + history - std::min(pane.scroll, history);
    }

    // The characters GNOME Terminal counts as part of a word, so a path or URL is one word.
    static bool wordCell(const h4ck::Cell& cell)
    {
        const uint32_t cp = cell.codepoint;
        if (cp >= 128)
        {
            // Box drawing and block elements frame the text in AI CLIs.
            return cp != 0xA0 && !(cp >= 0x2500 && cp <= 0x259F);
        }
        return (cp >= '0' && cp <= '9') || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ||
               (cp != 0 && std::strchr("-,./?%&#:_=+@~", static_cast<int>(cp)) != nullptr);
    }

    // What the pointer marks: a place between cells, the word, or the line under it.
    bool spanAt(const Pane& pane, float x, float y, MarkBy by, Span& span) const
    {
        int row = 0;
        int col = 0;
        if (m_harness == nullptr || !cellAt(pane, x, y, row, col))
        {
            return false;
        }
        const int64_t line = topLine(pane) + row;
        if (by == MarkBy::eLine)
        {
            span = { { line, 0 }, { line, pane.cols } };
            return true;
        }
        if (by == MarkBy::eCell)
        {
            const int edge = static_cast<int>(std::floor((x - pane.image->getScreenPositionX()) / cellPixels().x + 0.5f));
            const Point point{ line, std::clamp(edge, 0, pane.cols) };
            span = { point, point };
            return true;
        }
        std::vector<h4ck::Cell> cells(static_cast<size_t>(pane.rows) * pane.cols);
        if (m_harness->copyViewport(pane.session, pane.scroll, cells.data(), pane.rows, pane.cols) < 0)
        {
            return false;
        }
        const h4ck::Cell* rowCells = cells.data() + static_cast<size_t>(row) * pane.cols;
        int left = col;
        int right = col + 1;
        if (wordCell(rowCells[col]))
        {
            while (left > 0 && wordCell(rowCells[left - 1]))
            {
                --left;
            }
            while (right < pane.cols && wordCell(rowCells[right]))
            {
                ++right;
            }
        }
        span = { { line, left }, { line, right } };
        return true;
    }

    static void invertCell(h4ck::Cell& cell)
    {
        const uint32_t fg = cell.fg;
        cell.fg = cell.bg;
        cell.bg = fg;
    }

    void applyMark(const Pane& pane, std::vector<h4ck::Cell>& cells) const
    {
        if (!hasMark(pane))
        {
            return;
        }
        const Span span = markSpan(pane);
        const int64_t top = topLine(pane);
        for (int row = 0; row < m_rows; ++row)
        {
            const int64_t line = top + row;
            if (line < span.from.line || line > span.to.line)
            {
                continue;
            }
            const int left = line == span.from.line ? span.from.col : 0;
            const int right = line == span.to.line ? std::min(span.to.col, m_cols) : m_cols;
            for (int col = left; col < right; ++col)
            {
                invertCell(cells[static_cast<size_t>(row) * m_cols + col]);
            }
        }
    }

    std::string readMark(const Pane& pane) const
    {
        if (!hasMark(pane) || m_harness == nullptr)
        {
            return {};
        }
        const Span span = markSpan(pane);
        std::string text(4096, '\0');
        for (int attempt = 0; attempt < 3; ++attempt)
        {
            const int length = m_harness->copySelection(pane.session, span.from.line, span.from.col, span.to.line,
                                                        span.to.col, text.data(), static_cast<int>(text.size()));
            if (length < 0)
            {
                return {};
            }
            if (length < static_cast<int>(text.size()))
            {
                text.resize(static_cast<size_t>(length));
                return text;
            }
            text.assign(static_cast<size_t>(length) + 1024, '\0');
        }
        return {};
    }

    static void copyText(const std::string& text)
    {
        auto* windowing = carb::getCachedInterface<carb::windowing::IWindowing>();
        if (!text.empty() && windowing != nullptr && windowing->setClipboard != nullptr)
        {
            windowing->setClipboard(nullptr, text.c_str());
        }
    }

    static std::string clipboardText()
    {
        auto* windowing = carb::getCachedInterface<carb::windowing::IWindowing>();
        const char* text =
            windowing != nullptr && windowing->getClipboard != nullptr ? windowing->getClipboard(nullptr) : nullptr;
        return text != nullptr ? text : "";
    }

    void pasteInto(int session)
    {
        const std::string text = clipboardText();
        if (m_harness == nullptr || text.empty())
        {
            return;
        }
        if (Pane* pane = findPane(session))
        {
            pane->scroll = 0;
            pane->repaint = true;
        }
        m_harness->pasteText(session, text.data(), static_cast<int>(text.size()));
    }

    // Called while the pane's window is drawn. omni.ui reports a press only to a widget that already existed
    // on the frame before, and the pane's widgets are rebuilt every frame.
    void takeClicks(int session)
    {
        const bool left = clickedHere(0);
        const bool right = clickedHere(1);
        Pane* pane = findPane(session);
        carb::input::Mouse* mouse = mouseDevice();
        if ((!left && !right) || pane == nullptr || pane->image == nullptr || mouse == nullptr ||
            pane->clickFrame == m_frame)
        {
            return;
        }
        const carb::Float2 at = m_input->getMouseCoordsPixel(mouse);
        if (at.x < pane->image->getScreenPositionX() || at.y < pane->image->getScreenPositionY())
        {
            return;
        }
        pane->clickFrame = m_frame;
        activate(session);
        arm();
        if (left)
        {
            pressLeft(*pane, (polledMods() & h4ck::kModShift) != 0);
            return;
        }
        const float scale = omni::ui::Workspace::getDpiScale();
        const float safe = scale > 0.1f ? scale : 1.f;
        m_menuSession = session;
        m_menuX = at.x / safe;
        m_menuY = at.y / safe;
    }

    void pressLeft(Pane& pane, bool extend)
    {
        carb::input::Mouse* mouse = mouseDevice();
        if (mouse == nullptr)
        {
            return;
        }
        const carb::Float2 at = m_input->getMouseCoordsPixel(mouse);
        if (extend && hasMark(pane))
        {
            pane.marking = true;
            return;
        }
        int row = 0;
        int col = 0;
        if (!cellAt(pane, at.x, at.y, row, col))
        {
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        const Point cell{ topLine(pane) + row, col };
        const bool again = cell == pane.clickCell && now - pane.clickAt < std::chrono::milliseconds(400);
        pane.clicks = again ? pane.clicks % 3 + 1 : 1;
        pane.clickCell = cell;
        pane.clickAt = now;
        clearMark(pane);
        pane.markBy = pane.clicks == 1 ? MarkBy::eCell : pane.clicks == 2 ? MarkBy::eWord : MarkBy::eLine;
        Span span;
        if (spanAt(pane, at.x, at.y, pane.markBy, span))
        {
            pane.markAnchor = span;
            pane.markHead = span;
            pane.marking = true;
            pane.repaint = true;
        }
    }

    // Marked text that a program has since replaced is no longer what the user marked. AI CLIs erase and
    // redraw the same text, so a short difference does not count.
    void dropStaleMarks()
    {
        const auto now = std::chrono::steady_clock::now();
        for (auto& pane : m_panes)
        {
            if (pane.marking || !hasMark(pane))
            {
                continue;
            }
            if (readMark(pane) == pane.markText)
            {
                pane.markSameAt = now;
            }
            else if (now - pane.markSameAt > std::chrono::milliseconds(300))
            {
                clearMark(pane);
            }
        }
    }

    // The arrow keys from the cursor to both ends of the span, when it is in the text being typed.
    bool inputSpan(int session, Span& span, bool trim, int& toStart, int& toEnd) const
    {
        return m_harness != nullptr && m_harness->inputMark(session, span.from.line, span.from.col, &span.to.line, &span.to.col,
                                                            trim, &toStart, &toEnd) == 1;
    }

    bool canErase(const Pane& pane) const
    {
        Span span = markSpan(pane);
        int toStart = 0;
        int toEnd = 0;
        return hasMark(pane) && inputSpan(pane.session, span, true, toStart, toEnd);
    }

    void sendKeys(int session, int key, int count)
    {
        for (int i = 0; i < count; ++i)
        {
            m_harness->sendKey(session, key, h4ck::kModNone);
        }
    }

    // The text belongs to the program, so it is erased with the keys a user would press. EraseWalk says which.
    void eraseMark(int session)
    {
        Pane* pane = findPane(session);
        Span span = pane != nullptr ? markSpan(*pane) : Span{};
        int toStart = 0;
        int toEnd = 0;
        if (pane == nullptr || m_erase.session == session || !hasMark(*pane) || !inputSpan(session, span, true, toStart, toEnd))
        {
            return;
        }
        m_erase = { session, span, pane->markText, {} };
        pane->scroll = 0;
        pane->repaint = true;
    }

    void stepErase()
    {
        if (m_erase.session < 0)
        {
            return;
        }
        const int session = m_erase.session;
        Pane* pane = findPane(session);
        Span span = m_erase.span;
        int toStart = 0;
        int toEnd = 0;
        int row = 0;
        int col = 0;
        int visible = 0;
        const auto now = std::chrono::steady_clock::now();
        if (pane == nullptr || !hasMark(*pane) || pane->markText != m_erase.text ||
            m_harness->copyCursor(session, &row, &col, &visible) != 1)
        {
            m_erase.session = -1;
            return;
        }
        if (!inputSpan(session, span, false, toStart, toEnd))
        {
            m_erase.session = m_erase.walk.lost(now) ? -1 : session;
            return;
        }
        using Act = h4ck::EraseWalk::Act;
        const auto step = m_erase.walk.step(now, row * 65536 + col, toStart, toEnd);
        if (step.act == Act::eMove)
        {
            sendKeys(session, step.count > 0 ? VTERM_KEY_RIGHT : VTERM_KEY_LEFT, std::abs(step.count));
        }
        else if (step.act != Act::eWait)
        {
            if (step.act == Act::eErase && readMark(*pane) == m_erase.text)
            {
                sendKeys(session, VTERM_KEY_BACKSPACE, step.count);
                clearMark(*pane);
            }
            m_erase.session = -1;
        }
    }

    // Ctrl+C, Ctrl+X and Ctrl+V, and Delete or Backspace for marked text. False leaves the key to the program, so Ctrl+C
    // still interrupts.
    bool clipboardKey(carb::input::KeyboardInput key, int mods)
    {
        using carb::input::KeyboardInput;
        Pane* pane = findPane(m_session);
        if (pane != nullptr && mods == h4ck::kModNone && (key == KeyboardInput::eDel || key == KeyboardInput::eBackspace) &&
            canErase(*pane))
        {
            eraseMark(m_session);
            return true;
        }
        if (mods != h4ck::kModCtrl || pane == nullptr)
        {
            return false;
        }
        if (key == KeyboardInput::eC && !pane->markText.empty())
        {
            copyText(pane->markText);
            // The next Ctrl+C interrupts.
            clearMark(*pane);
            return true;
        }
        if (key == KeyboardInput::eX && canErase(*pane))
        {
            copyText(pane->markText);
            eraseMark(m_session);
            return true;
        }
        if (key == KeyboardInput::eV && !clipboardText().empty())
        {
            pasteInto(m_session);
            return true;
        }
        return false;
    }

    // Built on the update after the click. Inside the click the pane is still being drawn.
    void openMenu()
    {
        if (m_menuSession < 0)
        {
            return;
        }
        const int session = m_menuSession;
        m_menuSession = -1;
        const Pane* pane = findPane(session);
        if (pane == nullptr)
        {
            return;
        }
        const std::string marked = hasMark(*pane) ? pane->markText : std::string();
        m_menu = omni::ui::Menu::create("Shell");
        m_menu->setTearable(false);
        omni::ui::ContainerStack::instance().push(m_menu);
        const bool erasable = canErase(*pane);
        auto cutItem = omni::ui::MenuItem::create("Cut");
        cutItem->setEnabled(erasable);
        cutItem->setTriggeredFn([this, session, marked]() {
            copyText(marked);
            eraseMark(session);
        });
        auto copy = omni::ui::MenuItem::create("Copy");
        copy->setEnabled(!marked.empty());
        copy->setTriggeredFn([marked]() { copyText(marked); });
        auto paste = omni::ui::MenuItem::create("Paste");
        paste->setEnabled(!clipboardText().empty());
        paste->setTriggeredFn([this, session]() { pasteInto(session); });
        auto erase = omni::ui::MenuItem::create("Delete");
        erase->setEnabled(erasable);
        erase->setTriggeredFn([this, session]() { eraseMark(session); });
        omni::ui::ContainerStack::instance().pop();
        m_menu->showAt(m_menuX, m_menuY);
    }

    bool gpuReady() const
    {
        return m_frame >= m_gpuWarmupFrames;
    }

    void ensurePresenter(Pane& pane)
    {
        if (pane.presenter != nullptr || !gpuReady())
        {
            return;
        }
        pane.presenter = h4ck::presenterCreate();
        if (m_session == pane.session)
        {
            m_presenter = pane.presenter;
        }
    }

    // The pane's widgets are rebuilt every frame, so a drag is followed here and not through their callbacks.
    void pollMarking()
    {
        carb::input::Mouse* mouse = mouseDevice();
        if (mouse == nullptr)
        {
            return;
        }
        const bool down = m_input->getMouseValue(mouse, carb::input::MouseInput::eLeftButton) > 0.5f;
        const carb::Float2 at = m_input->getMouseCoordsPixel(mouse);
        for (auto& pane : m_panes)
        {
            if (!pane.marking)
            {
                continue;
            }
            Span span;
            if (paneInFront(pane) && pane.image != nullptr)
            {
                if (down && m_frame % 3 == 0)
                {
                    scrollWhileMarking(pane, at.y);
                }
                if (spanAt(pane, at.x, at.y, pane.markBy, span) &&
                    !(span.from == pane.markHead.from && span.to == pane.markHead.to))
                {
                    pane.markHead = span;
                    pane.repaint = true;
                }
            }
            if (!down)
            {
                pane.marking = false;
                pane.markText = readMark(pane);
                pane.markSameAt = std::chrono::steady_clock::now();
                if (pane.markText.empty())
                {
                    clearMark(pane);
                }
            }
        }
    }

    // Dragging past the top or bottom edge brings more lines into view.
    void scrollWhileMarking(Pane& pane, float y)
    {
        const float top = pane.image->getScreenPositionY();
        const float bottom = top + cellPixels().y * static_cast<float>(pane.rows);
        int64_t first = 0;
        int alt = 0;
        const int history = m_harness->viewState(pane.session, &first, &alt);
        if (alt != 0)
        {
            return;
        }
        if (y < top && pane.scroll < history)
        {
            ++pane.scroll;
            pane.repaint = true;
        }
        else if (y > bottom && pane.scroll > 0)
        {
            --pane.scroll;
            pane.repaint = true;
        }
    }

    void onWheel(int session, float x, float y)
    {
        if (m_wheelFrame == m_frame)
        {
            return;
        }
        const Pane* pane = findPane(session);
        if (pane == nullptr || !paneInFront(*pane) || m_harness == nullptr)
        {
            return;
        }
        float delta = y;
        if (delta == 0.f)
        {
            delta = x;
        }
        if (delta == 0.f)
        {
            return;
        }
        m_wheelFrame = m_frame;
        activate(session);
        arm();
        const bool up = delta > 0.f;
        const float magnitude = up ? delta : -delta;
        int steps = static_cast<int>(magnitude + 0.5f);
        if (steps < 1)
        {
            steps = 1;
        }
        if (steps > 8)
        {
            steps = 8;
        }
        int row = 0;
        int col = 0;
        wheelCell(*pane, row, col);
        const int button = up ? 4 : 5;
        bool delivered = false;
        for (int i = 0; i < steps; ++i)
        {
            if (m_harness->sendMouse(session, button, row, col, polledMods()) == 1)
            {
                delivered = true;
            }
        }
        if (Pane* target = findPane(session))
        {
            if (delivered)
            {
                target->scroll = 0;
                target->repaint = true;
            }
            else
            {
                target->scroll += up ? steps * 3 : -steps * 3;
                if (target->scroll < 0)
                {
                    target->scroll = 0;
                }
                target->repaint = true;
            }
        }
    }

    void paintSpan(int row0, int rowCount, bool hideCursor, int cursorRow, int cursorCol)
    {
        if (rowCount < 1 || m_presenter == nullptr || m_provider == nullptr)
        {
            return;
        }
        std::vector<h4ck::Cell> cells(static_cast<size_t>(rowCount) * static_cast<size_t>(m_cols));
        const int copied = m_harness->copyRows(m_session, row0, rowCount, cells.data(), m_cols);
        if (copied < 1)
        {
            return;
        }
        if (hideCursor && cursorCol >= 0 && cursorCol < m_cols && cursorRow >= row0 && cursorRow < row0 + copied)
        {
            cells[static_cast<size_t>(cursorRow - row0) * static_cast<size_t>(m_cols) + static_cast<size_t>(cursorCol)].flags &= ~8u;
        }
        H4ckFrameRange frameRange;
        h4ck::presenterPaint(m_presenter, cells.data(), m_cols, row0, copied, m_rows, m_provider.get());
    }

    void paintScrolled(Pane& pane, bool showCursor)
    {
        if (m_presenter == nullptr || m_provider == nullptr || m_rows < 1 || m_cols < 1 || m_harness == nullptr)
        {
            return;
        }
        std::vector<h4ck::Cell> cells(static_cast<size_t>(m_rows) * static_cast<size_t>(m_cols));
        int history = m_harness->copyViewport(pane.session, pane.scroll, cells.data(), m_rows, m_cols);
        if (history < 0)
        {
            return;
        }
        if (pane.scroll > 0 && pane.seenHistory >= 0 && history > pane.seenHistory)
        {
            pane.scroll += history - pane.seenHistory;
        }
        if (pane.scroll > history)
        {
            pane.scroll = history;
        }
        if (pane.scroll < 0)
        {
            pane.scroll = 0;
        }
        pane.seenHistory = history;
        if (pane.scroll != 0)
        {
            history = m_harness->copyViewport(pane.session, pane.scroll, cells.data(), m_rows, m_cols);
            if (history < 0)
            {
                return;
            }
            pane.seenHistory = history;
        }
        else
        {
            history = m_harness->copyViewport(pane.session, 0, cells.data(), m_rows, m_cols);
            if (history < 0)
            {
                return;
            }
        }
        if (!showCursor)
        {
            for (h4ck::Cell& cell : cells)
            {
                cell.flags &= ~8u;
            }
        }
        applyMark(pane, cells);
        H4ckFrameRange frameRange;
        h4ck::presenterPaint(m_presenter, cells.data(), m_cols, 0, m_rows, m_rows, m_provider.get());
    }

    void paintBound(bool showCursor, bool forceCursorRow)
    {
        if (m_presenter == nullptr || m_session < 0)
        {
            return;
        }
        if (Pane* pane = findPane(m_session))
        {
            // Marked text is drawn with the whole view, because its rows move as output scrolls.
            if (pane->scroll > 0 || pane->repaint || hasMark(*pane))
            {
                paintScrolled(*pane, showCursor);
                pane->repaint = pane->scroll > 0;
                return;
            }
        }
        int dirty[256];
        const int dirtyCount = m_harness->copyDirtyRows(m_session, dirty, 256);
        int cursorRow = 0;
        int cursorCol = 0;
        int cursorVisible = 0;
        const bool needCursor = !showCursor || forceCursorRow;
        const bool haveCursor = needCursor && m_harness->copyCursor(m_session, &cursorRow, &cursorCol, &cursorVisible) != 0;
        const bool hideCursor = haveCursor && cursorVisible != 0 && !showCursor;
        int row0 = 0;
        int rowCount = 0;
        if (dirtyCount > 0)
        {
            row0 = dirty[0];
            int rowLast = dirty[0];
            for (int i = 1; i < dirtyCount; ++i)
            {
                if (dirty[i] < row0)
                {
                    row0 = dirty[i];
                }
                if (dirty[i] > rowLast)
                {
                    rowLast = dirty[i];
                }
            }
            rowCount = rowLast - row0 + 1;
        }
        const bool cursorInSpan = haveCursor && cursorVisible != 0 && rowCount > 0 && cursorRow >= row0 && cursorRow < row0 + rowCount;
        if (rowCount > 0)
        {
            paintSpan(row0, rowCount, hideCursor, cursorRow, cursorCol);
        }
        if (haveCursor && cursorVisible != 0 && forceCursorRow && !cursorInSpan && cursorRow >= 0 && cursorRow < m_rows)
        {
            paintSpan(cursorRow, 1, hideCursor, cursorRow, cursorCol);
        }
    }

    void useSession(int session)
    {
        if (Pane* pane = findPane(session))
        {
            bind(*pane);
        }
    }

    void activate(int session)
    {
        useSession(session);
        if (m_harness != nullptr)
        {
            m_harness->selectSession(session);
        }
        m_latched = session;
    }

    bool splitFromTerminal(const std::shared_ptr<omni::ui::Window>& window) const
    {
        auto spaces = omni::ui::Workspace::getWindow("Terminal");
        if (!window || !spaces || !window->isDocked() || !spaces->isDocked())
        {
            return false;
        }
        const uint32_t dock = window->getDockId();
        return dock != 0 && dock != spaces->getDockId();
    }

    bool dockRightOfTerminal(const std::shared_ptr<omni::ui::Window>& window)
    {
        auto spaces = omni::ui::Workspace::getWindow("Terminal");
        if (!window || !spaces)
        {
            return false;
        }
        if (splitFromTerminal(window))
        {
            return true;
        }
        window->dockIn(spaces, omni::ui::WindowHandle::DockPosition::eRight, 0.78f);
        return splitFromTerminal(window);
    }

    void openPane(int session)
    {
        m_session = session;
        m_cols = 80;
        m_rows = 24;
        // These still point at the last bound pane. The new pane owns its own.
        m_presenter = nullptr;
        m_image.reset();
        const std::string path = displayPath(cwdOf(session));
        m_window = omni::ui::Window::create(shellWindowTitle(path, session));
        // The grid is the client area. The wheel scrolls the terminal, not this window.
        m_window->setFlags(omni::ui::Window::kWindowFlagNoSavedSettings | omni::ui::Window::kWindowFlagNoScrollbar |
                           omni::ui::Window::kWindowFlagNoScrollWithMouse);
        m_window->setPaddingX(0.f);
        m_window->setPaddingY(0.f);
        m_window->setVisible(true);
        m_window->setVisibilityChangedFn([this, session](const bool& visible) {
            if (!visible)
            {
                noteTabClosed(session);
            }
        });
        auto spaces = omni::ui::Workspace::getWindow("Terminal");
        auto dock = omni::ui::Workspace::getWindow("DockSpace");
        std::shared_ptr<omni::ui::Window> neighbor;
        int join = -1;
        for (const auto& other : m_panes)
        {
            if (splitFromTerminal(other.window))
            {
                neighbor = other.window;
                join = other.session;
                break;
            }
        }
        int placeBeside = 0;
        int dockWait = 0;
        if (neighbor)
        {
            // Dock on a later frame. The imgui window does not exist until it has
            // been drawn, and NoSavedSettings drops a dock recorded before that.
            // Matching the neighbor's size avoids a floating resize.
            m_window->setDockOrder(neighbor->getDockOrder() + 1);
            m_window->setPositionX(neighbor->getPositionX());
            m_window->setPositionY(neighbor->getPositionY());
            const float width = neighbor->getWidth();
            const float height = neighbor->getHeight();
            if (width > 1.f)
            {
                m_window->setWidth(width);
            }
            if (height > 1.f)
            {
                m_window->setHeight(height);
            }
            dockWait = 2;
        }
        else if (spaces)
        {
            placeBeside = 45;
        }
        else if (dock)
        {
            m_window->dockIn(dock, omni::ui::WindowHandle::DockPosition::eSame, 0.5f);
        }
        else
        {
            m_window->deferredDockIn("DockSpace");
        }
        if (join < 0 && !m_window->isDocked())
        {
            m_window->setWidth(960);
            m_window->setHeight(700);
        }
        m_window->setExclusiveKeyboard(true);
        m_window->setFocusPolicy(omni::ui::Window::FocusPolicy::eFocusOnAnyMouseDown);
        m_window->setRasterPolicy(omni::ui::RasterPolicy::eNever);
        m_window->focus();
        m_provider = omni::ui::ImageProvider::create<omni::ui::ByteImageProvider>();
        auto provider = m_provider;
        auto frame = m_window->getFrame();
        frame->setStyle(omni::ui::StyleContainer{ "Frame", omni::ui::StyleColorProperty::eBackgroundColor, 0xFF3F3F3Fu });
        auto wheel = [this, session](float x, float y, carb::input::KeyboardModifierFlags) {
            onWheel(session, x, y);
        };
        frame->setMouseWheelFn(wheel);
        frame->setScrollOnlyWindowHovered(false);
        frame->setBuildFn([this, frame, provider, session, wheel]() {
            takeClicks(session);
            if (Pane* pane = findPane(session))
            {
                const Vec2 avail = contentAvail();
                const float winW = pane->window ? pane->window->getWidth() : 0.f;
                const float winH = pane->window ? pane->window->getHeight() : 0.f;
                if (avail.x > 32.f && avail.y > 32.f && avail.x <= winW + 2.f && avail.y <= winH + 2.f)
                {
                    pane->viewW = avail.x;
                    pane->viewH = avail.y;
                }
            }
            omni::ui::ContainerStack::instance().push(frame);
            auto layer = omni::ui::ZStack::create();
            layer->setSendMouseEventsToBack(true);
            layer->setContentClipping(true);
            omni::ui::ContainerStack::instance().push(layer);
            auto image = omni::ui::ImageWithProvider::create(std::static_pointer_cast<omni::ui::ImageProvider>(provider));
            image->setAlignment(omni::ui::Alignment::eLeftTop);
            image->setMouseWheelFn(wheel);
            image->setScrollOnlyWindowHovered(false);
            useSession(session);
            m_image = image;
            if (const Pane* pane = findPane(session))
            {
                if (pane->viewW > 32.f && pane->viewH > 32.f)
                {
                    applyGrid(pane->viewW, pane->viewH);
                }
            }
            fitImage();
            if (Pane* pane = findPane(session))
            {
                remember(*pane);
                if (pane->window && (pane->session == frontSession() ||
                                     (m_harness != nullptr && pane->session == m_harness->selectedSession())))
                {
                    const std::string full = pane->window->getTitle();
                    paintMagentaTitle(full, tabLabel(full), pane->window->isDocked(), pane->window->getFocused());
                }
            }
            auto ticker = omni::ui::Frame::create();
            ticker->setStyle(omni::ui::StyleContainer{ "Frame", omni::ui::StyleColorProperty::eBackgroundColor, 0u });
            ticker->setMouseWheelFn(wheel);
            ticker->setScrollOnlyWindowHovered(false);
            ticker->setBuildFn([this, ticker, session]() {
                if (const Pane* pane = findPane(session))
                {
                    if (pane->window && (pane->session == frontSession() ||
                                         (m_harness != nullptr && pane->session == m_harness->selectedSession())))
                    {
                        const std::string full = pane->window->getTitle();
                        paintMagentaTitle(full, tabLabel(full), pane->window->isDocked(), pane->window->getFocused());
                    }
                }
                ticker->rebuild();
            });
            omni::ui::ContainerStack::instance().pop();
            omni::ui::ContainerStack::instance().pop();
        });
        m_window->setKeyPressedFn([this, session](int32_t, carb::input::KeyboardModifierFlags, bool down) {
            if (!down)
            {
                return;
            }
            const Pane* pane = findPane(session);
            if (pane == nullptr || !paneInFront(*pane))
            {
                return;
            }
            activate(session);
            arm();
        });
        m_window->setWidthChangedFn([this, session](const float&) {
            useSession(session);
            resizeSoon();
            if (Pane* pane = findPane(session))
            {
                remember(*pane);
            }
        });
        m_window->setHeightChangedFn([this, session](const float&) {
            useSession(session);
            resizeSoon();
            if (Pane* pane = findPane(session))
            {
                remember(*pane);
            }
        });
        Pane pane;
        pane.session = session;
        pane.leaf = path;
        pane.title = path;
        pane.window = m_window;
        pane.provider = m_provider;
        pane.image = m_image;
        pane.presenter = m_presenter;
        pane.cols = m_cols;
        pane.rows = m_rows;
        pane.bringForward = 45;
        pane.placeBeside = placeBeside;
        pane.dockSame = join;
        pane.dockWait = dockWait;
        m_panes.push_back(std::move(pane));
        retitleAll();
        m_harness->selectSession(session);
    }

    bool resizeSettled(Pane& pane, int cols, int rows)
    {
        bool down = false;
        int mouseX = 0;
        int mouseY = 0;
        if (carb::input::Mouse* mouse = mouseDevice())
        {
            down = m_input->getMouseValue(mouse, carb::input::MouseInput::eLeftButton) > 0.5f;
            const carb::Float2 at = m_input->getMouseCoordsPixel(mouse);
            mouseX = static_cast<int>(at.x);
            mouseY = static_cast<int>(at.y);
        }
        return pane.settle.step(m_frame, { cols, rows, 0, 0 }, down, mouseX, mouseY);
    }

    void applyGrid(float viewW, float viewH)
    {
        if (m_harness == nullptr || m_session < 0 || !m_window)
        {
            return;
        }
        const float scale = omni::ui::Workspace::getDpiScale();
        const float safe = scale > 0.1f ? scale : 1.f;
        const int cellW = h4ck::atlasCellWidth();
        const int cellH = h4ck::atlasCellHeight();
        // One pixel inside the client box. Matching it exactly still enables
        // the scrollbar, and the wheel then jitters on that last pixel.
        int pixelsWide = static_cast<int>(viewW * safe);
        int pixelsHigh = static_cast<int>(viewH * safe);
        if (pixelsWide > 1)
        {
            --pixelsWide;
        }
        if (pixelsHigh > 1)
        {
            --pixelsHigh;
        }
        if (pixelsWide < cellW * 2 || pixelsHigh < cellH * 2)
        {
            return;
        }
        int cols = pixelsWide / cellW;
        int rows = pixelsHigh / cellH;
        if (cols > 400)
        {
            cols = 400;
        }
        if (rows > 150)
        {
            rows = 150;
        }
        Pane* pane = findPane(m_session);
        if (cols == m_cols && rows == m_rows)
        {
            if (pane != nullptr)
            {
                pane->settle.reset();
            }
            return;
        }
        // Every new grid costs new CUDA buffers and a new Kit texture. A new pane takes its first size at once.
        if (pane != nullptr && pane->sized && !resizeSettled(*pane, cols, rows))
        {
            return;
        }
        m_cols = cols;
        m_rows = rows;
        if (pane != nullptr)
        {
            pane->sized = true;
            pane->settle.reset();
            clearMark(*pane);
        }
        m_harness->resize(m_session, rows, cols);
        fitImage();
    }

    void resizeSoon()
    {
        if (m_harness == nullptr || m_session < 0 || !m_window)
        {
            return;
        }
        float viewW = m_window->getWidth();
        float viewH = m_window->getHeight();
        if (const Pane* pane = findPane(m_session))
        {
            if (pane->viewW > 32.f && pane->viewH > 32.f)
            {
                viewW = pane->viewW;
                viewH = pane->viewH;
            }
        }
        applyGrid(viewW, viewH);
    }

    void fitImage()
    {
        if (!m_image)
        {
            return;
        }
        const int width = m_cols * h4ck::atlasCellWidth();
        const int height = m_rows * h4ck::atlasCellHeight();
        if (width < 1 || height < 1)
        {
            return;
        }
        m_image->setWidth(omni::ui::Pixel(static_cast<float>(width)));
        m_image->setHeight(omni::ui::Pixel(static_cast<float>(height)));
    }

    void arm()
    {
        m_armed = true;
        if (m_window)
        {
            m_window->focus();
        }
    }

    bool takesKeys() const
    {
        if (!m_armed || m_harness == nullptr || m_session < 0 || !m_window || !m_window->isVisible())
        {
            return false;
        }
        for (const auto& pane : m_panes)
        {
            if (pane.session == m_session)
            {
                return paneInFront(pane);
            }
        }
        return false;
    }

    bool keyDown(carb::input::KeyboardInput key) const
    {
        if (m_input == nullptr)
        {
            return false;
        }
        if (m_input->getKeyboardValue(nullptr, key) > 0.5f)
        {
            return true;
        }
        auto* window = omni::kit::getDefaultAppWindow();
        auto* keyboard = window != nullptr ? window->getKeyboard() : nullptr;
        return keyboard != nullptr && m_input->getKeyboardValue(keyboard, key) > 0.5f;
    }

    int polledMods() const
    {
        using carb::input::KeyboardInput;
        int mods = h4ck::kModNone;
        if (keyDown(KeyboardInput::eLeftShift) || keyDown(KeyboardInput::eRightShift))
        {
            mods |= h4ck::kModShift;
        }
        if (keyDown(KeyboardInput::eLeftControl) || keyDown(KeyboardInput::eRightControl))
        {
            mods |= h4ck::kModCtrl;
        }
        if (keyDown(KeyboardInput::eLeftAlt) || keyDown(KeyboardInput::eRightAlt))
        {
            mods |= h4ck::kModAlt;
        }
        return mods;
    }

    static uint32_t typedChar(carb::input::KeyboardInput key, bool shift)
    {
        using carb::input::KeyboardInput;
        if (key >= KeyboardInput::eA && key <= KeyboardInput::eZ)
        {
            const int index = static_cast<int>(key) - static_cast<int>(KeyboardInput::eA);
            return static_cast<uint32_t>(shift ? 'A' + index : 'a' + index);
        }
        if (key >= KeyboardInput::eKey0 && key <= KeyboardInput::eKey9)
        {
            const char* plain = "0123456789";
            const char* shifted = ")!@#$%^&*(";
            const int index = static_cast<int>(key) - static_cast<int>(KeyboardInput::eKey0);
            return static_cast<uint32_t>(shift ? shifted[index] : plain[index]);
        }
        if (key >= KeyboardInput::eNumpad0 && key <= KeyboardInput::eNumpad9)
        {
            return static_cast<uint32_t>('0' + static_cast<int>(key) - static_cast<int>(KeyboardInput::eNumpad0));
        }
        switch (key)
        {
            case KeyboardInput::eSpace: return ' ';
            case KeyboardInput::eApostrophe: return shift ? '"' : '\'';
            case KeyboardInput::eComma: return shift ? '<' : ',';
            case KeyboardInput::eMinus: return shift ? '_' : '-';
            case KeyboardInput::ePeriod: return shift ? '>' : '.';
            case KeyboardInput::eSlash: return shift ? '?' : '/';
            case KeyboardInput::eSemicolon: return shift ? ':' : ';';
            case KeyboardInput::eEqual: return shift ? '+' : '=';
            case KeyboardInput::eLeftBracket: return shift ? '{' : '[';
            case KeyboardInput::eBackslash: return shift ? '|' : '\\';
            case KeyboardInput::eRightBracket: return shift ? '}' : ']';
            case KeyboardInput::eGraveAccent: return shift ? '~' : '`';
            case KeyboardInput::eNumpadDivide: return '/';
            case KeyboardInput::eNumpadMultiply: return '*';
            case KeyboardInput::eNumpadSubtract: return '-';
            case KeyboardInput::eNumpadAdd: return '+';
            case KeyboardInput::eNumpadEqual: return '=';
            case KeyboardInput::eNumpadDel: return 0;
            default: return 0;
        }
    }

    void wakeCursor()
    {
        if (!m_wakeCursor)
        {
            return;
        }
        m_wakeCursor = false;
        const bool wasOff = !m_cursorOn;
        m_cursorOn = true;
        m_blinkAt = std::chrono::steady_clock::now();
        if (!wasOff)
        {
            return;
        }
        if (Pane* pane = findPane(m_session))
        {
            bind(*pane);
            paintBound(true, true);
            remember(*pane);
        }
    }

    void emitKey(carb::input::KeyboardInput key, int mods)
    {
        m_wakeCursor = true;
        // Typing moves the cursor that an unfinished Cut or Delete is following.
        m_erase.session = -1;
        if (key == carb::input::KeyboardInput::eCapsLock)
        {
            m_caps = !m_caps;
            return;
        }
        // Copying leaves the view where it is.
        if (!((mods & h4ck::kModCtrl) && (mods & h4ck::kModShift) && key == carb::input::KeyboardInput::eC))
        {
            stickToLive();
        }
        if (key == carb::input::KeyboardInput::eNumpadEnter)
        {
            m_harness->sendKey(m_session, VTERM_KEY_ENTER, mods);
            return;
        }
        handleKey(key, mods);
        if (vtermKey(key) != VTERM_KEY_NONE || (mods & h4ck::kModCtrl) || (mods & h4ck::kModAlt))
        {
            return;
        }
        const bool letter = key >= carb::input::KeyboardInput::eA && key <= carb::input::KeyboardInput::eZ;
        const bool upper = letter ? ((mods & h4ck::kModShift) != 0) != m_caps : (mods & h4ck::kModShift) != 0;
        const uint32_t code = typedChar(key, upper);
        if (code != 0)
        {
            m_harness->sendChar(m_session, code, h4ck::kModNone);
        }
    }

    void pollKeys()
    {
        const int front = frontSession();
        if (front < 0 || m_input == nullptr)
        {
            return;
        }
        if (Pane* pane = findPane(front))
        {
            bind(*pane);
        }
        if (!takesKeys())
        {
            return;
        }
        // Keys pressed while the Copy and Paste menu is open are not for the shell.
        const bool menuOpen = m_menu != nullptr && m_menu->isShown();
        if (menuOpen && keyDown(carb::input::KeyboardInput::eEscape))
        {
            m_menu->hide();
        }
        const int mods = polledMods();
        const int count = static_cast<int>(carb::input::KeyboardInput::eCount);
        for (int i = 1; i < count && i < static_cast<int>(sizeof m_held); ++i)
        {
            const auto key = static_cast<carb::input::KeyboardInput>(i);
            if (key == carb::input::KeyboardInput::eLeftShift || key == carb::input::KeyboardInput::eRightShift ||
                key == carb::input::KeyboardInput::eLeftControl || key == carb::input::KeyboardInput::eRightControl ||
                key == carb::input::KeyboardInput::eLeftAlt || key == carb::input::KeyboardInput::eRightAlt ||
                key == carb::input::KeyboardInput::eLeftSuper || key == carb::input::KeyboardInput::eRightSuper)
            {
                continue;
            }
            const bool down = keyDown(key);
            if (!down)
            {
                m_held[i] = 0;
                continue;
            }
            if (menuOpen)
            {
                m_held[i] = 250;
                continue;
            }
            const bool first = m_held[i] == 0;
            if (first && clipboardKey(key, mods))
            {
                // No repeat: a held Ctrl+C must not go on to interrupt.
                m_held[i] = 250;
                continue;
            }
            const bool repeat = m_held[i] == 18 || (m_held[i] > 18 && ((m_held[i] - 18) % 3) == 0);
            if (first || (repeat && key != carb::input::KeyboardInput::eCapsLock))
            {
                emitKey(key, mods);
            }
            if (m_held[i] < 250)
            {
                ++m_held[i];
            }
        }
    }

    void handleKey(carb::input::KeyboardInput keyboardKey, int mods)
    {
        if (m_harness == nullptr || m_session < 0)
        {
            return;
        }
        if ((mods & h4ck::kModCtrl) && (mods & h4ck::kModShift) && keyboardKey == carb::input::KeyboardInput::eC)
        {
            if (Pane* pane = findPane(m_session))
            {
                copyText(pane->markText);
            }
            return;
        }
        if ((mods & h4ck::kModCtrl) && (mods & h4ck::kModShift) && keyboardKey == carb::input::KeyboardInput::eV)
        {
            pasteInto(m_session);
            return;
        }
        const int mapped = vtermKey(keyboardKey);
        if (mapped != VTERM_KEY_NONE)
        {
            m_harness->sendKey(m_session, mapped, mods);
            return;
        }
        if ((mods & h4ck::kModCtrl) && keyboardKey >= carb::input::KeyboardInput::eA &&
            keyboardKey <= carb::input::KeyboardInput::eZ)
        {
            const uint32_t code = static_cast<uint32_t>('a' + (static_cast<int>(keyboardKey) - static_cast<int>(carb::input::KeyboardInput::eA)));
            m_harness->sendChar(m_session, code, mods);
        }
    }

    static bool onChar(const carb::input::KeyboardEvent&, void*)
    {
        return false;
    }

    h4ck::IHarness* m_harness = nullptr;
    std::vector<Pane> m_panes;
    h4ck::Presenter* m_presenter = nullptr;
    std::shared_ptr<omni::ui::Window> m_window;
    std::shared_ptr<omni::ui::ByteImageProvider> m_provider;
    std::shared_ptr<omni::ui::ImageWithProvider> m_image;
    carb::eventdispatcher::ObserverGuard m_update;
    carb::input::IInput* m_input = nullptr;
    carb::input::SubscriptionId m_keys = 0;
    int m_session = -1;
    int m_cols = 80;
    int m_rows = 24;
    int m_latched = -1;
    int m_seenFront = -2;
    int m_blinkSession = -1;
    int m_blinkDrawn = -1;
    bool m_cursorOn = true;
    bool m_phaseChanged = false;
    bool m_wakeCursor = false;
    bool m_armed = true;
    bool m_caps = false;
    bool m_suppressClose = false;
    std::vector<int> m_quit;
    std::chrono::steady_clock::time_point m_blinkAt = std::chrono::steady_clock::now();
    uint8_t m_held[128] = {};
    int m_frame = 0;
    int m_wheelFrame = -1;
    int m_gpuWarmupFrames = 120;
    std::shared_ptr<omni::ui::Menu> m_menu;
    int m_menuSession = -1;
    struct Erase
    {
        int session = -1;
        Span span;
        std::string text;
        h4ck::EraseWalk walk;
    };
    Erase m_erase;
    float m_menuX = 0.f;
    float m_menuY = 0.f;
};

const carb::PluginImplDesc kPluginImpl = {
    "h4ck.shell.plugin",
    "Shell pane.",
    "NVIDIA",
    carb::PluginHotReload::eDisabled,
    "dev",
};

} // namespace

CARB_PLUGIN_IMPL(kPluginImpl, ShellExtension)
CARB_PLUGIN_IMPL_DEPS(omni::kit::IApp, omni::kit::IAppWindowFactory, carb::logging::ILogging, h4ck::IHarness, carb::input::IInput)

void fillInterface(ShellExtension&)
{
}
