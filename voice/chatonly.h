// The lock behind "Read ...", "Say ...", "Write ..." and their German forms: until the next prompt, the hooks refuse every
// tool that is not known to only look things up. It keeps an eager model from working when only an answer was wanted.
// It is no protection against an attacker.
#pragma once

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <set>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace h4ck
{

namespace chatonly
{

inline bool startsWith(const std::string& text, const std::string& begin)
{
    return text.compare(0, begin.size(), begin) == 0;
}

// Splits a shell line into its commands. False for everything this reader does not fully understand, such as variables,
// substitutions, comments, here-documents, and output into a file.
inline bool commandsOf(const std::string& line, std::vector<std::vector<std::string>>& commands)
{
    commands.assign(1, {});
    std::string word;
    bool inWord = false;
    const auto endWord = [&] {
        if (inWord)
        {
            commands.back().push_back(word);
        }
        word.clear();
        inWord = false;
    };
    const auto endCommand = [&] {
        endWord();
        if (!commands.back().empty())
        {
            commands.emplace_back();
        }
    };
    const auto isName = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; };
    const auto at = [&](size_t i) { return i < line.size() ? line[i] : '\0'; };
    for (size_t i = 0; i < line.size(); ++i)
    {
        const char c = line[i];
        if (c == '\'')
        {
            const size_t end = line.find('\'', i + 1);
            if (end == std::string::npos)
            {
                return false;
            }
            word += line.substr(i + 1, end - i - 1);
            inWord = true;
            i = end;
        }
        else if (c == '"')
        {
            inWord = true;
            for (++i; at(i) != '"'; ++i)
            {
                if (i >= line.size() || at(i) == '`')
                {
                    return false;
                }
                if (at(i) == '$' && (isName(at(i + 1)) || (at(i + 1) != '\0' && std::strchr("{([*@#?$!-", at(i + 1)) != nullptr)) &&
                    !(line.compare(i, 5, "$HOME") == 0 && !isName(at(i + 5))))
                {
                    return false;
                }
                if (at(i) == '\\' && at(i + 1) != '\0' && std::strchr("\\\"$`\n", at(i + 1)) != nullptr)
                {
                    ++i;
                }
                word += at(i);
            }
        }
        else if (c == '\\')
        {
            if (at(i + 1) == '\0' || at(i + 1) == '\n')
            {
                return false;
            }
            word += line[++i];
            inWord = true;
        }
        else if (c == ' ' || c == '\t')
        {
            endWord();
        }
        else if (c == '>' || (c == '&' && at(i + 1) == '>'))
        {
            // Only into /dev/null, or one output into the other.
            if (c == '&')
            {
                ++i;
                endWord();
            }
            else if (word.find_first_not_of("0123456789") == std::string::npos)
            {
                word.clear(); // The number of the output.
                inWord = false;
            }
            else
            {
                endWord();
            }
            if (at(i + 1) == '>')
            {
                ++i;
            }
            ++i;
            size_t length = 0;
            if (c == '>' && at(i) == '&' && (at(i + 1) == '1' || at(i + 1) == '2'))
            {
                length = 2;
            }
            else
            {
                while (at(i) == ' ')
                {
                    ++i;
                }
                length = line.compare(i, 9, "/dev/null") == 0 ? 9 : 0;
            }
            i += length;
            if (length == 0 || (at(i) != '\0' && std::strchr(" \t\n;|&", at(i)) == nullptr))
            {
                return false;
            }
            --i;
        }
        else if (c == ';' || c == '|' || c == '&' || c == '\n')
        {
            endCommand();
        }
        else if (std::strchr("$`(){}<!", c) != nullptr || c == '\0' || (c == '#' && !inWord))
        {
            return false;
        }
        else
        {
            word += c;
            inWord = true;
        }
    }
    endCommand();
    commands.pop_back();
    return !commands.empty();
}

// Options that begin with one of these, also shortened as in "--outp", and single letters, also joined as in "-ro".
inline bool hasOption(const std::vector<std::string>& words, const std::vector<std::string>& longOnes, const char* letters)
{
    for (size_t i = 1; i < words.size(); ++i)
    {
        const std::string& word = words[i];
        if (startsWith(word, "--"))
        {
            for (const std::string& option : longOnes)
            {
                if (startsWith(word, option))
                {
                    return true;
                }
            }
        }
        else if (word.size() > 1 && word[0] == '-' && word.find_first_of(letters, 1) != std::string::npos)
        {
            return true;
        }
    }
    return false;
}

inline bool onlyLooks(std::vector<std::string> words)
{
    static const std::set<std::string> plain = {
        "ls", "cat", "head", "tail", "wc", "cut", "tr", "stat", "du", "df", "ps", "pwd", "cd", "echo", "printf", "which", "whereis", "whoami", "id",
        "groups", "uname", "uptime", "free", "lscpu", "lsblk", "lsusb", "lspci", "grep", "egrep", "fgrep", "nl", "tac", "basename", "dirname", "realpath",
        "readlink", "diff", "cmp", "comm", "column", "true", "false", "test", "sha256sum", "md5sum", "jq", "strings", "od", "hexdump", "seq", "sleep", "printenv", "pgrep"
    };
    for (const char* folder : { "/usr/bin/", "/bin/" })
    {
        if (startsWith(words[0], folder))
        {
            words[0].erase(0, std::strlen(folder));
        }
    }
    const std::string& name = words[0];
    if (plain.count(name) != 0)
    {
        return true;
    }
    if (name == "find")
    {
        for (const std::string& word : words)
        {
            for (const char* bad : { "-exec", "-ok", "-delete", "-fprint", "-fls" })
            {
                if (startsWith(word, bad))
                {
                    return false;
                }
            }
        }
        return true;
    }
    if (name == "rg")
    {
        for (const std::string& word : words)
        {
            if (word == "--pre" || startsWith(word, "--pre=") || startsWith(word, "--hostname-bin"))
            {
                return false;
            }
        }
        return true;
    }
    if (name == "sort")
    {
        return !hasOption(words, { "--o", "--c" }, "o");
    }
    if (name == "tree")
    {
        return !hasOption(words, { "--o" }, "oR");
    }
    if (name == "file")
    {
        return !hasOption(words, { "--c" }, "C");
    }
    if (name == "date")
    {
        return !hasOption(words, { "--s" }, "s");
    }
    if (name == "uniq") // A second name would be a file to write.
    {
        for (size_t i = 1; i < words.size(); ++i)
        {
            if (words[i][0] != '-' || words[i] == "-" || words[i] == "--")
            {
                return false;
            }
        }
        return true;
    }
    if (name == "sed") // Only "sed -n 10,20p": sed scripts can write files and start programs.
    {
        if (words.size() < 3 || words[1] != "-n" || words[2].size() < 2 || words[2].back() != 'p' ||
            words[2].find_first_not_of("0123456789,$") != words[2].size() - 1)
        {
            return false;
        }
        for (size_t i = 3; i < words.size(); ++i)
        {
            if (words[i][0] == '-')
            {
                return false;
            }
        }
        return true;
    }
    if (name == "nvidia-smi")
    {
        for (size_t i = 1; i < words.size(); ++i)
        {
            if (words[i] != "-q" && words[i] != "-L" && !startsWith(words[i], "--query-") && !startsWith(words[i], "--format="))
            {
                return false;
            }
        }
        return true;
    }
    if (name == "journalctl")
    {
        return !hasOption(words, { "--v", "--rot", "--fl", "--sy", "--rel", "--sm", "--se", "--up", "--cursor-file" }, "");
    }
    if (name == "systemctl" || name == "git")
    {
        static const std::set<std::string> service = { "status", "show", "cat", "is-active", "is-enabled", "is-failed", "list-units", "list-unit-files", "list-timers" };
        static const std::set<std::string> history = { "status", "log", "diff", "show", "blame", "grep", "ls-files", "ls-tree", "rev-parse", "describe", "shortlog", "rev-list", "merge-base" };
        size_t i = 1;
        while (i < words.size() && (words[i] == "--no-pager" || words[i] == "--user" || (name == "git" && words[i] == "-C")))
        {
            i += words[i] == "-C" ? 2 : 1;
        }
        if (i >= words.size() || (name == "git" ? history : service).count(words[i]) == 0)
        {
            return false;
        }
        const std::vector<std::string> rest(words.begin() + static_cast<std::ptrdiff_t>(i), words.end());
        return name != "git" || !hasOption(rest, { "--ou", "--op", "--ext", "--textc" }, "O");
    }
    return false;
}

inline bool looksOnly(const std::string& line)
{
    std::vector<std::vector<std::string>> commands;
    if (!commandsOf(line, commands))
    {
        return false;
    }
    for (const auto& command : commands)
    {
        if (command[0].empty() || !onlyLooks(command))
        {
            return false;
        }
    }
    return true;
}

// "session_screen" and "getStatus" in lower-case words.
inline std::vector<std::string> partsOf(const std::string& name)
{
    std::vector<std::string> parts(1);
    for (size_t i = 0; i < name.size(); ++i)
    {
        const auto c = static_cast<unsigned char>(name[i]);
        const bool hump = i > 0 && std::isupper(c) != 0 && std::islower(static_cast<unsigned char>(name[i - 1])) != 0;
        if ((std::isalnum(c) == 0 || hump) && !parts.back().empty())
        {
            parts.emplace_back();
        }
        if (std::isalnum(c) != 0)
        {
            parts.back() += static_cast<char>(std::tolower(c));
        }
    }
    return parts;
}

// Tools of the AI programs: Claude Code, Codex, Grok and OpenCode. Unknown ones are refused. command is the one of a shell tool.
inline bool allowed(const std::string& tool, const std::string& command)
{
    static const std::set<std::string> shells = { "Bash", "bash", "shell", "Shell", "exec_command", "run_terminal_command" };
    // Agents of Claude Code run under the session of the prompt, so their tools are refused, too.
    static const std::set<std::string> known = {
        "Read", "Glob", "Grep", "LS", "WebFetch", "WebSearch", "ToolSearch", "AskUserQuestion", "TodoWrite", "TaskCreate", "TaskUpdate", "TaskList", "TaskGet",
        "TaskOutput", "BashOutput", "Agent", "Skill", "ListMcpResourcesTool", "ReadMcpResourceTool", "StructuredOutput",
        "read_file", "list_dir", "grep", "web_search", "web_fetch", "todo_write", "ask_user_question", "search_tool",
        "update_plan", "view_image", "request_user_input", "list_mcp_resources", "read_mcp_resource", "tool_search",
        "read", "glob", "webfetch", "websearch", "todowrite", "question", "skill"
    };
    if (shells.count(tool) != 0)
    {
        return looksOnly(command);
    }
    if (known.count(tool) != 0)
    {
        return true;
    }
    // Tools of MCP servers, "mcp__server__tool" or "server__tool": judged by the words of their name.
    const size_t cut = tool.rfind("__");
    if (cut == std::string::npos)
    {
        return false;
    }
    static const std::set<std::string> looking = { "get", "list", "read", "search", "status", "notes", "find", "lookup", "view", "describe", "query", "screen",
                                                   "scrollback", "cells", "catalog", "guide", "doctor", "statistics", "models", "info", "constraints", "sources" };
    static const std::set<std::string> changing = { "set", "write", "delete", "remove", "create", "update", "edit", "add", "send", "run", "start", "stop", "restart",
                                                    "quit", "kill", "close", "open", "move", "rename", "save", "publish", "upload", "post", "put", "insert", "replace",
                                                    "clear", "queue", "cancel", "reply", "execute", "exec", "install", "activate", "enable", "disable", "mark", "unread" };
    bool looks = false;
    for (const std::string& part : partsOf(tool.substr(cut + 2)))
    {
        if (changing.count(part) != 0)
        {
            return false;
        }
        looks = looks || looking.count(part) != 0;
    }
    return looks;
}

inline std::string folder()
{
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    return (runtime != nullptr && *runtime != '\0' ? std::string(runtime) : "/run/user/" + std::to_string(getuid())) + "/h4ck-chat-only";
}

// One empty file for each locked session. Names may only hold letters, digits and "-".
inline std::string file(const std::string& shell, const std::string& session)
{
    std::string name = shell + "." + session;
    for (char& c : name)
    {
        c = std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '.' ? c : '-';
    }
    return folder() + "/" + name.substr(0, 200);
}

inline void lock(const std::string& shell, const std::string& session, bool on)
{
    const std::string path = file(shell, session);
    if (!on)
    {
        ::unlink(path.c_str());
        return;
    }
    mkdir(folder().c_str(), 0700);
    if (std::FILE* out = std::fopen(path.c_str(), "w"))
    {
        std::fclose(out);
    }
}

inline bool locked(const std::string& shell, const std::string& session)
{
    return access(file(shell, session).c_str(), F_OK) == 0;
}

// Whether any session of this shell is locked, for a message that cannot be read.
inline bool lockedShell(const std::string& shell)
{
    const std::string begin = file(shell, "").substr(folder().size() + 1);
    bool found = false;
    if (DIR* files = opendir(folder().c_str()))
    {
        while (const dirent* entry = readdir(files))
        {
            found = found || startsWith(entry->d_name, begin);
        }
        closedir(files);
    }
    return found;
}

} // namespace chatonly

} // namespace h4ck
