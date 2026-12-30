// Voice engine of h4ck: Kokoro on CUDA with two voices, Emma for English and Victoria for German. The Voice window starts it and ends it by closing its stdin.
// Text comes in over a local socket and is only ever spoken: it is not logged or saved. The last answer of each shell
// stays in memory until the window is closed, for "read the whole answer".
//   stdin   "stop" ends the sentence being spoken, "say <text>", "test"
//   stdout  "loading", "german" when Victoria is there, "ready <backend>", "voice <name>", "speaking <text>", "took <milliseconds>", "idle", "listening", "error <why>"

#include "german.h"
#include "kokoro.h"
#include "link.h"
#include "loudness.h"
#include "mood.h"
#include "others.h"
#include "spoken.h"
#include "whole.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <deque>
#include <fcntl.h>
#include <iostream>
#include <list>
#include <map>
#include <mutex>
#include <pulse/pulseaudio.h>
#include <set>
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
// t4lk is the exception. It ignores its microphone while this voice speaks, so the voice only waits for a pause.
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

    bool dictating() const
    {
        return m_dictating > 0;
    }

    // Counts how often t4lk opened its microphone.
    unsigned presses() const
    {
        return m_presses;
    }

    std::atomic<bool> waiting{ false }; // For a pause: pressing the talk button again must not drop the text.
    std::atomic<bool> switched{ false }; // The headset button is a switch: closing the microphone is a press too.

    // For h4ck.face, while its window is open: the sentence, which the face needs before it is heard, and when it is heard.
    // Both files are in memory ($XDG_RUNTIME_DIR), for this user only. The face deletes the sentence as soon as it has read it.
    static std::string runtimeFile(const char* name)
    {
        const char* runtime = std::getenv("XDG_RUNTIME_DIR");
        return runtime != nullptr && *runtime != '\0' ? std::string(runtime) + "/" + name : std::string();
    }

    static bool faceListens()
    {
        const std::string path = runtimeFile("h4ck-face.pid");
        std::FILE* file = path.empty() ? nullptr : std::fopen(path.c_str(), "r");
        int pid = 0;
        if (file != nullptr)
        {
            if (std::fscanf(file, "%d", &pid) != 1)
            {
                pid = 0;
            }
            std::fclose(file);
        }
        return pid > 0 && kill(pid, 0) == 0;
    }

    static double seconds()
    {
        return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    }

    // Written whole or not at all, so the face never reads half of it.
    static void hand(const char* name, const std::string& head, const float* samples = nullptr, size_t count = 0)
    {
        const std::string path = runtimeFile(name);
        const std::string next = path + ".tmp";
        const int fd = ::open(next.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
        std::FILE* file = fd < 0 ? nullptr : fdopen(fd, "wb");
        if (file == nullptr)
        {
            return;
        }
        std::fwrite(head.data(), 1, head.size(), file);
        std::fwrite(samples, sizeof(float), count, file);
        if (std::fclose(file) != 0 || std::rename(next.c_str(), path.c_str()) != 0)
        {
            std::remove(next.c_str());
        }
    }

    static void handClock(unsigned id, double start)
    {
        char line[64];
        std::snprintf(line, sizeof line, "%u %.4f\n", id, start);
        hand("h4ck-voice.clock", line);
    }

    static void clearFace()
    {
        for (const char* name : { "h4ck-voice.sound", "h4ck-voice.clock" })
        {
            std::remove(runtimeFile(name).c_str());
        }
    }

    // Plays until the end, or until stop is set. Returns false when the sound server refuses.
    bool play(const float* samples, size_t count, int rate, int mood, const std::atomic<bool>& stop)
    {
        // The face needs a moment before the first sound. Mostly the silence at the beginning of a sentence is enough.
        // The clock is corrected below, once the sound is heard.
        const auto loud = std::find_if(samples, samples + count, [](float sample) { return std::abs(sample) > 0.01f; });
        const double lead = std::max(0.0, 0.3 - static_cast<double>(loud - samples) / rate);
        const bool face = faceListens();
        double heard = 0;
        if (face)
        {
            ++m_sentence;
            heard = seconds() + lead + 0.06;
            handClock(m_sentence, heard);
            hand("h4ck-voice.sound", std::to_string(m_sentence) + " " + std::to_string(rate) + " " + std::to_string(mood) + "\n", samples, count);
            for (const double end = seconds() + lead; seconds() < end && !stop;)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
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
            ok = pa_stream_connect_playback(stream, nullptr, &attr,
                                            static_cast<pa_stream_flags_t>(PA_STREAM_ADJUST_LATENCY | PA_STREAM_AUTO_TIMING_UPDATE | PA_STREAM_INTERPOLATE_TIMING), nullptr, nullptr) == 0;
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
            // A Bluetooth headset is heard much later than a loudspeaker.
            pa_usec_t played = 0;
            if (face && state == PA_STREAM_READY && pa_stream_get_time(stream, &played) == 0 && played > 0)
            {
                const double start = seconds() - static_cast<double>(played) / 1e6;
                if (std::abs(start - heard) > 0.015)
                {
                    heard = start;
                    handClock(m_sentence, heard);
                }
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
        if (face)
        {
            clearFace();
        }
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
        drop(pa_context_get_source_output_info_list(
            m_context,
            [](pa_context*, const pa_source_output_info* info, int end, void* self) {
                auto* me = static_cast<Speaker*>(self);
                if (info != nullptr)
                {
                    // Level meters, such as the one in the sound settings, read only a few values per second.
                    if (info->sample_spec.rate < 8000 || info->corked)
                    {
                        return;
                    }
                    const char* program = pa_proplist_gets(info->proplist, PA_PROP_APPLICATION_NAME);
                    if (program != nullptr && std::strcmp(program, "t4lk") == 0)
                    {
                        me->m_found.insert(info->index);
                    }
                    else
                    {
                        ++me->m_counted;
                    }
                }
                else if (end != 0)
                {
                    const bool opened = !std::includes(me->m_known.begin(), me->m_known.end(), me->m_found.begin(), me->m_found.end());
                    const bool closed = me->m_found.size() < me->m_known.size();
                    me->m_presses += opened ? 1 : 0;
                    me->m_known.swap(me->m_found);
                    me->m_found.clear();
                    me->m_dictating = static_cast<int>(me->m_known.size());
                    me->m_recorders = me->m_counted;
                    me->m_counted = 0;
                    const bool pressed = opened || (closed && me->switched);
                    if ((me->m_recorders > 0 || (pressed && !me->waiting)) && me->onRecord != nullptr)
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
    unsigned m_sentence = 0;
    int m_counted = 0;
    std::atomic<int> m_recorders{ 0 }; // Without t4lk.
    std::set<uint32_t> m_known; // The recordings of t4lk.
    std::set<uint32_t> m_found;
    std::atomic<int> m_dictating{ 0 };
    std::atomic<unsigned> m_presses{ 0 };
};

std::mutex g_mutex;
std::condition_variable g_wake;

struct Line
{
    std::string text;
    bool german = false;
};
std::deque<Line> g_next; // One sentence, or the pieces of a whole answer. Newer text replaces all of it.
unsigned g_turn = 0; // Counts what replaced g_next.
std::list<std::pair<std::string, std::string>> g_answers; // Shell and its last answer, newest first.
std::map<std::string, char> g_wishes; // Shells whose next answer is read completely (1) or stays silent (2).
std::set<std::string> g_streamed; // Shells whose answer was already read while it was written.
std::string g_streamShell; // Whose answer is being read while it is written,
unsigned g_streamTurn = 0; // valid as long as this is g_turn,
int g_streamGerman = 0; // and the language of what came so far, as in germanScore.
std::map<std::string, int> g_prompts; // Shells and the language of their last prompt, for texts that do not tell theirs.
bool g_quit = false;
std::atomic<bool> g_stop{ false };
std::atomic<bool> g_german{ false }; // Victoria is loaded.
Speaker g_speaker;
h4ck::Others g_others;

// How long the user has been quiet in t4lk, in milliseconds. -1 when t4lk does not tell: an older one hears the voice.
int quietTime(bool& switched)
{
    const char* folder = std::getenv("XDG_RUNTIME_DIR");
    const std::string path = (folder != nullptr && *folder != '\0' ? std::string(folder) : "/run/user/" + std::to_string(getuid())) + "/t4lk.sock";
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof address.sun_path)
    {
        return -1;
    }
    std::strcpy(address.sun_path, path.c_str());
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    const timeval wait{ 1, 0 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof wait);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    const std::string ask = "{\"op\":\"status\"}\n";
    std::string reply;
    if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0 &&
        send(fd, ask.data(), ask.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(ask.size()))
    {
        char buffer[4096];
        for (ssize_t n; reply.size() < 65536 && reply.find('\n') == std::string::npos && (n = recv(fd, buffer, sizeof buffer, 0)) > 0;)
        {
            reply.append(buffer, static_cast<size_t>(n));
        }
    }
    close(fd);
    const std::string key = "\"quietMs\":";
    const size_t at = reply.find(key);
    switched = reply.find("\"switched\":true") != std::string::npos;
    return at == std::string::npos ? -1 : std::atoi(reply.c_str() + at + key.size());
}

// Waits while the user dictates. False when the text must not be spoken any more.
bool waitForPause()
{
    constexpr int kPause = 1500;
    bool told = false;
    bool ok = true;
    g_speaker.waiting = true;
    while (g_speaker.dictating() && !g_stop)
    {
        bool switched = false;
        const int quiet = quietTime(switched);
        // The microphone may have been closed meanwhile.
        if (quiet < 0 && g_speaker.dictating())
        {
            ok = false;
            break;
        }
        g_speaker.switched = switched;
        if (quiet >= kPause)
        {
            break;
        }
        if (!told)
        {
            told = true;
            report("listening");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }
    g_speaker.waiting = false;
    return ok && !g_stop && !g_speaker.recording();
}

void replace(std::deque<Line> pieces)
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

std::deque<Line> linesOf(const std::vector<std::string>& pieces, bool german)
{
    std::deque<Line> lines;
    for (const std::string& piece : pieces)
    {
        lines.push_back({ piece, german });
    }
    return lines;
}

// Needs g_mutex.
int promptLanguage(const std::string& shell)
{
    const auto found = g_prompts.find(shell);
    return found == g_prompts.end() ? 0 : found->second;
}

// The language of a text, or of the prompt when the text does not tell.
void say(const std::string& text, int otherwise = 0)
{
    const std::string line = h4ck::plain(text.substr(0, 2000));
    if (!line.empty())
    {
        const int german = h4ck::germanScore(line);
        replace({ { line, (german != 0 ? german : otherwise) > 0 } });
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
        if (g_streamed.erase(shell) != 0)
        {
            g_wishes.erase(shell);
            return true;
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
    int prompt = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (const auto& [from, text] : g_answers)
        {
            if (shell.empty() || from == shell)
            {
                answer = text;
                prompt = promptLanguage(from);
                break;
            }
        }
    }
    const auto pieces = h4ck::wholeAnswer(answer);
    if (!pieces.empty())
    {
        const int german = h4ck::germanScore(answer);
        replace(linesOf(pieces, (german != 0 ? german : prompt) > 0));
    }
    return !pieces.empty();
}

// The next sentences of an answer that is still being written.
void moreAnswer(const std::string& message)
{
    const size_t end = message.find('\n');
    if (end == std::string::npos || end + 1 >= message.size())
    {
        return;
    }
    const std::string shell = message.substr(0, end);
    const char sign = message[end + 1];
    const auto pieces = h4ck::wholeAnswer(message.substr(end + 2));
    std::unique_lock<std::mutex> lock(g_mutex);
    const bool mine = g_streamShell == shell && g_streamTurn == g_turn;
    // One answer keeps one voice, also in a sentence that does not tell its language.
    const int german = h4ck::germanScore(message.substr(end + 2)) + (sign == '1' ? 0 : g_streamGerman);
    const auto lines = linesOf(pieces, (german != 0 ? german : promptLanguage(shell)) > 0);
    if (sign == '1')
    {
        g_streamed.insert(shell);
        lock.unlock();
        replace(lines);
        lock.lock();
        g_streamShell = shell;
        g_streamTurn = g_turn;
        g_streamGerman = german;
    }
    else if (mine && sign == 'x')
    {
        lock.unlock();
        stopSpeaking();
    }
    else if (mine) // Otherwise it was stopped, or something newer is read.
    {
        g_streamGerman = german;
        g_next.insert(g_next.end(), lines.begin(), lines.end());
        lock.unlock();
        g_wake.notify_one();
    }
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
        if (text.compare(0, command, h4ck::kMoreAnswer) == 0)
        {
            moreAnswer(text.substr(command));
        }
        else if (text == h4ck::kStopVoice)
        {
            stopSpeaking();
        }
        else if (text.compare(0, command, h4ck::kNextAnswer) == 0)
        {
            const size_t end = text.find('\n', command);
            if (end != std::string::npos)
            {
                const std::string shell = text.substr(command, end - command);
                moreAnswer(shell + "\nx"); // A new prompt ends the reading of the answer before it.
                std::lock_guard<std::mutex> lock(g_mutex);
                g_streamed.erase(shell);
                g_wishes.erase(shell);
                const std::string signs = text.substr(end + 1);
                if (!signs.empty() && signs[0] != '0')
                {
                    g_wishes[shell] = signs[0];
                }
                g_prompts[shell] = signs.size() < 2 || signs[1] == 'u' ? 0 : signs[1] == 'd' ? 1 : -1;
            }
        }
        else if (text.compare(0, command, h4ck::kSpeakLine) == 0)
        {
            const size_t end = text.find('\n', command);
            if (end != std::string::npos)
            {
                int prompt = 0;
                {
                    std::lock_guard<std::mutex> lock(g_mutex);
                    prompt = promptLanguage(text.substr(command, end - command));
                }
                say(text.substr(end + 1), prompt);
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
        else if (line == "test")
        {
            std::deque<Line> lines = { { "Hello, I am Emma. I read the English answers to you.", false } };
            if (g_german)
            {
                lines.push_back({ "Hallo, ich bin Victoria. Ich lese dir die deutschen Antworten vor.", true });
            }
            replace(lines);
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

// Victoria speaks slower than Emma by nature. This makes them about equal; at 1.4 long numbers get unclear.
constexpr float kGermanPace = 1.25f;

// Victoria is a model of her own, not only a voice of Emma's. espeak-ng is left set to English, as Emma's model expects it.
kokoro_status speakGerman(kokoro_context* voice, const std::string& text, kokoro_audio& audio)
{
    if (espeak_SetVoiceByName("gmw/de") != EE_OK)
    {
        return KOKORO_STATUS_SYNTH_FAILED;
    }
    const std::string sounds = h4ck::germanSounds(text);
    espeak_SetVoiceByName("gmw/en");
    return kokoro_synthesize_phonemes_audio(voice, sounds.c_str(), &audio);
}

kokoro_context* load(const char* model, const char* pack, kokoro_context_params params)
{
    kokoro_context* voice = kokoro_init_from_file(model, params);
    if (voice == nullptr && params.backend == KOKORO_BACKEND_CUDA)
    {
        params.backend = KOKORO_BACKEND_CPU; // Such as when the GPU memory is full.
        voice = kokoro_init_from_file(model, params);
    }
    if (voice != nullptr && kokoro_load_voice_pack(voice, pack) != KOKORO_STATUS_OK)
    {
        kokoro_free(voice);
        voice = nullptr;
    }
    return voice;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: h4ck-voice model.gguf voice.gguf [german-model.gguf german-voice.gguf] [cpu]\n");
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
    params.backend = std::strcmp(argv[argc - 1], "cpu") == 0 ? KOKORO_BACKEND_CPU : KOKORO_BACKEND_CUDA;
    params.n_threads = 8;
    params.verbosity = 0;
    std::strcpy(params.espeak_lang, "gmw/en"); // British English. espeak-ng 1.52 has no voice named en-gb.
    kokoro_log_set(nullptr, nullptr); // It could print the text.
    kokoro_context* voice = load(argv[1], argv[2], params);
    const auto fail = [](const std::string& why) {
        report("error " + why);
        std::fflush(nullptr);
        _exit(1);
    };
    if (voice == nullptr)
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
    // Without her files, Emma reads German too, with an accent.
    kokoro_context* victoria = argc > 4 && access(argv[3], R_OK) == 0 ? load(argv[3], argv[4], params) : nullptr;
    if (victoria != nullptr)
    {
        kokoro_set_length_scale(victoria, 1 / kGermanPace);
    }
    for (const char* warm : { "Fertig.", "Die Stimme ist bereit und liest dir die Antworten deiner Assistenten vor." })
    {
        kokoro_audio audio{};
        if (victoria != nullptr && speakGerman(victoria, warm, audio) != KOKORO_STATUS_OK)
        {
            kokoro_free(victoria);
            victoria = nullptr;
        }
        kokoro_audio_free(&audio);
    }
    g_german = victoria != nullptr;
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
    if (const char* only = std::getenv("H4CK_VOICE_ONLY")) // For tests, so that the user's music goes on.
    {
        g_others.only = only;
    }
    g_others.begin();
    if (g_german)
    {
        report("german");
    }
    report(std::string("ready ") + (kokoro_get_backend(voice) == KOKORO_BACKEND_CUDA ? "GPU" : "CPU"));

    const auto dropRest = [](unsigned turn) {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (turn == g_turn)
        {
            ++g_turn; // What is still being written is not read either.
            g_next.clear();
        }
    };
    unsigned lastTurn = 0;
    unsigned lastPresses = 0;
    for (;;)
    {
        g_others.release();
        Line line;
        unsigned turn = 0;
        {
            std::unique_lock<std::mutex> lock(g_mutex);
            g_wake.wait(lock, [] { return g_quit || !g_next.empty(); });
            if (g_quit)
            {
                break;
            }
            line = std::move(g_next.front());
            g_next.pop_front();
            turn = g_turn;
            g_stop = false;
        }
        g_speaker.switched = false;
        // The talk button, pressed between two sentences, ends the reading too.
        const bool pressed = turn == lastTurn && g_speaker.presses() != lastPresses;
        const bool speak = !pressed && !g_speaker.recording() && waitForPause();
        const unsigned presses = g_speaker.presses();
        if (!speak)
        {
            report("listening"); // The user is talking. The rest is dropped, it is on the screen.
            dropRest(turn);
            continue;
        }
        g_others.quiet();
        lastTurn = turn;
        lastPresses = presses;
        const auto start = Clock::now();
        const std::string& text = line.text;
        kokoro_audio audio{};
        kokoro_status status = KOKORO_STATUS_OK;
        if (line.german && victoria != nullptr)
        {
            status = speakGerman(victoria, text, audio);
        }
        else
        {
            kokoro_set_language(voice, line.german ? "gmw/de" : "gmw/en");
            status = kokoro_synthesize_audio(voice, text.c_str(), &audio);
        }
        if (status != KOKORO_STATUS_OK)
        {
            report(std::string("error ") + kokoro_last_error());
            continue;
        }
        kokoro_phoneme_cache_clear(voice);
        if (g_speaker.presses() != presses)
        {
            g_stop = true; // The talk button was pressed just now.
        }
        if (g_stop)
        {
            dropRest(turn);
            kokoro_audio_free(&audio);
            report("idle");
            continue;
        }
        const std::vector<float> sound = h4ck::equallyLoud(audio.samples, static_cast<size_t>(audio.n_samples), audio.sample_rate);
        report(line.german && victoria != nullptr ? "voice Victoria" : "voice Emma");
        report("speaking " + text);
        report("took " + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count()));
        if (!g_speaker.play(sound.data(), sound.size(), audio.sample_rate, h4ck::moodOf(text), g_stop))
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
    g_others.end();
    sockaddr_un address;
    if (h4ck::voiceAddress(address))
    {
        unlink(address.sun_path);
    }
    kokoro_free(victoria);
    kokoro_free(voice);
    std::fflush(nullptr);
    // ggml frees GPU memory in an exit handler that runs after CUDA has ended.
    _exit(0);
}
