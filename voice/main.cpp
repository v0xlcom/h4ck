// Voice engine of h4ck: Kokoro with one voice on CUDA. The Voice window starts it and ends it by closing its stdin.
// Text comes in over a local socket and is only ever spoken: it is not logged or saved. The last answer of each shell
// stays in memory until the window is closed, for "read the whole answer".
//   stdin   "stop" ends the sentence being spoken, "say <text>"
//   stdout  "loading", "ready <backend>", "speaking <text>", "took <milliseconds>", "idle", "listening", "error <why>"

#include "kokoro.h"
#include "link.h"
#include "spoken.h"
#include "whole.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iostream>
#include <list>
#include <map>
#include <mutex>
#include <pulse/pulseaudio.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <thread>

namespace
{

using Clock = std::chrono::steady_clock;

std::mutex g_out;

void report(const std::string& line)
{
    std::lock_guard<std::mutex> lock(g_out);
    std::printf("%s\n", line.c_str());
    std::fflush(stdout);
}

// Playback, and whether a program records: then the user is talking, and the voice must not reach the microphone.
class Speaker
{
public:
    bool open()
    {
        m_loop = pa_threaded_mainloop_new();
        m_context = pa_context_new(pa_threaded_mainloop_get_api(m_loop), "h4ck voice");
        pa_context_set_state_callback(
            m_context,
            [](pa_context* c, void* self) {
                auto* me = static_cast<Speaker*>(self);
                if (pa_context_get_state(c) == PA_CONTEXT_READY)
                {
                    pa_context_set_subscribe_callback(
                        c, [](pa_context*, pa_subscription_event_type_t, uint32_t, void* s) { static_cast<Speaker*>(s)->countRecorders(); }, me);
                    drop(pa_context_subscribe(c, PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT, nullptr, nullptr));
                    me->countRecorders();
                }
                pa_threaded_mainloop_signal(me->m_loop, 0);
            },
            this);
        if (pa_context_connect(m_context, nullptr, PA_CONTEXT_NOFLAGS, nullptr) < 0 || pa_threaded_mainloop_start(m_loop) < 0)
        {
            return false;
        }
        pa_threaded_mainloop_lock(m_loop);
        pa_context_state_t state;
        while ((state = pa_context_get_state(m_context)) != PA_CONTEXT_READY && PA_CONTEXT_IS_GOOD(state))
        {
            pa_threaded_mainloop_wait(m_loop);
        }
        pa_threaded_mainloop_unlock(m_loop);
        return state == PA_CONTEXT_READY;
    }

    bool recording() const
    {
        return m_recorders > 0;
    }

    // Plays until the end, or until stop is set. Returns false when the sound server refuses.
    bool play(const float* samples, size_t count, int rate, const std::atomic<bool>& stop)
    {
        const pa_sample_spec spec{ PA_SAMPLE_FLOAT32NE, static_cast<uint32_t>(rate), 1 };
        pa_buffer_attr attr;
        std::memset(&attr, 0xFF, sizeof attr);
        attr.tlength = static_cast<uint32_t>(pa_usec_to_bytes(60000, &spec));
        pa_threaded_mainloop_lock(m_loop);
        pa_stream* stream = pa_stream_new(m_context, "answer", &spec, nullptr);
        bool ok = stream != nullptr;
        if (ok)
        {
            const auto wake = [](pa_stream*, void* loop) { pa_threaded_mainloop_signal(static_cast<pa_threaded_mainloop*>(loop), 0); };
            pa_stream_set_state_callback(stream, wake, m_loop);
            pa_stream_set_write_callback(
                stream, [](pa_stream*, size_t, void* loop) { pa_threaded_mainloop_signal(static_cast<pa_threaded_mainloop*>(loop), 0); }, m_loop);
            ok = pa_stream_connect_playback(stream, nullptr, &attr, PA_STREAM_ADJUST_LATENCY, nullptr, nullptr) == 0;
        }
        size_t at = 0;
        while (ok && !stop && at < count)
        {
            const pa_stream_state_t state = pa_stream_get_state(stream);
            if (!PA_STREAM_IS_GOOD(state))
            {
                ok = false;
                break;
            }
            const size_t room = state == PA_STREAM_READY ? pa_stream_writable_size(stream) / sizeof(float) : 0;
            if (room == 0)
            {
                pa_threaded_mainloop_wait(m_loop);
                continue;
            }
            const size_t n = std::min(room, count - at);
            pa_stream_write(stream, samples + at, n * sizeof(float), nullptr, 0, PA_SEEK_RELATIVE);
            at += n;
        }
        if (ok && !stop)
        {
            struct Done
            {
                pa_threaded_mainloop* loop;
                bool is;
            } done{ m_loop, false };
            pa_operation* op = pa_stream_drain(
                stream,
                [](pa_stream*, int, void* user) {
                    static_cast<Done*>(user)->is = true;
                    pa_threaded_mainloop_signal(static_cast<Done*>(user)->loop, 0);
                },
                &done);
            while (!done.is && !stop && PA_STREAM_IS_GOOD(pa_stream_get_state(stream)))
            {
                pa_threaded_mainloop_wait(m_loop);
            }
            if (op != nullptr)
            {
                pa_operation_cancel(op);
                pa_operation_unref(op);
            }
        }
        if (stream != nullptr)
        {
            pa_stream_set_state_callback(stream, nullptr, nullptr);
            pa_stream_set_write_callback(stream, nullptr, nullptr);
            if (stop && ok)
            {
                drop(pa_stream_flush(stream, nullptr, nullptr));
            }
            pa_stream_disconnect(stream);
            pa_stream_unref(stream);
        }
        pa_threaded_mainloop_unlock(m_loop);
        return ok;
    }

    // Wakes play() after its stop flag was set.
    void wake()
    {
        if (m_loop != nullptr)
        {
            pa_threaded_mainloop_lock(m_loop);
            pa_threaded_mainloop_signal(m_loop, 0);
            pa_threaded_mainloop_unlock(m_loop);
        }
    }

    std::atomic<bool>* onRecord = nullptr;

private:
    static void drop(pa_operation* op)
    {
        if (op != nullptr)
        {
            pa_operation_unref(op);
        }
    }

    void countRecorders()
    {
        m_counted = 0;
        drop(pa_context_get_source_output_info_list(
            m_context,
            [](pa_context*, const pa_source_output_info* info, int end, void* self) {
                auto* me = static_cast<Speaker*>(self);
                if (info != nullptr)
                {
                    // Level meters, such as the one in the sound settings, read only a few values per second.
                    me->m_counted += info->sample_spec.rate >= 8000 && !info->corked ? 1 : 0;
                }
                else if (end != 0)
                {
                    me->m_recorders = me->m_counted;
                    if (me->m_counted > 0 && me->onRecord != nullptr)
                    {
                        *me->onRecord = true;
                        pa_threaded_mainloop_signal(me->m_loop, 0);
                    }
                }
            },
            this));
    }

    pa_threaded_mainloop* m_loop = nullptr;
    pa_context* m_context = nullptr;
    int m_counted = 0;
    std::atomic<int> m_recorders{ 0 };
};

std::mutex g_mutex;
std::condition_variable g_wake;
std::deque<std::string> g_next; // One sentence, or the pieces of a whole answer. Newer text replaces all of it.
unsigned g_turn = 0; // Counts what replaced g_next.
std::list<std::pair<std::string, std::string>> g_answers; // Shell and its last answer, newest first.
std::map<std::string, char> g_wishes; // Shells whose next answer is read completely (1) or stays silent (2).
bool g_quit = false;
std::atomic<bool> g_stop{ false };
Speaker g_speaker;

void replace(std::deque<std::string> pieces)
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_next = std::move(pieces);
        ++g_turn;
        g_stop = true;
    }
    g_speaker.wake();
    g_wake.notify_one();
}

void say(const std::string& text)
{
    const std::string line = h4ck::plain(text.substr(0, 2000));
    if (!line.empty())
    {
        replace({ line });
    }
}

void stopSpeaking()
{
    replace({});
}

bool readAnswer(const std::string& shell);

// True when the summary must not be spoken: the answer is read completely, or was asked for as text only.
bool keepAnswer(const std::string& message)
{
    const size_t end = message.find('\n');
    if (end == std::string::npos)
    {
        return false;
    }
    const std::string shell = message.substr(0, end);
    char wish = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_answers.remove_if([&](const auto& entry) { return entry.first == shell; });
        g_answers.emplace_front(shell, message.substr(end + 1));
        if (g_answers.size() > 32)
        {
            g_answers.pop_back();
        }
        const auto found = g_wishes.find(shell);
        if (found != g_wishes.end())
        {
            wish = found->second;
            g_wishes.erase(found);
        }
    }
    return wish == '2' || (wish == '1' && readAnswer(shell));
}

bool readAnswer(const std::string& shell)
{
    std::string answer;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (const auto& [from, text] : g_answers)
        {
            if (shell.empty() || from == shell)
            {
                answer = text;
                break;
            }
        }
    }
    const auto pieces = h4ck::wholeAnswer(answer);
    if (!pieces.empty())
    {
        replace({ pieces.begin(), pieces.end() });
    }
    return !pieces.empty();
}

int listenSocket()
{
    sockaddr_un address;
    // Another h4ck may already have its voice on.
    if (!h4ck::voiceAddress(address) || h4ck::tellVoice(""))
    {
        return -1;
    }
    unlink(address.sun_path);
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    umask(0177);
    return bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0 && listen(fd, 8) == 0 ? fd : -1;
}

void serve(int listener)
{
    for (;;)
    {
        const int fd = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0)
        {
            continue;
        }
        ucred peer{};
        socklen_t size = sizeof peer;
        const timeval wait{ 0, 300000 };
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
        std::string text;
        if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 && peer.uid == getuid())
        {
            char buffer[16384];
            for (ssize_t n; text.size() < (1u << 18) && (n = recv(fd, buffer, sizeof buffer, 0)) > 0;)
            {
                text.append(buffer, static_cast<size_t>(n));
            }
        }
        if (text.empty())
        {
            send(fd, h4ck::kEngine, std::strlen(h4ck::kEngine), MSG_NOSIGNAL);
        }
        const size_t command = std::strlen(h4ck::kReadAnswer);
        if (text.compare(0, command, h4ck::kReadAnswer) == 0)
        {
            const char* reply = readAnswer(text.substr(command)) ? "yes" : "no";
            send(fd, reply, std::strlen(reply), MSG_NOSIGNAL);
        }
        else if (text.compare(0, command, h4ck::kKeepAnswer) == 0 && keepAnswer(text.substr(command)))
        {
            send(fd, "done", 4, MSG_NOSIGNAL);
        }
        close(fd);
        if (text == h4ck::kStopVoice)
        {
            stopSpeaking();
        }
        else if (text.compare(0, command, h4ck::kNextAnswer) == 0)
        {
            const size_t end = text.find('\n', command);
            if (end != std::string::npos)
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                const std::string shell = text.substr(command, end - command);
                g_wishes.erase(shell);
                if (text.substr(end + 1) != "0")
                {
                    g_wishes[shell] = text[end + 1];
                }
            }
        }
        else if (text.compare(0, command, h4ck::kKeepAnswer) == 0 || text.compare(0, command, h4ck::kReadAnswer) == 0)
        {
            // Done above.
        }
        else
        {
            say(text);
        }
    }
}

void readCommands()
{
    std::string line;
    while (std::getline(std::cin, line))
    {
        if (line == "stop")
        {
            stopSpeaking();
        }
        else if (line.rfind("say ", 0) == 0)
        {
            say(line.substr(4));
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_quit = true;
        g_stop = true;
    }
    g_speaker.wake();
    g_wake.notify_one();
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: h4ck-voice model.gguf voice.gguf [cpu]\n");
        return 2;
    }
    close_range(3, ~0U, 0); // Files of Kit that were left open for child programs.
    // A crash dump could hold the text. With 1 the kernel writes none and starts no crash handler either.
    const rlimit none{ 1, 1 };
    setrlimit(RLIMIT_CORE, &none);
    setenv("GGML_NO_BACKTRACE", "1", 1);
    signal(SIGPIPE, SIG_IGN);
    report("loading");
    std::thread(readCommands).detach();

    kokoro_context_params params = kokoro_context_default_params();
    params.backend = argc > 3 && std::strcmp(argv[3], "cpu") == 0 ? KOKORO_BACKEND_CPU : KOKORO_BACKEND_CUDA;
    params.n_threads = 8;
    params.verbosity = 0;
    std::strcpy(params.espeak_lang, "gmw/en"); // British English. espeak-ng 1.52 has no voice named en-gb.
    kokoro_log_set(nullptr, nullptr); // It could print the text.
    kokoro_context* voice = kokoro_init_from_file(argv[1], params);
    if (voice == nullptr && params.backend == KOKORO_BACKEND_CUDA)
    {
        params.backend = KOKORO_BACKEND_CPU; // Such as when the GPU memory is full.
        voice = kokoro_init_from_file(argv[1], params);
    }
    const auto fail = [](const std::string& why) {
        report("error " + why);
        std::fflush(nullptr);
        _exit(1);
    };
    if (voice == nullptr || kokoro_load_voice_pack(voice, argv[2]) != KOKORO_STATUS_OK)
    {
        fail(kokoro_last_error());
    }
    // The first sentences are slow: the graph and the CUDA kernels get ready.
    for (const char* warm : { "Ready.", "The voice is ready to read the answers of your assistants to you." })
    {
        kokoro_audio audio{};
        if (kokoro_synthesize_audio(voice, warm, &audio) != KOKORO_STATUS_OK)
        {
            fail(kokoro_last_error());
        }
        kokoro_audio_free(&audio);
    }
    if (!g_speaker.open())
    {
        fail("no sound server");
    }
    g_speaker.onRecord = &g_stop;
    const int listener = listenSocket();
    if (listener < 0)
    {
        fail("another h4ck already speaks");
    }
    std::thread(serve, listener).detach();
    report(std::string("ready ") + (kokoro_get_backend(voice) == KOKORO_BACKEND_CUDA ? "GPU" : "CPU"));

    const auto dropRest = [](unsigned turn) {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (turn == g_turn)
        {
            g_next.clear();
        }
    };
    for (;;)
    {
        std::string text;
        unsigned turn = 0;
        {
            std::unique_lock<std::mutex> lock(g_mutex);
            g_wake.wait(lock, [] { return g_quit || !g_next.empty(); });
            if (g_quit)
            {
                break;
            }
            text.swap(g_next.front());
            g_next.pop_front();
            turn = g_turn;
            g_stop = false;
        }
        const auto start = Clock::now();
        if (g_speaker.recording())
        {
            report("listening"); // The user is talking. The rest is dropped, it is on the screen.
            dropRest(turn);
            continue;
        }
        kokoro_set_language(voice, h4ck::isGerman(text) ? "gmw/de" : "gmw/en");
        kokoro_audio audio{};
        if (kokoro_synthesize_audio(voice, text.c_str(), &audio) != KOKORO_STATUS_OK)
        {
            report(std::string("error ") + kokoro_last_error());
            continue;
        }
        kokoro_phoneme_cache_clear(voice);
        report("speaking " + text);
        report("took " + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count()));
        if (!g_speaker.play(audio.samples, static_cast<size_t>(audio.n_samples), audio.sample_rate, g_stop))
        {
            report("error the sound server refused");
        }
        else
        {
            report("idle");
        }
        if (g_stop)
        {
            dropRest(turn); // A program began to record.
        }
        kokoro_audio_free(&audio);
    }
    sockaddr_un address;
    if (h4ck::voiceAddress(address))
    {
        unlink(address.sun_path);
    }
    kokoro_free(voice);
    std::fflush(nullptr);
    // ggml frees GPU memory in an exit handler that runs after CUDA has ended.
    _exit(0);
}
