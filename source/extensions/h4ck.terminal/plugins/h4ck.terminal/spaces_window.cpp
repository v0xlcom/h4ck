#include "agent_resume.h"
#include "menu.h"

#include <h4ck/core/IHarness.h>

#include <carb/PluginUtils.h>
#include <carb/eventdispatcher/IEventDispatcher.h>
#include <carb/logging/Log.h>
#include <carb/settings/ISettings.h>
#include <carb/windowing/IWindowing.h>

#include <omni/ext/IExt.h>
#include <omni/kit/IApp.h>
#include <omni/ui/Alignment.h>
#include <omni/ui/Button.h>
#include <omni/ui/ContainerScope.h>
#include <omni/ui/Frame.h>
#include <omni/ui/HStack.h>
#include <omni/ui/Image.h>
#include <omni/ui/Label.h>
#include <omni/ui/Spacer.h>
#include <omni/ui/StyleContainer.h>
#include <omni/ui/VStack.h>
#include <omni/ui/ZStack.h>
#include <omni/ui/Window.h>
#include <omni/ui/Workspace.h>

#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <sstream>
#include <string>
#include <unistd.h>
#include <unordered_map>
#include <utility>
#include <vector>

namespace
{

constexpr uint32_t kMagenta = 0xFFFF00FFu;
constexpr uint32_t kModelGrey = 0xFF8A8A8Au;
constexpr float kModelSize = 14.f;

std::string homeDirectory()
{
    const char* home = std::getenv("HOME");
    return (home != nullptr && home[0] != '\0') ? std::string(home) : std::string();
}

std::string repoRoot()
{
    if (const char* env = std::getenv("H4CK_ROOT"); env != nullptr && env[0] != '\0')
    {
        return std::string(env);
    }
    char exe[4096];
    const ssize_t n = ::readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0)
    {
        return {};
    }
    exe[n] = '\0';
    std::string path(exe);
    for (;;)
    {
        const size_t slash = path.rfind('/');
        if (slash == std::string::npos || slash == 0)
        {
            return {};
        }
        path.resize(slash);
        if (::access((path + "/tools/reload-h4ck.sh").c_str(), F_OK) == 0)
        {
            return path;
        }
    }
}

std::string modelIconPath()
{
    const std::string root = repoRoot();
    return root.empty() ? std::string() : root + "/ico/model.svg";
}
constexpr uint32_t kCyan = 0xFFFFFF00u;
constexpr uint32_t kWhite = 0xFFFFFFFFu;

// /proc/<pid>/* can vanish mid-read (ESRCH). libstdc++ iostreams throw
// std::ios_failure from basic_filebuf::underflow on that; never use them here.
std::string readProcFile(const std::string& path)
{
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0)
    {
        return {};
    }
    std::string out;
    char buf[4096];
    for (;;)
    {
        const ssize_t n = ::read(fd, buf, sizeof buf);
        if (n > 0)
        {
            out.append(buf, static_cast<size_t>(n));
            continue;
        }
        ::close(fd);
        return n < 0 ? std::string{} : out;
    }
}

void collectProcesses(int pid, std::vector<int>& out, int depth)
{
    if (pid <= 1 || depth > 6 || out.size() > 48)
    {
        return;
    }
    for (const int seen : out)
    {
        if (seen == pid)
        {
            return;
        }
    }
    out.push_back(pid);
    const std::string text =
        readProcFile("/proc/" + std::to_string(pid) + "/task/" + std::to_string(pid) + "/children");
    std::istringstream children(text);
    int child = 0;
    while (children >> child)
    {
        collectProcesses(child, out, depth + 1);
    }
}

bool readProcStat(int pid, int& pgrp, int& tpgid, unsigned long& ticks)
{
    std::string line = readProcFile("/proc/" + std::to_string(pid) + "/stat");
    if (line.empty())
    {
        return false;
    }
    if (!line.empty() && line.back() == '\n')
    {
        line.pop_back();
    }
    const size_t mark = line.rfind(')');
    if (mark == std::string::npos || mark + 2 >= line.size())
    {
        return false;
    }
    std::istringstream rest(line.substr(mark + 2));
    char state = 0;
    int ppid = 0;
    int session = 0;
    int tty = 0;
    unsigned long flags = 0;
    unsigned long minflt = 0;
    unsigned long cminflt = 0;
    unsigned long majflt = 0;
    unsigned long cmajflt = 0;
    unsigned long utime = 0;
    unsigned long stime = 0;
    rest >> state >> ppid >> pgrp >> session >> tty >> tpgid >> flags >> minflt >> cminflt >> majflt >> cmajflt >> utime >> stime;
    if (!rest)
    {
        return false;
    }
    ticks = utime + stime;
    return true;
}

uint32_t dimColor(uint32_t color)
{
    const uint32_t alpha = color & 0xFF000000u;
    const uint32_t blue = ((color >> 16) & 0xFFu) / 3u;
    const uint32_t green = ((color >> 8) & 0xFFu) / 3u;
    const uint32_t red = (color & 0xFFu) / 3u;
    return alpha | (blue << 16) | (green << 8) | red;
}

class TerminalExtension : public omni::ext::IExt
{
public:
    void onStartup(const char*) override
    {
        m_harness = carb::getCachedInterface<h4ck::IHarness>();
        auto* dispatcher = carb::getCachedInterface<carb::eventdispatcher::IEventDispatcher>();
        if (dispatcher != nullptr)
        {
            m_update = dispatcher->observeEvent(carb::RStringKey("h4ck.terminal.refresh"), 0, omni::kit::kGlobalEventUpdate,
                                                [this](const carb::eventdispatcher::Event&) { refresh(); });
        }
        omni::ui::Workspace::setShowWindowFn("Terminal", [this](bool visible) {
            if (visible && !m_window)
            {
                build();
            }
            if (m_window)
            {
                m_window->setVisible(visible);
            }
        });
        h4ck::installAppMenu(m_harness);
        installShellPersistence();
    }

    void onShutdown() override
    {
        auto* settings = carb::getCachedInterface<carb::settings::ISettings>();
        const bool testing = settings != nullptr && settings->getAsBool("/app/isTestRun");
        if (!testing && m_harness != nullptr)
        {
            m_harness->saveShells();
        }
        h4ck::removeAppMenu();
        m_update.reset();
        if (m_window)
        {
            m_window->destroy();
        }
    }

private:
    // Shell windows keep a stable ImGui id after "###". Callers use the folder title.
    static std::string visibleTitle(const std::string& title)
    {
        const size_t cut = title.find("###");
        if (cut == std::string::npos)
        {
            return title;
        }
        return title.substr(0, cut);
    }

    static std::shared_ptr<omni::ui::WindowHandle> findNamedWindow(const std::string& name, std::string& actual)
    {
        if (auto exact = omni::ui::Workspace::getWindow(name))
        {
            actual = name;
            return exact;
        }
        for (const auto& handle : omni::ui::Workspace::getWindows())
        {
            if (!handle)
            {
                continue;
            }
            const std::string full = handle->getTitle();
            if (visibleTitle(full) == name)
            {
                actual = full;
                return handle;
            }
        }
        actual.clear();
        return {};
    }

    static std::string jsonEscape(const std::string& text)
    {
        std::string out;
        for (unsigned char c : text)
        {
            if (c == '\\' || c == '"')
            {
                out.push_back('\\');
                out.push_back(static_cast<char>(c));
            }
            else if (c >= 32)
            {
                out.push_back(static_cast<char>(c));
            }
        }
        return out;
    }

    void serveWindows()
    {
        char action[32];
        char title[256];
        if (m_harness->takeWindowRequest(action, static_cast<int>(sizeof action), title, static_cast<int>(sizeof title)) == 0)
        {
            dropConsoleCommand();
            return;
        }
        const std::string op = action;
        const std::string name = title;
        std::string result = "{\"ok\":false,\"error\":\"unknown window\"}\n";
        if (op == "list")
        {
            std::ostringstream out;
            out << "{\"ok\":true,\"windows\":[";
            bool first = true;
            for (const auto& handle : omni::ui::Workspace::getWindows())
            {
                if (!handle)
                {
                    continue;
                }
                const std::string windowTitle = visibleTitle(handle->getTitle());
                if (windowTitle.empty() || windowTitle == "DockSpace")
                {
                    continue;
                }
                const auto window = std::static_pointer_cast<omni::ui::Window>(handle);
                if (!first)
                {
                    out << ',';
                }
                first = false;
                out << "{\"title\":\"" << jsonEscape(windowTitle) << "\",\"visible\":" << (window->isVisible() ? "true" : "false")
                    << '}';
            }
            out << "]}\n";
            result = out.str();
        }
        else if (op == "show" || op == "hide" || op == "focus")
        {
            std::string actual;
            auto handle = findNamedWindow(name, actual);
            if (handle)
            {
                const bool show = op != "hide";
                if (!show)
                {
                    h4ck::HideKeepsShell keep;
                    omni::ui::Workspace::showWindow(actual, false);
                }
                else
                {
                    omni::ui::Workspace::showWindow(actual, true);
                    if (op == "focus")
                    {
                        handle->focus();
                    }
                }
                result = "{\"ok\":true}\n";
            }
        }
        else if (op == "app.quit" || op == "app.reload")
        {
            m_harness->finishWindowRequest("{\"ok\":true}\n");
            if (op == "app.reload")
            {
                // The same flag the console's Reload button sets.
                if (auto* settings = carb::getCachedInterface<carb::settings::ISettings>())
                {
                    settings->setBool("/exts/h4ck/menu/reload", true);
                }
            }
            else if (auto* app = carb::getCachedInterface<omni::kit::IApp>())
            {
                app->postQuit(0);
            }
            return;
        }
        else if (op == "layout.save" || op.rfind("console.", 0) == 0)
        {
            if (!runConsoleCommand(op, result))
            {
                return;
            }
        }
        m_harness->finishWindowRequest(result.c_str());
    }

    // h4ck.console answers these in Python on a later frame, so the request stays pending until then.
    bool runConsoleCommand(const std::string& name, std::string& result)
    {
        auto* settings = carb::getCachedInterface<carb::settings::ISettings>();
        if (settings == nullptr)
        {
            return false;
        }
        if (!m_commandSent)
        {
            settings->setString("/exts/h4ck/command/result", "");
            settings->setString("/exts/h4ck/command/name", name.c_str());
            m_commandSent = true;
            return false;
        }
        const char* reply = settings->getStringBuffer("/exts/h4ck/command/result");
        if (reply == nullptr || reply[0] == '\0')
        {
            return false;
        }
        result = std::string(reply) + "\n";
        dropConsoleCommand();
        return true;
    }

    void dropConsoleCommand()
    {
        if (!m_commandSent)
        {
            return;
        }
        m_commandSent = false;
        if (auto* settings = carb::getCachedInterface<carb::settings::ISettings>())
        {
            settings->setString("/exts/h4ck/command/name", "");
        }
    }

    bool m_commandSent = false;

    static bool restoreDelayed(h4ck::IHarness* harness)
    {
        if (harness == nullptr || harness->sessionCount() > 0)
        {
            return false;
        }
        static int frames = 0;
        constexpr int kDelay = 120;
        if (frames < kDelay)
        {
            ++frames;
            return true;
        }
        return false;
    }

    void refresh()
    {
        if (m_harness == nullptr)
        {
            return;
        }
        if (!restoreDelayed(m_harness))
        {
            restoreLastAgent(m_harness);
        }
        serveWindows();
        if (!m_window)
        {
            build();
        }
        const std::string signature = snapshot();
        const bool changed = !m_filled || signature != m_signature;
        m_filled = true;
        m_signature = signature;
        if (changed || m_paint < 3)
        {
            installFrame();
            m_window->getFrame()->rebuild();
            ++m_paint;
        }
        paintMarks();
    }

    void installFrame()
    {
        auto frame = m_window->getFrame();
        frame->setBuildFn([this, frame]() {
            omni::ui::ContainerStack::instance().push(frame);
            fill();
            omni::ui::ContainerStack::instance().pop();
        });
    }

    void build()
    {
        m_window = omni::ui::Window::create("Terminal");
        m_window->setFlags(omni::ui::Window::kWindowFlagNoSavedSettings);
        m_window->setWidth(280);
        m_window->setHeight(700);
        m_window->setVisible(true);
        installFrame();
    }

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
        if (trimmed.empty())
        {
            return "/";
        }
        const std::string home = homeDirectory();
        if (!home.empty() && trimmed == home)
        {
            return "~";
        }
        if (!home.empty() && trimmed.size() > home.size() &&
            trimmed.compare(0, home.size() + 1, home + "/") == 0)
        {
            return "~/" + trimmed.substr(home.size() + 1);
        }
        return trimmed;
    }

    std::vector<std::pair<int, std::string>> terminals() const
    {
        std::vector<std::pair<int, std::string>> rows;
        std::vector<std::pair<int, std::string>> found;
        const int sessions = m_harness->sessionCount();
        for (int i = 0; i < sessions; ++i)
        {
            int id = 0;
            int alive = 0;
            int exitCode = 0;
            char space[8];
            if (!m_harness->sessionAt(i, &id, space, static_cast<int>(sizeof space), &alive, &exitCode) || alive == 0)
            {
                continue;
            }
            char cwd[4096];
            cwd[0] = '\0';
            if (m_harness->copySessionCwd(id, cwd, static_cast<int>(sizeof cwd)) < 0)
            {
                cwd[0] = '\0';
            }
            found.emplace_back(id, displayPath(cwd));
        }
        std::unordered_map<std::string, int> totals;
        for (const auto& row : found)
        {
            totals[row.second] += 1;
        }
        std::unordered_map<std::string, int> seen;
        for (const auto& row : found)
        {
            std::string title = row.second;
            if (totals[row.second] > 1)
            {
                title += " #" + std::to_string(++seen[row.second]);
            }
            rows.emplace_back(row.first, title);
        }
        return rows;
    }

    std::string snapshot() const
    {
        std::ostringstream text;
        for (const auto& row : terminals())
        {
            text << row.first << ' ' << row.second << '\n';
        }
        return text.str();
    }

    static omni::ui::StyleContainer folderStyle(const char* scope, uint32_t textColor)
    {
        const auto align = static_cast<uint32_t>(omni::ui::Alignment::eLeftCenter);
        return omni::ui::StyleContainer{
            scope,
            omni::ui::StyleFloatProperty::ePadding, 0.f,
            omni::ui::StyleFloatProperty::ePaddingHeight, 0.f,
            omni::ui::StyleFloatProperty::eMargin, 0.f,
            omni::ui::StyleEnumProperty::eAlignment, align,
            omni::ui::StyleColorProperty::eColor, textColor,
        };
    }

    static omni::ui::StyleContainer captionStyle(uint32_t textColor)
    {
        omni::ui::StyleContainer style = folderStyle("Label", textColor);
        style.merge(folderStyle("Label:hovered", textColor));
        style.merge(folderStyle("Label:pressed", textColor));
        return style;
    }

    void paintTile(const std::shared_ptr<omni::ui::Button>& tile, uint32_t color)
    {
        if (!tile)
        {
            return;
        }
        auto block = [color](const char* scope) {
            return omni::ui::StyleContainer{ scope,
                                             omni::ui::StyleColorProperty::eBackgroundColor, color,
                                             omni::ui::StyleColorProperty::eBackgroundSelectedColor, color,
                                             omni::ui::StyleColorProperty::eBorderColor, color,
                                             omni::ui::StyleFloatProperty::eBorderWidth, 0.f,
                                             omni::ui::StyleFloatProperty::eBorderRadius, 0.f,
                                             omni::ui::StyleFloatProperty::eMargin, 0.f,
                                             omni::ui::StyleFloatProperty::ePadding, 0.f,
                                             omni::ui::StyleColorProperty::eColor, 0u };
        };
        omni::ui::StyleContainer style = block("Button");
        style.merge(block("Button:hovered"));
        style.merge(block("Button:pressed"));
        tile->setStyle(style);
    }

    bool sessionRun(int session, bool& ai, bool& busy, int& aiPid)
    {
        ai = false;
        busy = false;
        aiPid = -1;
        int pid = -1;
        const int clock = m_harness->copySessionPulse(session, &pid);
        if (clock < 0 || pid <= 1)
        {
            return false;
        }
        int shellPgrp = 0;
        int shellGroup = 0;
        unsigned long shellTicks = 0;
        if (!readProcStat(pid, shellPgrp, shellGroup, shellTicks))
        {
            return false;
        }
        (void)shellPgrp;
        (void)shellTicks;
        std::vector<int> tree;
        collectProcesses(pid, tree, 0);
        std::vector<int> roots;
        for (const int id : tree)
        {
            if (id != pid && !agentName(id).empty())
            {
                roots.push_back(id);
            }
        }
        ai = !roots.empty();
        for (const int root : roots)
        {
            std::vector<int> sub;
            collectProcesses(root, sub, 0);
            bool rootFront = false;
            for (const int id : sub)
            {
                int pgrp = 0;
                int tpgid = 0;
                unsigned long ticks = 0;
                if (!readProcStat(id, pgrp, tpgid, ticks))
                {
                    continue;
                }
                if (pgrp == shellGroup || id == shellGroup)
                {
                    rootFront = true;
                }
            }
            if (rootFront && aiPid < 0)
            {
                aiPid = root;
            }
        }
        Watch& watch = m_watch[session];
        const auto now = std::chrono::steady_clock::now();
        if (watch.seen && ai && watch.clock != clock)
        {
            const int ageMs = m_harness->sessionInputAgeMs(session);
            const bool fromUserInput = ageMs >= 0 && ageMs <= 700;
            if (!fromUserInput)
            {
                watch.busyUntil = now + std::chrono::milliseconds(500);
            }
        }
        watch.clock = clock;
        watch.seen = true;
        busy = ai && now < watch.busyUntil;
        return true;
    }

    static uint32_t modelTint(bool ai, bool busy, int64_t millis)
    {
        if (!ai)
        {
            return kModelGrey;
        }
        if (busy)
        {
            return (millis / 450) % 2 == 0 ? kCyan : kModelGrey;
        }
        return kWhite;
    }

    static void paintModel(const std::shared_ptr<omni::ui::Image>& image, uint32_t color)
    {
        if (!image)
        {
            return;
        }
        omni::ui::StyleContainer style{ "Image", omni::ui::StyleColorProperty::eColor, color };
        style.merge(omni::ui::StyleContainer{ "Image:hovered", omni::ui::StyleColorProperty::eColor, color });
        image->setStyle(style);
    }

    void paintMarks()
    {
        if (m_harness == nullptr)
        {
            return;
        }
        const int front = m_harness->selectedSession();
        const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count();
        const int phase = static_cast<int>((millis / 140) % 4);
        for (Mark& mark : m_marks)
        {
            bool ai = false;
            bool busy = false;
            int aiPid = -1;
            sessionRun(mark.session, ai, busy, aiPid);
            if (mark.session == front && aiPid > 1)
            {
                rememberAgent(aiPid);
            }
            const uint32_t tint = modelTint(ai, busy, millis);
            if (mark.model && mark.modelColor != tint)
            {
                mark.modelColor = tint;
                paintModel(mark.model, tint);
            }
            const uint32_t color = mark.session == front ? kMagenta : ai ? kCyan : kWhite;
            const uint32_t textColor = mark.session == front ? kMagenta : 0xFFE0E0E0u;
            if (mark.caption && mark.captionColor != textColor)
            {
                mark.captionColor = textColor;
                mark.caption->setStyle(captionStyle(textColor));
            }
            const uint32_t dim = dimColor(color);
            for (int i = 0; i < 4; ++i)
            {
                const uint32_t tile = busy && i != phase ? dim : color;
                if (mark.shown[i] == tile)
                {
                    continue;
                }
                mark.shown[i] = tile;
                paintTile(mark.tile[i], tile);
            }
        }
    }

    void fill()
    {
        m_marks.clear();
        auto column = omni::ui::VStack::create();
        column->setSpacing(1.f);
        omni::ui::ContainerStack::instance().push(column);
        auto add = omni::ui::Button::create("+");
        add->setWidth(omni::ui::Pixel(28.f));
        add->setHeight(omni::ui::Pixel(28.f));
        add->setClickedFn([this]() {
            char cwd[4096];
            cwd[0] = '\0';
            const int front = m_harness->selectedSession();
            if (front >= 0 && m_harness->copySessionCwd(front, cwd, static_cast<int>(sizeof cwd)) > 0)
            {
                m_harness->spawnIn(nullptr, cwd);
                return;
            }
            m_harness->spawn(nullptr);
        });
        omni::ui::StyleContainer rowStyle = folderStyle("Button", 0u);
        rowStyle.merge(folderStyle("Button:hovered", 0u));
        rowStyle.merge(folderStyle("Button:pressed", 0u));
        rowStyle.merge(folderStyle("Button.Label", 0u));
        rowStyle.merge(folderStyle("Button.Label:hovered", 0u));
        rowStyle.merge(folderStyle("Button.Label:pressed", 0u));
        const int front = m_harness == nullptr ? -1 : m_harness->selectedSession();
        for (const auto& row : terminals())
        {
            const int id = row.first;
            const std::string title = row.second;
            auto line = omni::ui::HStack::create();
            line->setWidth(omni::ui::Fraction(1.f));
            line->setHeight(omni::ui::Pixel(kModelSize));
            line->setSpacing(1.f);
            {
                omni::ui::ContainerScope<void> lineScope(line);
                auto icon = omni::ui::VStack::create();
                icon->setWidth(omni::ui::Pixel(11.f));
                icon->setHeight(omni::ui::Pixel(11.f));
                icon->setSpacing(1.f);
                Mark mark;
                mark.session = id;
                {
                    omni::ui::ContainerScope<void> iconScope(icon);
                    for (int gridRow = 0; gridRow < 2; ++gridRow)
                    {
                        auto cells = omni::ui::HStack::create();
                        cells->setSpacing(1.f);
                        cells->setHeight(omni::ui::Pixel(5.f));
                        omni::ui::ContainerScope<void> cellScope(cells);
                        for (int gridCol = 0; gridCol < 2; ++gridCol)
                        {
                            auto tile = omni::ui::Button::create("");
                            tile->setWidth(omni::ui::Pixel(5.f));
                            tile->setHeight(omni::ui::Pixel(5.f));
                            const int index = gridRow == 0 ? gridCol : (gridCol == 0 ? 3 : 2);
                            mark.tile[index] = tile;
                        }
                    }
                }
                const std::string modelIcon = modelIconPath();
                auto model = modelIcon.empty() ? omni::ui::Image::create("")
                                               : omni::ui::Image::create(modelIcon.c_str());
                model->setWidth(omni::ui::Pixel(kModelSize));
                model->setHeight(omni::ui::Pixel(kModelSize));
                model->setFillPolicy(omni::ui::Image::FillPolicy::ePreserveAspectFit);
                model->setAlignment(omni::ui::Alignment::eLeftCenter);
                mark.model = model;
                paintModel(model, kModelGrey);
                auto gap = omni::ui::Spacer::create();
                gap->setWidth(omni::ui::Pixel(4.f));
                gap->setHeight(omni::ui::Pixel(kModelSize));
                auto box = omni::ui::ZStack::create();
                box->setWidth(omni::ui::Fraction(1.f));
                box->setHeight(omni::ui::Pixel(kModelSize));
                box->setSendMouseEventsToBack(false);
                auto choose = [this, id]() {
                    if (m_harness == nullptr)
                    {
                        return;
                    }
                    m_harness->selectSession(id);
                    auto* settings = carb::getCachedInterface<carb::settings::ISettings>();
                    if (settings != nullptr)
                    {
                        settings->setInt("/exts/h4ck/terminals/show", id);
                    }
                };
                auto press = [choose](float, float, int32_t, carb::input::KeyboardModifierFlags) { choose(); };
                box->setMousePressedFn(press);
                {
                    omni::ui::ContainerScope<void> boxScope(box);
                    auto item = omni::ui::Button::create("");
                    item->setStyle(rowStyle);
                    item->setWidth(omni::ui::Fraction(1.f));
                    item->setHeight(omni::ui::Pixel(kModelSize));
                    item->setOpaqueForMouseEvents(true);
                    item->setClickedFn(choose);
                    item->setMousePressedFn(press);
                    const uint32_t textColor = id == front ? kMagenta : 0xFFE0E0E0u;
                    auto caption = omni::ui::Label::create(title);
                    caption->setStyle(captionStyle(textColor));
                    caption->setAlignment(omni::ui::Alignment::eLeftCenter);
                    caption->setWidth(omni::ui::Fraction(1.f));
                    caption->setHeight(omni::ui::Pixel(kModelSize));
                    caption->setOpaqueForMouseEvents(true);
                    caption->setMousePressedFn(press);
                    mark.caption = caption;
                    mark.captionColor = textColor;
                }
                m_marks.push_back(std::move(mark));
            }
        }
        auto rest = omni::ui::Spacer::create();
        rest->setHeight(omni::ui::Fraction(1.f));
        omni::ui::ContainerStack::instance().pop();
        (void)column;
    }

    struct Mark
    {
        int session = -1;
        std::shared_ptr<omni::ui::Button> tile[4];
        std::shared_ptr<omni::ui::Image> model;
        std::shared_ptr<omni::ui::Label> caption;
        uint32_t captionColor = 0;
        uint32_t modelColor = 0;
        uint32_t shown[4] = {0, 0, 0, 0};
    };

    struct Watch
    {
        int clock = -1;
        bool seen = false;
        std::chrono::steady_clock::time_point busyUntil{};
    };

    h4ck::IHarness* m_harness = nullptr;
    std::shared_ptr<omni::ui::Window> m_window;
    carb::eventdispatcher::ObserverGuard m_update;
    std::string m_signature;
    bool m_filled = false;
    int m_paint = 0;
    std::vector<Mark> m_marks;
    std::unordered_map<int, Watch> m_watch;
};

const carb::PluginImplDesc kPluginImpl = {
    "h4ck.terminal.plugin",
    "Terminal window.",
    "NVIDIA",
    carb::PluginHotReload::eDisabled,
    "dev",
};

} // namespace

CARB_PLUGIN_IMPL(kPluginImpl, TerminalExtension)
CARB_PLUGIN_IMPL_DEPS(omni::kit::IApp, carb::logging::ILogging, carb::windowing::IWindowing, h4ck::IHarness)

void fillInterface(TerminalExtension&)
{
}
