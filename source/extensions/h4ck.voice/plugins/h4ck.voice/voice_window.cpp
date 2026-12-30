// The Voice window. While it is open, voice/build/h4ck-voice runs with the model in GPU memory, and the hooks of the
// AI CLIs find its socket. Closing the window ends that program.

#include <carb/PluginUtils.h>
#include <carb/eventdispatcher/IEventDispatcher.h>
#include <carb/logging/Log.h>
#include <carb/settings/ISettings.h>

#include <omni/ext/IExt.h>
#include <omni/kit/IApp.h>
#include <omni/ui/Button.h>
#include <omni/ui/ContainerScope.h>
#include <omni/ui/Frame.h>
#include <omni/ui/HStack.h>
#include <omni/ui/Label.h>
#include <omni/ui/StyleContainer.h>
#include <omni/ui/VStack.h>
#include <omni/ui/Window.h>
#include <omni/ui/Workspace.h>

#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace
{

constexpr uint32_t kMagenta = 0xFFFF00FFu;
constexpr uint32_t kGrey = 0xFF8A8A8Au;
constexpr uint32_t kWhite = 0xFFE0E0E0u;

std::string repoRoot()
{
    if (const char* env = std::getenv("H4CK_ROOT"); env != nullptr && env[0] != '\0')
    {
        return env;
    }
    char exe[4096];
    const ssize_t n = ::readlink("/proc/self/exe", exe, sizeof exe - 1);
    std::string path(exe, n > 0 ? static_cast<size_t>(n) : 0);
    for (size_t slash; (slash = path.rfind('/')) != std::string::npos && slash != 0;)
    {
        path.resize(slash);
        if (::access((path + "/voice/build.sh").c_str(), F_OK) == 0)
        {
            return path;
        }
    }
    return {};
}

class VoiceExtension : public omni::ext::IExt
{
public:
    void onStartup(const char*) override
    {
        auto* dispatcher = carb::getCachedInterface<carb::eventdispatcher::IEventDispatcher>();
        if (dispatcher != nullptr)
        {
            m_update = dispatcher->observeEvent(carb::RStringKey("h4ck.voice.frame"), 0, omni::kit::kGlobalEventUpdate,
                                                [this](const carb::eventdispatcher::Event&) { onFrame(); });
        }
        omni::ui::Workspace::setShowWindowFn("Voice", [this](bool visible) {
            if (visible && !m_window)
            {
                build();
            }
            if (m_window)
            {
                m_window->setVisible(visible);
            }
        });
        // It exists from the start, so that `h4ck window show Voice` and a saved layout find it.
        build();
        m_window->setVisible(false);
    }

    void onShutdown() override
    {
        m_update.reset();
        closeEngine();
        // The engine ends by itself now. Waiting for it here would hold up Kit's own shutdown, and even 0.15 s of that
        // made the graphics driver time out (Xid 109).
        m_status.reset();
        m_text.reset();
        if (m_window)
        {
            m_window->destroy();
            m_window.reset();
        }
    }

private:
    void build()
    {
        m_window = omni::ui::Window::create("Voice");
        m_window->setFlags(omni::ui::Window::kWindowFlagNoSavedSettings | omni::ui::Window::kWindowFlagNoScrollbar);
        m_window->setWidth(360);
        m_window->setHeight(150);
        auto frame = m_window->getFrame();
        frame->setBuildFn([this, frame]() {
            omni::ui::ContainerStack::instance().push(frame);
            fill();
            omni::ui::ContainerStack::instance().pop();
        });
    }

    void fill()
    {
        auto column = omni::ui::VStack::create();
        column->setSpacing(4.f);
        omni::ui::ContainerStack::instance().push(column);
        m_status = omni::ui::Label::create("");
        m_status->setHeight(omni::ui::Pixel(20.f));
        m_text = omni::ui::Label::create("");
        m_text->setWordWrap(true);
        paint();
        auto row = omni::ui::HStack::create();
        row->setHeight(omni::ui::Pixel(24.f));
        row->setSpacing(4.f);
        omni::ui::ContainerStack::instance().push(row);
        auto stop = omni::ui::Button::create("Stop");
        stop->setClickedFn([this]() { send("stop"); });
        auto test = omni::ui::Button::create("Test");
        test->setClickedFn([this]() { send("test"); });
        omni::ui::ContainerStack::instance().pop();
        omni::ui::ContainerStack::instance().pop();
    }

    void show(const std::string& status, uint32_t color)
    {
        if (status != m_statusText || color != m_color)
        {
            m_statusText = status;
            m_color = color;
            paint();
        }
    }

    void paint()
    {
        if (m_status)
        {
            m_status->setText(m_statusText);
            m_status->setStyle(omni::ui::StyleContainer{ "Label", omni::ui::StyleColorProperty::eColor, m_color });
        }
        if (m_text)
        {
            m_text->setText(m_spoken);
        }
    }

    void onFrame()
    {
        // A restored layout places the window itself.
        auto* settings = carb::getCachedInterface<carb::settings::ISettings>();
        if (m_open && m_dockFrames > 0 && --m_dockFrames == 0 && (settings == nullptr || !settings->getAsBool("/exts/h4ck/layout/restoring")))
        {
            auto terminal = omni::ui::Workspace::getWindow("Terminal");
            if (terminal && m_window && !m_window->isDocked())
            {
                m_window->dockIn(terminal, omni::ui::WindowHandle::DockPosition::eBottom, 0.35f);
            }
        }
        // Kit shows a window that was hidden before its first frames. It is hidden again once they are over.
        if (m_startFrames > 0)
        {
            if (--m_startFrames == 0 && m_window)
            {
                m_window->setVisible(false);
            }
            return;
        }
        // omni.ui does not report every way a window can close, so its state is read.
        const bool open = m_window && m_window->isVisible();
        if (open && !m_open)
        {
            m_tried = false;
        }
        if (!open && m_open)
        {
            closeEngine();
        }
        m_open = open;
        reap();
        if (m_open && m_pid <= 0 && !m_tried)
        {
            m_tried = true;
            startEngine();
        }
        readEngine();
    }

    void startEngine()
    {
        const std::string folder = repoRoot() + "/voice";
        const std::string program = folder + "/build/h4ck-voice";
        std::string model = folder + "/models/kokoro-82m-f16.gguf";
        std::string voice = folder + "/models/kokoro-voice-bf_emma.gguf";
        std::string germanModel = folder + "/models/kokoro-german-victoria-f16.gguf";
        std::string germanVoice = folder + "/models/kokoro-voice-victoria.gguf";
        if (::access(program.c_str(), X_OK) != 0)
        {
            show("Not built yet: run voice/build.sh", kMagenta);
            return;
        }
        int in[2];
        int out[2];
        if (::pipe2(in, O_CLOEXEC) != 0)
        {
            return;
        }
        if (::pipe2(out, O_CLOEXEC | O_NONBLOCK) != 0)
        {
            ::close(in[0]);
            ::close(in[1]);
            return;
        }
        // The engine must write without losing lines; only this end may not wait.
        ::fcntl(out[1], F_SETFL, 0);
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_adddup2(&actions, in[0], STDIN_FILENO);
        posix_spawn_file_actions_adddup2(&actions, out[1], STDOUT_FILENO);
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
        // Kit's library paths are not for this program.
        std::vector<char*> env;
        for (char** item = environ; *item != nullptr; ++item)
        {
            if (std::strncmp(*item, "LD_", 3) != 0)
            {
                env.push_back(*item);
            }
        }
        env.push_back(nullptr);
        char* argv[] = { const_cast<char*>(program.c_str()), model.data(), voice.data(), germanModel.data(), germanVoice.data(), nullptr };
        pid_t pid = 0;
        if (posix_spawn(&pid, program.c_str(), &actions, nullptr, argv, env.data()) == 0)
        {
            m_pid = pid;
            m_german = false;
            m_in = in[1];
            m_out = out[0];
            show("Loading...", kGrey);
        }
        else
        {
            ::close(in[1]);
            ::close(out[0]);
            show("Could not start the voice", kMagenta);
        }
        posix_spawn_file_actions_destroy(&actions);
        ::close(in[0]);
        ::close(out[1]);
    }

    // The engine ends when its stdin closes.
    void closeEngine()
    {
        if (m_in >= 0)
        {
            ::close(m_in);
            m_in = -1;
        }
        m_spoken.clear();
        show("", kGrey);
    }

    void reap()
    {
        if (m_pid <= 0 || ::waitpid(m_pid, nullptr, WNOHANG) != m_pid)
        {
            return;
        }
        readEngine();
        const bool unexpected = m_in >= 0;
        m_pid = 0;
        ::close(m_out);
        m_out = -1;
        m_pending.clear();
        if (unexpected)
        {
            ::close(m_in);
            m_in = -1;
            if (!m_failed)
            {
                show("The voice ended. Close and open this window to start it again", kMagenta);
            }
        }
        m_failed = false;
    }

    void send(const std::string& line)
    {
        const std::string text = line + "\n";
        // Kit ignores SIGPIPE, and a dead engine is noticed by reap().
        if (m_in >= 0 && ::write(m_in, text.data(), text.size()) < 0)
        {
            CARB_LOG_WARN("h4ck.voice: the voice does not answer");
        }
    }

    void readEngine()
    {
        if (m_out < 0)
        {
            return;
        }
        char buffer[2048];
        for (ssize_t n; (n = ::read(m_out, buffer, sizeof buffer)) > 0;)
        {
            m_pending.append(buffer, static_cast<size_t>(n));
        }
        for (size_t end; (end = m_pending.find('\n')) != std::string::npos;)
        {
            const std::string line = m_pending.substr(0, end);
            m_pending.erase(0, end + 1);
            if (m_in >= 0)
            {
                onLine(line);
            }
        }
    }

    void onLine(const std::string& line)
    {
        const size_t space = line.find(' ');
        const std::string word = line.substr(0, space);
        const std::string rest = space == std::string::npos ? std::string() : line.substr(space + 1);
        if (word == "german")
        {
            m_german = true;
        }
        else if (word == "ready")
        {
            m_ready = std::string(m_german ? "Emma and Victoria are on (" : "Emma is on (") + rest + ")";
            show(m_ready, kWhite);
        }
        else if (word == "voice")
        {
            m_speaker = rest;
        }
        else if (word == "speaking")
        {
            m_spoken = rest;
            show(m_speaker + " is speaking", kMagenta);
            paint();
        }
        else if (word == "idle")
        {
            show(m_ready, kWhite);
        }
        else if (word == "listening")
        {
            show(m_ready + ", silent while the microphone is in use", kWhite);
        }
        else if (word == "error")
        {
            m_failed = true;
            show("Error: " + rest, kMagenta);
        }
    }

    std::shared_ptr<omni::ui::Window> m_window;
    std::shared_ptr<omni::ui::Label> m_status;
    std::shared_ptr<omni::ui::Label> m_text;
    carb::eventdispatcher::ObserverGuard m_update;
    std::string m_statusText;
    std::string m_spoken;
    std::string m_ready;
    std::string m_speaker = "Emma";
    std::string m_pending;
    uint32_t m_color = kGrey;
    int m_startFrames = 10;
    int m_dockFrames = 5; // Frames to wait after the first opening before the window is docked.
    bool m_open = false;
    bool m_tried = false;
    bool m_failed = false;
    bool m_german = false; // The German voice is loaded.
    pid_t m_pid = 0;
    int m_in = -1;
    int m_out = -1;
};

const carb::PluginImplDesc kPluginImpl = {
    "h4ck.voice.plugin",
    "Voice window.",
    "NVIDIA",
    carb::PluginHotReload::eDisabled,
    "dev",
};

} // namespace

CARB_PLUGIN_IMPL(kPluginImpl, VoiceExtension)
CARB_PLUGIN_IMPL_DEPS(omni::kit::IApp, carb::logging::ILogging)

void fillInterface(VoiceExtension&)
{
}
