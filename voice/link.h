#pragma once

// Local socket of the voice engine. It exists only while the Voice window is open, so an answer on it means "voice on".

#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

namespace h4ck
{

inline bool voiceAddress(sockaddr_un& address)
{
    const char* folder = std::getenv("XDG_RUNTIME_DIR");
    const std::string path =
        (folder != nullptr && *folder != '\0' ? std::string(folder) : "/run/user/" + std::to_string(getuid())) + "/h4ck-voice.sock";
    address = {};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof address.sun_path)
    {
        return false;
    }
    std::strcpy(address.sun_path, path.c_str());
    return true;
}

// What the engine replies to an empty text. Raise the number with every new message: an older engine would speak it.
constexpr const char* kEngine = "yes5";

// Sent in place of a text. All but the first have the same length.
constexpr const char* kStopVoice = "\x01stop";
constexpr const char* kKeepAnswer = "\x01keep\n"; // Then the shell, a line break and the whole answer. Replies "done" when the summary must not be spoken.
constexpr const char* kNextAnswer = "\x01next\n"; // Then the shell, a line break and what happens with its next answer: 0 summary, 1 read completely, 2 silent. A second sign tells the language of the prompt: d, e, or u when unknown.
constexpr const char* kReadAnswer = "\x01read\n"; // Then the shell, or nothing for the newest answer. Replies "yes" when there is one.

constexpr const char* kMoreAnswer = "\x01more\n"; // Then the shell, a line break, a sign and text of an answer still being written: 1 begins, 0 goes on, x ends it.

constexpr const char* kSpeakLine = "\x01line\n"; // Then the shell, a line break and the summary of its answer.

// Sends one text, or only asks when it is empty. False when the Voice window is closed. With reply it waits for one.
inline bool tellVoice(const std::string& text, std::string* reply = nullptr)
{
    sockaddr_un address;
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    const timeval wait{ 1, 0 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof wait);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    const bool ok = voiceAddress(address) && connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0 &&
                    send(fd, text.data(), text.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(text.size());
    if (ok && reply != nullptr)
    {
        char buffer[16];
        shutdown(fd, SHUT_WR);
        const ssize_t n = recv(fd, buffer, sizeof buffer, 0);
        reply->assign(buffer, n > 0 ? static_cast<size_t>(n) : 0);
    }
    close(fd);
    return ok;
}

} // namespace h4ck
