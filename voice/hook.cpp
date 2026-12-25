// Called by the hooks of the AI CLIs. It does nothing outside h4ck shells or while the Voice window is closed.
//   h4ck-voice-hook prompt   before an answer: tells the model to end with one spoken sentence. "Read the whole answer"
//                            does not go to the model: the voice reads the last answer of this shell. "Read aloud"
//                            at the beginning of a prompt has the answer to the rest read completely
//   h4ck-voice-hook stop     after an answer: that sentence is spoken, the answer is kept in memory for reading it

#include "json.h"
#include "link.h"
#include "spoken.h"
#include "whole.h"

#include <cstdio>

namespace
{

constexpr const char* kRule =
    "The h4ck Voice window is open. End your final answer with an empty line and then one extra last line that starts with \xE2\x99\xAA and holds a "
    "summary of at most one short sentence. A text-to-speech voice reads only this line to the user. Write it in English, also "
    "when the answer is in another language, in plain spoken words without Markdown, code, paths, links or symbols. If you need "
    "a decision from the user, make it that question.";

constexpr const char* kAloud =
    "The h4ck Voice window is open. The user's words \"read aloud\" at the beginning are not part of the task: a text-to-speech voice reads your "
    "complete final answer to the user, you need no tool for it. Answer the rest of the prompt in plain spoken sentences that are good to "
    "listen to, without tables, symbols or a closing line that starts with \xE2\x99\xAA.";

} // namespace

int main(int argc, char** argv)
{
    const std::string mode = argc > 1 ? argv[1] : "";
    std::string input;
    char buffer[65536];
    for (size_t n; (n = std::fread(buffer, 1, sizeof buffer, stdin)) > 0 && input.size() < (8u << 20);)
    {
        input.append(buffer, n);
    }
    const char* shell = std::getenv("H4CK_SESSION");
    std::string reply;
    if (shell == nullptr || !h4ck::tellVoice("", &reply))
    {
        return 0;
    }
    // An engine started before an update would speak the messages it does not know.
    const bool reads = reply == h4ck::kEngine;
    h4ck::Json json;
    h4ck::Parser parser{ input };
    const bool readable = parser.value(json);
    if (mode == "prompt")
    {
        const h4ck::Json* prompt = json.find("prompt");
        if (reads && readable && prompt != nullptr && prompt->type == 's' && h4ck::asksToRead(prompt->text))
        {
            h4ck::tellVoice(h4ck::kReadAnswer + std::string(shell), &reply);
            std::printf("{\"decision\":\"block\",\"reason\":\"%s\"}\n",
                        reply == "yes" ? "Reading the last answer aloud." :
                                         "No answer to read yet. The Voice window must be open while an answer arrives.");
            return 0;
        }
        bool aloud = false;
        if (reads && readable && prompt != nullptr && prompt->type == 's')
        {
            aloud = h4ck::wantsAloud(prompt->text);
            // Also sent for other prompts: an interrupted answer leaves the wish behind.
            h4ck::tellVoice(h4ck::kNextAnswer + std::string(shell) + (aloud ? "\n1" : "\n0"));
        }
        std::printf("%s\n", aloud ? kAloud : kRule);
        return 0;
    }
    if (mode != "stop" || !readable)
    {
        return 0;
    }
    const h4ck::Json* answer = json.find("last_assistant_message");
    const std::string text = answer != nullptr && answer->type == 's' ? h4ck::spokenLine(answer->text) : std::string();
    // Grok sends the summary as a second answer. It must not replace the first.
    if (reads && answer != nullptr && answer->type == 's' && !h4ck::wholeAnswer(answer->text).empty())
    {
        h4ck::tellVoice(h4ck::kKeepAnswer + std::string(shell) + "\n" + answer->text.substr(0, 200000), &reply);
        if (reply == "read")
        {
            return 0;
        }
    }
    if (!text.empty())
    {
        h4ck::tellVoice(text);
        return 0;
    }
    // Grok throws away what a hook says before the answer, so it is asked afterwards, once. Its input is told by "hookEventName".
    const h4ck::Json* again = json.find("stop_hook_active");
    if (json.find("hookEventName") != nullptr && answer != nullptr && (again == nullptr || again->text != "true"))
    {
        std::printf("{\"decision\":\"block\",\"reason\":\"%s Your last answer had no such line: reply now with only that line.\"}\n", h4ck::jsonEscape(kRule).c_str());
    }
    return 0;
}
