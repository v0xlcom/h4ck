// Called by the hooks of the AI CLIs. It does nothing outside h4ck shells. While the Voice window is
// closed it only passes on that a prompt is chat only.
//   h4ck-voice-hook prompt   before an answer: tells the model to end with one spoken sentence. "Read the whole answer"
//                            does not go to the model: the voice reads the last answer of this shell. "Read",
//                            "Say", "Speak" or "Tell me" at the beginning has the answer read completely, "Write" keeps it silent
//   h4ck-voice-hook more     while an answer is written: the next finished sentences of it, only OpenCode can do that
//   h4ck-voice-hook tool     before a tool runs: refuses it when the prompt was chat only and the tool could change something
//   h4ck-voice-hook stop     after an answer: that sentence is spoken, the answer is kept in memory for reading it

#include "chatonly.h"
#include "json.h"
#include "link.h"
#include "spoken.h"
#include "whole.h"

#include <cstdio>

namespace
{

// The summary follows the language of the prompt.
constexpr const char* kRuleStart =
    "The h4ck Voice window is open. End your final answer with an empty line and then one extra last line that starts with \xE2\x99\xAA and holds a "
    "summary of at most one short sentence. A text-to-speech voice reads only this line to the user. ";
constexpr const char* kInGerman = "Write it in German, because the user's prompt is in German, ";
constexpr const char* kInEnglish = "Write it in English, because the user's prompt is in English, ";
constexpr const char* kInEither = "Write it in German when the user writes German, otherwise in English, ";
constexpr const char* kRuleEnd =
    "in plain spoken words without Markdown, code, paths, links or symbols. If you need "
    "a decision from the user, make it that question.";

std::string rule(int german)
{
    return std::string(kRuleStart) + (german > 0 ? kInGerman : german < 0 ? kInEnglish : kInEither) + kRuleEnd;
}

constexpr const char* kAloud =
    "The h4ck Voice window is open. The user's word \"read\", \"say\", \"speak\" or \"tell\" at the beginning asks for the voice: a text-to-speech voice reads your "
    "complete final answer to the user, you need no tool for it. Answer the rest of the prompt in plain spoken sentences that are good to "
    "listen to, without tables, symbols or a closing line that starts with \xE2\x99\xAA.";

constexpr const char* kSilent =
    "The h4ck Voice window is open, but the user wants this answer as text only. Nothing of it is spoken: do not add a closing line that starts with "
    "\xE2\x99\xAA, and use no voice tool.";

// Also while the Voice window is closed: the same word must not suddenly allow changes.
constexpr const char* kChatOnly =
    "The user began this prompt with a word that means chat only (read, say, write or their German forms). For this prompt, answer in the chat: do not "
    "create, change, move or delete files or code, and run no command or tool that changes anything, even when the prompt sounds like it. "
    "Looking things up is fine. Give text or code that was asked for in the chat. If the task needs a change, say so in a few words instead of making it. A lock refuses tools that could change something until the user's next prompt.";

constexpr const char* kRefused =
    "Chat only: the user began this prompt with read, say or write (or lies, sag, schreib), so nothing may be changed until their next prompt. Do not try another way. "
    "Answer in the chat and give text or code there. Reading files, searching, and simple commands such as cat, ls, grep and git log work, without variables or output into files. "
    "If a change is needed, tell the user to ask for it with a prompt that begins with another word, such as create or change.";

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
    if (shell == nullptr)
    {
        return 0;
    }
    h4ck::Json json;
    h4ck::Parser parser{ input };
    const bool readable = parser.value(json);
    // Grok writes the names in one word.
    const auto text = [&json](const char* name, const char* other) {
        const h4ck::Json* value = json.find(name);
        value = value != nullptr ? value : json.find(other);
        return value != nullptr && value->type == 's' ? value->text : std::string();
    };
    const std::string session = text("session_id", "sessionId");
    if (mode == "tool")
    {
        if (readable ? !h4ck::chatonly::locked(shell, session) : !h4ck::chatonly::lockedShell(shell))
        {
            return 0;
        }
        const h4ck::Json* arguments = json.find("tool_input");
        arguments = arguments != nullptr ? arguments : json.find("toolInput");
        const h4ck::Json* command = arguments != nullptr ? arguments->find("command") : nullptr;
        if (!readable || !h4ck::chatonly::allowed(text("tool_name", "toolName"), command != nullptr && command->type == 's' ? command->text : ""))
        {
            std::printf("{\"hookSpecificOutput\":{\"hookEventName\":\"PreToolUse\",\"permissionDecision\":\"deny\",\"permissionDecisionReason\":\"%s\"}}\n", h4ck::jsonEscape(kRefused).c_str());
        }
        return 0;
    }
    const bool open = h4ck::tellVoice("", &reply);
    // An engine started before an update would speak the messages it does not know.
    const bool reads = reply == h4ck::kEngine;
    if (mode == "prompt")
    {
        const h4ck::Json* prompt = json.find("prompt");
        const h4ck::Beginning beginning =
            readable && prompt != nullptr && prompt->type == 's' ? h4ck::beginningOf(prompt->text) : h4ck::Beginning();
        if (prompt != nullptr) // OpenCode also asks without a prompt.
        {
            h4ck::chatonly::lock(shell, session, beginning.chatOnly);
        }
        if (!open)
        {
            std::printf("%s", beginning.chatOnly ? kChatOnly : "");
            return 0;
        }
        if (reads && readable && prompt != nullptr && prompt->type == 's' && h4ck::asksToRead(prompt->text))
        {
            h4ck::tellVoice(h4ck::kReadAnswer + std::string(shell), &reply);
            std::printf("{\"decision\":\"block\",\"reason\":\"%s\"}\n",
                        reply == "yes" ? "Reading the last answer aloud." :
                                         "No answer to read yet. The Voice window must be open while an answer arrives.");
            return 0;
        }
        const h4ck::Wish wish = beginning.wish;
        const int german = readable && prompt != nullptr && prompt->type == 's' ? h4ck::germanScore(prompt->text.substr(0, 4000)) : 0;
        if (reads && readable && prompt != nullptr && prompt->type == 's')
        {
            // Also sent for other prompts: an interrupted answer leaves the wish behind.
            h4ck::tellVoice(h4ck::kNextAnswer + std::string(shell) + (wish == h4ck::Wish::Aloud ? "\n1" : wish == h4ck::Wish::Silent ? "\n2" : "\n0") +
                            (german > 0 ? "d" : german < 0 ? "e" : "u"));
        }
        std::printf("%s\n%s\n", wish == h4ck::Wish::Aloud ? kAloud : wish == h4ck::Wish::Silent ? kSilent : rule(german).c_str(), beginning.chatOnly ? kChatOnly : "");
        return 0;
    }
    if (mode == "more")
    {
        const h4ck::Json* part = json.find("part");
        const h4ck::Json* more = json.find("text");
        if (reads && readable && part != nullptr && part->type == 's' && more != nullptr && more->type == 's')
        {
            h4ck::tellVoice(h4ck::kMoreAnswer + std::string(shell) + "\n" + part->text.substr(0, 1) + more->text.substr(0, 200000));
        }
        return 0;
    }
    if (mode != "stop" || !readable || !open)
    {
        return 0;
    }
    const h4ck::Json* answer = json.find("last_assistant_message");
    const std::string line = answer != nullptr && answer->type == 's' ? h4ck::spokenLine(answer->text) : std::string();
    // Grok sends the summary as a second answer. It must not replace the first.
    if (reads && answer != nullptr && answer->type == 's' && !h4ck::wholeAnswer(answer->text).empty())
    {
        h4ck::tellVoice(h4ck::kKeepAnswer + std::string(shell) + "\n" + answer->text.substr(0, 200000), &reply);
        if (reply == "done")
        {
            return 0;
        }
    }
    if (!line.empty())
    {
        h4ck::tellVoice(reads ? h4ck::kSpeakLine + std::string(shell) + "\n" + line : line);
        return 0;
    }
    // Grok throws away what a hook says before the answer, so it is asked afterwards, once. Its input is told by "hookEventName".
    const h4ck::Json* again = json.find("stop_hook_active");
    if (json.find("hookEventName") != nullptr && answer != nullptr && (again == nullptr || again->text != "true"))
    {
        std::printf("{\"decision\":\"block\",\"reason\":\"%s Your last answer had no such line: reply now with only that line.\"}\n", h4ck::jsonEscape(rule(0)).c_str());
    }
    return 0;
}
