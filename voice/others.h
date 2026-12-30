// Pauses what other programs play while the voice speaks, and lets it go on afterwards.
// Players that can be paused are asked over D-Bus (MPRIS). Every other sound is faded down to 10 %.
#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <pulse/pulseaudio.h>
#include <string>
#include <sys/stat.h>
#include <systemd/sd-bus.h>
#include <thread>
#include <vector>

namespace h4ck
{

class Others
{
public:
    std::string only; // For tests: leave all programs alone whose name does not begin with this.

    void begin()
    {
        m_thread = std::thread([this] { run(); });
    }

    // The voice is about to speak. Asked again for each sentence, so that what began to play meanwhile gets quiet too.
    void quiet()
    {
        tell([this] {
            m_speaking = true;
            m_look = true;
        });
    }

    // Nothing more to say for now. The others wait a moment, in case another sentence follows.
    void release()
    {
        tell([this] {
            if (m_speaking)
            {
                m_speaking = false;
                m_silentSince = std::chrono::steady_clock::now();
            }
        });
    }

    // Lets everything go on and returns when that is done.
    void end()
    {
        tell([this] { m_quit = true; });
        if (m_thread.joinable())
        {
            m_thread.join();
        }
    }

private:
    static constexpr double kFaded = 0.1;
    static constexpr auto kPatience = std::chrono::milliseconds(1500);

    struct Stream
    {
        uint32_t index = 0;
        uint32_t pid = 0;
        std::string name;
        std::string key; // Under which the sound server remembers the volume of this program.
        pa_channel_map map{};
        pa_cvolume volume{};
    };
    struct Faded
    {
        Stream stream; // With the volume it had.
        pa_cvolume low{};
    };
    struct Player
    {
        std::string name;
        uint32_t pid = 0;
    };

    template <typename F>
    void tell(F change)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            change();
        }
        m_wake.notify_one();
    }

    void run()
    {
        recover();
        std::unique_lock<std::mutex> lock(m_mutex);
        for (;;)
        {
            const auto due = [this] { return m_quit || m_look; };
            if (m_down && !m_speaking)
            {
                m_wake.wait_until(lock, m_silentSince + kPatience, due);
            }
            else
            {
                m_wake.wait(lock, [&] { return due() || (m_down && !m_speaking); });
            }
            const bool on = !m_quit && (m_down && !m_speaking && std::chrono::steady_clock::now() >= m_silentSince + kPatience);
            if (m_quit || on)
            {
                m_down = false;
                const bool quit = m_quit;
                lock.unlock();
                goOn();
                lock.lock();
                if (quit)
                {
                    break;
                }
            }
            else if (m_look)
            {
                m_look = false;
                m_down = true;
                lock.unlock();
                pausePlayers();
                fadeRest();
                lock.lock();
            }
        }
        lock.unlock();
        disconnect();
    }

    // --- Players ---

    sd_bus* bus()
    {
        if (m_bus != nullptr && sd_bus_is_open(m_bus) <= 0)
        {
            m_bus = sd_bus_close_unref(m_bus);
        }
        if (m_bus == nullptr && sd_bus_open_user(&m_bus) >= 0)
        {
            sd_bus_set_method_call_timeout(m_bus, 400000); // A player that hangs must not hold up the others.
        }
        return m_bus;
    }

    std::string playerState(const std::string& name)
    {
        char* text = nullptr;
        std::string state;
        if (sd_bus_get_property_string(m_bus, name.c_str(), kPath, kPlayer, "PlaybackStatus", nullptr, &text) >= 0)
        {
            state = text;
        }
        std::free(text);
        return state;
    }

    bool order(const std::string& name, const char* what)
    {
        return sd_bus_call_method(m_bus, name.c_str(), kPath, kPlayer, what, nullptr, nullptr, "") >= 0;
    }

    void pausePlayers()
    {
        char** names = nullptr;
        if (bus() == nullptr || sd_bus_list_names(m_bus, &names, nullptr) < 0)
        {
            return;
        }
        std::vector<Player> asked;
        for (char** at = names; at != nullptr && *at != nullptr; ++at)
        {
            const std::string name = *at;
            std::free(*at);
            int can = 0;
            if (name.rfind("org.mpris.MediaPlayer2.", 0) != 0 || playerState(name) != "Playing" ||
                sd_bus_get_property_trivial(m_bus, name.c_str(), kPath, kPlayer, "CanPause", nullptr, 'b', &can) < 0 || can == 0 || !order(name, "Pause"))
            {
                continue;
            }
            Player player{ name, 0 };
            sd_bus_creds* creds = nullptr;
            pid_t pid = 0;
            if (sd_bus_get_name_creds(m_bus, name.c_str(), SD_BUS_CREDS_PID, &creds) >= 0 && sd_bus_creds_get_pid(creds, &pid) >= 0)
            {
                player.pid = static_cast<uint32_t>(pid);
            }
            sd_bus_creds_unref(creds);
            asked.push_back(player);
        }
        std::free(names);
        // One that does not obey is faded instead.
        for (int round = 0; round < 6 && !asked.empty(); ++round)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            for (size_t i = asked.size(); i-- > 0;)
            {
                if (playerState(asked[i].name) != "Playing")
                {
                    m_paused.erase(std::remove_if(m_paused.begin(), m_paused.end(), [&](const Player& p) { return p.name == asked[i].name; }), m_paused.end());
                    m_paused.push_back(asked[i]);
                    asked.erase(asked.begin() + static_cast<std::ptrdiff_t>(i));
                }
            }
        }
    }

    // --- Streams of the sound server ---

    bool connect()
    {
        if (m_context != nullptr)
        {
            while (pa_mainloop_iterate(m_loop, 0, nullptr) > 0)
            {
            }
            if (pa_context_get_state(m_context) == PA_CONTEXT_READY)
            {
                return true;
            }
            disconnect();
        }
        m_loop = pa_mainloop_new();
        m_context = pa_context_new(pa_mainloop_get_api(m_loop), "h4ck voice volume");
        if (pa_context_connect(m_context, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0)
        {
            disconnect();
            return false;
        }
        for (;;)
        {
            const pa_context_state_t state = pa_context_get_state(m_context);
            if (state == PA_CONTEXT_READY)
            {
                return true;
            }
            if (!PA_CONTEXT_IS_GOOD(state) || pa_mainloop_iterate(m_loop, 1, nullptr) < 0)
            {
                disconnect();
                return false;
            }
        }
    }

    void disconnect()
    {
        if (m_context != nullptr)
        {
            pa_context_disconnect(m_context);
            pa_context_unref(m_context);
            m_context = nullptr;
        }
        if (m_loop != nullptr)
        {
            pa_mainloop_free(m_loop);
            m_loop = nullptr;
        }
        m_bus = sd_bus_close_unref(m_bus);
    }

    void finish(pa_operation* op)
    {
        if (op == nullptr)
        {
            return;
        }
        while (pa_operation_get_state(op) == PA_OPERATION_RUNNING && pa_mainloop_iterate(m_loop, 1, nullptr) >= 0)
        {
        }
        pa_operation_unref(op);
    }

    // What is heard now, without this voice, t4lk, and programs that keep an empty stream open: the renderer of h4ck.face
    // calls itself "Forge Audio".
    std::vector<Stream> streams()
    {
        struct Found
        {
            const std::string& only;
            std::vector<Stream> list;
        } found{ only, {} };
        finish(pa_context_get_sink_input_info_list(
            m_context,
            [](pa_context*, const pa_sink_input_info* info, int, void* user) {
                auto& [only, list] = *static_cast<Found*>(user);
                if (info == nullptr || info->corked || info->mute || !info->has_volume || !info->volume_writable)
                {
                    return;
                }
                const auto text = [info](const char* what) {
                    const char* value = pa_proplist_gets(info->proplist, what);
                    return std::string(value != nullptr ? value : "");
                };
                Stream stream;
                stream.name = text(PA_PROP_APPLICATION_NAME);
                for (const char* own : { "h4ck voice", "t4lk", "Forge Audio", "speech-dispatcher" })
                {
                    if (stream.name.rfind(own, 0) == 0)
                    {
                        return;
                    }
                }
                if (stream.name.rfind(only, 0) != 0)
                {
                    return;
                }
                stream.index = info->index;
                stream.pid = static_cast<uint32_t>(std::atoi(text(PA_PROP_APPLICATION_PROCESS_ID).c_str()));
                stream.key = text("module-stream-restore.id");
                stream.map = info->channel_map;
                stream.volume = info->volume;
                list.push_back(stream);
            },
            &found));
        return found.list;
    }

    static pa_cvolume scaled(const pa_cvolume& volume, double part)
    {
        pa_cvolume result;
        pa_sw_cvolume_multiply_scalar(&result, &volume, pa_sw_volume_from_linear(part));
        return result;
    }

    void set(uint32_t index, const pa_cvolume& volume)
    {
        finish(pa_context_set_sink_input_volume(m_context, index, &volume, nullptr, nullptr));
    }

    void fadeRest()
    {
        if (!connect())
        {
            return;
        }
        const std::vector<Stream> playing = streams();
        std::map<uint32_t, size_t> count;
        for (const Stream& stream : playing)
        {
            ++count[stream.pid];
        }
        std::vector<Faded> fresh;
        for (const Stream& stream : playing)
        {
            // A paused player keeps its stream open for some seconds. With more streams than paused players, one still plays.
            const auto paused = std::count_if(m_paused.begin(), m_paused.end(), [&](const Player& p) { return p.pid != 0 && p.pid == stream.pid; });
            if ((paused > 0 && count[stream.pid] <= static_cast<size_t>(paused)) || find(stream) != nullptr)
            {
                continue;
            }
            fresh.push_back({ stream, scaled(stream.volume, kFaded) });
        }
        if (fresh.empty())
        {
            return;
        }
        m_faded.insert(m_faded.end(), fresh.begin(), fresh.end());
        remember();
        for (int step = 1; step <= kSteps; ++step)
        {
            for (const Faded& one : fresh)
            {
                set(one.stream.index, step == kSteps ? one.low : scaled(one.stream.volume, std::pow(kFaded, static_cast<double>(step) / kSteps)));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }

    // The entry of a stream that is faded. A new stream of the same program begins with the low volume, too.
    const Faded* find(const Stream& stream) const
    {
        for (const Faded& one : m_faded)
        {
            if (one.stream.index == stream.index || (!stream.key.empty() && one.stream.key == stream.key && pa_cvolume_equal(&one.low, &stream.volume)))
            {
                return &one;
            }
        }
        return nullptr;
    }

    void goOn()
    {
        raise();
        if (!m_paused.empty() && bus() != nullptr)
        {
            for (const Player& player : m_paused)
            {
                if (playerState(player.name) == "Paused") // Not if the user stopped or closed it meanwhile.
                {
                    order(player.name, "Play");
                }
            }
        }
        m_paused.clear();
    }

    void raise()
    {
        if (m_faded.empty() || !connect())
        {
            return; // Without a sound server the file remains, and the next start does it.
        }
        std::vector<std::pair<Stream, const Faded*>> back;
        for (const Stream& stream : streams())
        {
            const Faded* one = find(stream);
            if (one != nullptr && pa_cvolume_equal(&one->low, &stream.volume)) // Otherwise the user has changed it.
            {
                back.emplace_back(stream, one);
            }
        }
        for (int step = 1; step <= kSteps; ++step)
        {
            for (const auto& [stream, one] : back)
            {
                set(stream.index, step == kSteps ? one->stream.volume : scaled(one->stream.volume, std::pow(kFaded, 1 - static_cast<double>(step) / kSteps)));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        // The sound server remembers the volume of a program that has stopped playing.
        for (const Faded& one : m_faded)
        {
            if (std::none_of(back.begin(), back.end(), [&](const auto& pair) { return pair.first.key == one.stream.key; }))
            {
                forgetLow(one);
            }
        }
        m_faded.clear();
        remember();
    }

    // PipeWire takes no correction of what it remembers, it only learns from streams. So a silent one that never starts
    // is opened in the name of the program for a moment. It begins with the remembered volume.
    void forgetLow(const Faded& one)
    {
        const char* property = nullptr;
        std::string value;
        for (const auto& [kind, name] : { std::pair<const char*, const char*>{ "sink-input-by-application-name:", PA_PROP_APPLICATION_NAME },
                                          { "sink-input-by-application-id:", PA_PROP_APPLICATION_ID }, { "sink-input-by-media-role:", PA_PROP_MEDIA_ROLE } })
        {
            if (one.stream.key.rfind(kind, 0) == 0)
            {
                property = name;
                value = one.stream.key.substr(std::strlen(kind));
            }
        }
        if (property == nullptr)
        {
            return;
        }
        pa_proplist* properties = pa_proplist_new();
        pa_proplist_sets(properties, property, value.c_str());
        pa_sample_spec spec{ PA_SAMPLE_FLOAT32NE, 48000, one.stream.map.channels };
        pa_stream* stream = pa_stream_new_with_proplist(m_context, "volume", &spec, &one.stream.map, properties);
        pa_proplist_free(properties);
        if (stream == nullptr)
        {
            return;
        }
        if (pa_stream_connect_playback(stream, nullptr, nullptr, PA_STREAM_START_CORKED, nullptr, nullptr) == 0)
        {
            while (pa_stream_get_state(stream) == PA_STREAM_CREATING && pa_mainloop_iterate(m_loop, 1, nullptr) >= 0)
            {
            }
        }
        if (pa_stream_get_state(stream) == PA_STREAM_READY)
        {
            const uint32_t index = pa_stream_get_index(stream);
            // The remembered volume arrives a moment after the stream.
            for (int round = 0; round < 6; ++round)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
                pa_cvolume now{};
                finish(pa_context_get_sink_input_info(
                    m_context, index,
                    [](pa_context*, const pa_sink_input_info* info, int, void* user) {
                        if (info != nullptr)
                        {
                            *static_cast<pa_cvolume*>(user) = info->volume;
                        }
                    },
                    &now));
                if (now.channels > 0 && std::abs(static_cast<double>(pa_cvolume_avg(&now)) - pa_cvolume_avg(&one.low)) < 0.01 * PA_VOLUME_NORM)
                {
                    set(index, one.stream.volume);
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    break;
                }
            }
        }
        pa_stream_disconnect(stream);
        pa_stream_unref(stream);
    }

    // --- If this program crashes while something is faded, the next start gives the volume back. ---

    static std::string file()
    {
        const char* data = std::getenv("XDG_DATA_HOME");
        const char* home = std::getenv("HOME");
        const std::string folder = data != nullptr && *data != '\0' ? data : std::string(home != nullptr ? home : "/tmp") + "/.local/share";
        mkdir((folder + "/h4ck").c_str(), 0700);
        return folder + "/h4ck/voice-faded";
    }

    void remember() const
    {
        const std::string path = file();
        if (m_faded.empty())
        {
            std::remove(path.c_str());
            return;
        }
        std::FILE* out = std::fopen(path.c_str(), "w");
        if (out == nullptr)
        {
            return;
        }
        for (const Faded& one : m_faded)
        {
            char map[PA_CHANNEL_MAP_SNPRINT_MAX];
            std::fprintf(out, "%u %s", pa_cvolume_avg(&one.stream.volume), pa_channel_map_snprint(map, sizeof map, &one.stream.map));
            std::fprintf(out, " %s\n", one.stream.key.c_str());
        }
        std::fclose(out);
    }

    void recover()
    {
        std::FILE* in = std::fopen(file().c_str(), "r");
        if (in == nullptr)
        {
            return;
        }
        char line[1024];
        while (std::fgets(line, sizeof line, in) != nullptr)
        {
            unsigned volume = 0;
            char map[256] = "";
            int at = 0;
            Faded one;
            if (std::sscanf(line, "%u %255s %n", &volume, map, &at) == 2 && at > 0 && pa_channel_map_parse(&one.stream.map, map) != nullptr)
            {
                one.stream.index = PA_INVALID_INDEX;
                one.stream.key = line + at;
                one.stream.key.erase(one.stream.key.find_last_not_of("\n") + 1);
                pa_cvolume_set(&one.stream.volume, one.stream.map.channels, volume);
                one.low = scaled(one.stream.volume, kFaded);
                m_faded.push_back(one);
            }
        }
        std::fclose(in);
        raise();
    }

    static constexpr const char* kPath = "/org/mpris/MediaPlayer2";
    static constexpr const char* kPlayer = "org.mpris.MediaPlayer2.Player";
    static constexpr int kSteps = 8;

    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_speaking = false;
    bool m_look = false;
    bool m_quit = false;
    bool m_down = false; // Only the thread uses this and what follows.
    std::chrono::steady_clock::time_point m_silentSince;
    std::vector<Player> m_paused;
    std::vector<Faded> m_faded;
    sd_bus* m_bus = nullptr;
    pa_mainloop* m_loop = nullptr;
    pa_context* m_context = nullptr;
};

} // namespace h4ck
