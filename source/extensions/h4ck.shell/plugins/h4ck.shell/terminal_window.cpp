#include "frame.h"
#include "glyph_atlas.h"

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
#include <omni/ui/ZStack.h>
#include <omni/ui/StyleContainer.h>
#include <omni/ui/Window.h>
#include <omni/ui/Workspace.h>

#include <vterm_keycodes.h>

#include <nvToolsExt.h>

#include <algorithm>
#include <chrono>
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
};

Vec2 contentAvail()
{
    static ImGuiDraw draw;
    return draw.contentAvail();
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
        int scroll = 0;
        int seenHistory = -1;
        bool repaint = false;
        bool selActive = false;
        bool selDragging = false;
        int selRow0 = 0;
        int selCol0 = 0;
        int selRow1 = 0;
        int selCol1 = 0;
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
        const uint32_t dockId = pane.window->getDockId();
        for (const auto& other : m_panes)
        {
            if (other.session != pane.session && other.window && other.window->isDocked() &&
                other.window->getDockId() == dockId && other.window->isSelectedInDock())
            {
                return false;
            }
        }
        const std::vector<std::shared_ptr<omni::ui::WindowHandle>> windows = omni::ui::Workspace::getDockedWindows(dockId);
        const uint32_t index = omni::ui::Workspace::getSelectedWindowIndex(dockId);
        return index < windows.size() && windows[index] && windows[index]->getTitle() == pane.window->getTitle();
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
        pollSelectionDrag();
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
        if (Pane* shown = findPane(interactive))
        {
            if (shown->window)
            {
                if (auto content = shown->window->getFrame())
                {
                    content->rebuild();
                }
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
        static int menuWait = 0;
        const bool waitForMenu = omni::ui::Workspace::getWindow("h4ck") != nullptr && !menuHoldsTheTop() && menuWait < 90;
        if (waitForMenu)
        {
            ++menuWait;
        }
        for (auto& pane : m_panes)
        {
            if (pane.window && !splitFromTerminal(pane.window) && waitForMenu)
            {
                pane.placeBeside = 45;
            }
            else if (pane.placeBeside > 0 && pane.window)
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

    bool cellAt(const Pane& pane, float screenX, float screenY, int& row, int& col) const
    {
        row = 0;
        col = 0;
        if (pane.image == nullptr || pane.cols < 1 || pane.rows < 1)
        {
            return false;
        }
        const float width = pane.image->getComputedWidth();
        const float height = pane.image->getComputedHeight();
        if (width < 1.f || height < 1.f)
        {
            return false;
        }
        const float localX = screenX - pane.image->getScreenPositionX();
        const float localY = screenY - pane.image->getScreenPositionY();
        col = static_cast<int>(localX / (width / static_cast<float>(pane.cols)));
        row = static_cast<int>(localY / (height / static_cast<float>(pane.rows)));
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

    void wheelCell(const Pane& pane, int& row, int& col) const
    {
        if (m_input == nullptr)
        {
            return;
        }
        auto* window = omni::kit::getDefaultAppWindow();
        carb::input::Mouse* mouse = window != nullptr ? window->getMouse() : nullptr;
        if (mouse == nullptr)
        {
            return;
        }
        const carb::Float2 point = m_input->getMouseCoordsPixel(mouse);
        cellAt(pane, point.x, point.y, row, col);
    }

    static void normalizeSelection(int rows, int cols, int& r0, int& c0, int& r1, int& c1)
    {
        if (r0 > r1 || (r0 == r1 && c0 > c1))
        {
            std::swap(r0, r1);
            std::swap(c0, c1);
        }
        if (r0 < 0)
        {
            r0 = 0;
        }
        if (r1 >= rows)
        {
            r1 = rows - 1;
        }
        if (c0 < 0)
        {
            c0 = 0;
        }
        if (c1 >= cols)
        {
            c1 = cols - 1;
        }
    }

    static void invertCell(h4ck::Cell& cell)
    {
        const uint32_t fg = cell.fg;
        cell.fg = cell.bg;
        cell.bg = fg;
    }

    void applySelection(Pane& pane, std::vector<h4ck::Cell>& cells) const
    {
        if (!pane.selActive || m_cols < 1 || m_rows < 1)
        {
            return;
        }
        int r0 = pane.selRow0;
        int c0 = pane.selCol0;
        int r1 = pane.selRow1;
        int c1 = pane.selCol1;
        normalizeSelection(m_rows, m_cols, r0, c0, r1, c1);
        for (int row = r0; row <= r1; ++row)
        {
            const int left = row == r0 ? c0 : 0;
            const int right = row == r1 ? c1 : m_cols - 1;
            for (int col = left; col <= right; ++col)
            {
                invertCell(cells[static_cast<size_t>(row) * m_cols + col]);
            }
        }
    }

    std::string selectionText(const Pane& pane) const
    {
        if (!pane.selActive || m_harness == nullptr)
        {
            return {};
        }
        std::vector<h4ck::Cell> cells(static_cast<size_t>(m_rows) * m_cols);
        const int history = m_harness->copyViewport(pane.session, pane.scroll, cells.data(), m_rows, m_cols);
        if (history < 0)
        {
            return {};
        }
        int r0 = pane.selRow0;
        int c0 = pane.selCol0;
        int r1 = pane.selRow1;
        int c1 = pane.selCol1;
        normalizeSelection(m_rows, m_cols, r0, c0, r1, c1);
        std::string out;
        for (int row = r0; row <= r1; ++row)
        {
            if (row != r0)
            {
                out.push_back('\n');
            }
            const int left = row == r0 ? c0 : 0;
            const int right = row == r1 ? c1 : m_cols - 1;
            std::string line;
            for (int col = left; col <= right; ++col)
            {
                const h4ck::Cell& cell = cells[static_cast<size_t>(row) * m_cols + col];
                const uint32_t cp = cell.codepoint;
                if (cp == 0 || cp == ' ')
                {
                    line.push_back(' ');
                }
                else if (cp < 128)
                {
                    line.push_back(static_cast<char>(cp));
                }
            }
            while (!line.empty() && line.back() == ' ')
            {
                line.pop_back();
            }
            out += line;
        }
        return out;
    }

    void copySelectionToClipboard(const Pane& pane)
    {
        const std::string text = selectionText(pane);
        if (text.empty())
        {
            return;
        }
        auto* windowing = carb::getCachedInterface<carb::windowing::IWindowing>();
        if (windowing != nullptr && windowing->setClipboard != nullptr)
        {
            windowing->setClipboard(nullptr, text.c_str());
        }
    }

    void pasteFromClipboard()
    {
        if (m_harness == nullptr || m_session < 0)
        {
            return;
        }
        auto* windowing = carb::getCachedInterface<carb::windowing::IWindowing>();
        if (windowing != nullptr && windowing->getClipboard != nullptr)
        {
            const char* text = windowing->getClipboard(nullptr);
            if (text != nullptr)
            {
                m_harness->writeBytes(m_session, text, static_cast<int>(std::strlen(text)));
            }
        }
    }

    void handleRightClick(Pane& pane)
    {
        if (pane.selActive && !selectionText(pane).empty())
        {
            copySelectionToClipboard(pane);
            return;
        }
        pasteFromClipboard();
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

    void pollSelectionDrag()
    {
        if (m_input == nullptr)
        {
            return;
        }
        auto* window = omni::kit::getDefaultAppWindow();
        carb::input::Mouse* mouse = window != nullptr ? window->getMouse() : nullptr;
        if (mouse == nullptr)
        {
            return;
        }
        const carb::Float2 point = m_input->getMouseCoordsPixel(mouse);
        for (auto& pane : m_panes)
        {
            if (!pane.selDragging || !paneInFront(pane))
            {
                continue;
            }
            int row = 0;
            int col = 0;
            if (cellAt(pane, point.x, point.y, row, col))
            {
                if (row != pane.selRow1 || col != pane.selCol1)
                {
                    pane.selRow1 = row;
                    pane.selCol1 = col;
                    pane.repaint = true;
                }
            }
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
        if (Pane* pane = findPane(m_session))
        {
            if (pane->scroll == 0 && pane->selActive)
            {
                int r0 = pane->selRow0;
                int c0 = pane->selCol0;
                int r1 = pane->selRow1;
                int c1 = pane->selCol1;
                normalizeSelection(m_rows, m_cols, r0, c0, r1, c1);
                for (int local = 0; local < copied; ++local)
                {
                    const int row = row0 + local;
                    if (row < r0 || row > r1)
                    {
                        continue;
                    }
                    const int left = row == r0 ? c0 : 0;
                    const int right = row == r1 ? c1 : m_cols - 1;
                    for (int col = left; col <= right; ++col)
                    {
                        invertCell(cells[static_cast<size_t>(local) * m_cols + col]);
                    }
                }
            }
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
        if (Pane* pane = findPane(m_session))
        {
            applySelection(*pane, cells);
        }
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
            if (pane->scroll > 0 || pane->repaint)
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

    bool savedDockPosition(const char* name, omni::ui::WindowHandle::DockPosition& position) const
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

    bool menuHoldsTheTop() const
    {
        auto menu = omni::ui::Workspace::getWindow("h4ck");
        if (!menu || !menu->isDocked())
        {
            return false;
        }
        const uint32_t id = menu->getDockId();
        if (id == 0 || omni::ui::Workspace::getDockPosition(id) != omni::ui::WindowHandle::DockPosition::eTop)
        {
            return false;
        }
        const float height = omni::ui::Workspace::getDockIdHeight(id);
        const float width = omni::ui::Workspace::getDockIdWidth(id);
        const float main = omni::ui::Workspace::getMainWindowWidth();
        return height >= 1.f && height <= 80.f && main > 1.f && width + 8.f >= main;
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
        float ratio = 0.78f;
        omni::ui::WindowHandle::DockPosition position = omni::ui::WindowHandle::DockPosition::eRight;
        auto* settings = carb::getCachedInterface<carb::settings::ISettings>();
        if (settings != nullptr && settings->getAsBool("/exts/h4ck/layout/ready") &&
            settings->getAsBool("/exts/h4ck/layout/hasTerminal"))
        {
            if (!settings->getAsBool("/exts/h4ck/layout/terminalDocked"))
            {
                window->undock();
                window->setPositionX(settings->getAsFloat("/exts/h4ck/layout/terminalX"));
                window->setPositionY(settings->getAsFloat("/exts/h4ck/layout/terminalY"));
                const float width = settings->getAsFloat("/exts/h4ck/layout/terminalW");
                const float height = settings->getAsFloat("/exts/h4ck/layout/terminalH");
                if (width > 1.f)
                {
                    window->setWidth(width);
                }
                if (height > 1.f)
                {
                    window->setHeight(height);
                }
                return true;
            }
            const float saved = settings->getAsFloat("/exts/h4ck/layout/terminalRatio");
            if (saved >= 0.05f && saved <= 0.95f)
            {
                ratio = saved;
            }
            savedDockPosition(settings->getStringBuffer("/exts/h4ck/layout/terminalPosition"), position);
        }
        window->dockIn(spaces, position, ratio);
        return splitFromTerminal(window);
    }

    void openPane(int session)
    {
        m_session = session;
        m_cols = 80;
        m_rows = 24;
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
        frame->setMousePressedFn([this, session](float, float, int32_t, carb::input::KeyboardModifierFlags) {
            const Pane* pane = findPane(session);
            if (pane == nullptr || !paneInFront(*pane))
            {
                return;
            }
            activate(session);
            arm();
        });
        frame->setMouseWheelFn(wheel);
        frame->setScrollOnlyWindowHovered(false);
        frame->setBuildFn([this, frame, provider, session, wheel]() {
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
            image->setMousePressedFn([this, session](float x, float y, int32_t button,
                                                     carb::input::KeyboardModifierFlags mods) {
                Pane* pane = findPane(session);
                if (pane == nullptr || !paneInFront(*pane))
                {
                    return;
                }
                activate(session);
                arm();
                const bool shift = (static_cast<int>(mods) & h4ck::kModShift) != 0;
                if (button == 1)
                {
                    bind(*pane);
                    handleRightClick(*pane);
                    return;
                }
                if (button != 0)
                {
                    return;
                }
                if (shift)
                {
                    int row = 0;
                    int col = 0;
                    if (!cellAt(*pane, x, y, row, col))
                    {
                        return;
                    }
                    pane->selActive = true;
                    pane->selDragging = true;
                    pane->selRow0 = row;
                    pane->selCol0 = col;
                    pane->selRow1 = row;
                    pane->selCol1 = col;
                    pane->repaint = true;
                    return;
                }
                pane->selActive = false;
                pane->selDragging = false;
            });
            image->setMouseReleasedFn([this, session](float, float, int32_t button, carb::input::KeyboardModifierFlags) {
                if (button != 0)
                {
                    return;
                }
                if (Pane* pane = findPane(session))
                {
                    pane->selDragging = false;
                }
            });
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
        if (cols == m_cols && rows == m_rows)
        {
            return;
        }
        m_cols = cols;
        m_rows = rows;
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
        if (key == carb::input::KeyboardInput::eCapsLock)
        {
            m_caps = !m_caps;
            return;
        }
        stickToLive();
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
            const bool first = m_held[i] == 0;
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
                copySelectionToClipboard(*pane);
            }
            return;
        }
        if ((mods & h4ck::kModCtrl) && (mods & h4ck::kModShift) && keyboardKey == carb::input::KeyboardInput::eV)
        {
            auto* windowing = carb::getCachedInterface<carb::windowing::IWindowing>();
            if (windowing != nullptr && windowing->getClipboard != nullptr)
            {
                const char* text = windowing->getClipboard(nullptr);
                if (text != nullptr)
                {
                    m_harness->writeBytes(m_session, text, static_cast<int>(std::strlen(text)));
                }
            }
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
