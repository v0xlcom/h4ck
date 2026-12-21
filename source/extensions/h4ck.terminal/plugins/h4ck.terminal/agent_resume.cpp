#include "agent_resume.h"
#include "menu.h"

#include <h4ck/core/IHarness.h>
#include <h4ck/core/shell_persist.h>

#include <carb/InterfaceUtils.h>
#include <carb/logging/Log.h>
#include <omni/ui/Workspace.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <vector>

namespace
{

struct Record
{
    std::string agent;
    std::string cwd;
    std::string session;
    bool same(const Record& other) const
    {
        return agent == other.agent && cwd == other.cwd && session == other.session;
    }
};

Record g_saved;
bool g_loaded = false;
bool g_restored = false;
bool g_shellsJsonRestored = false;

struct SavedShell
{
    int order = 0;
    std::string cwd;
    std::string title;
    bool front = false;
    std::string agent;
    std::string agentSession;
    int rows = 24;
    int cols = 80;
    std::string textFile;
};

std::string shareDir();
std::string jsonString(const std::string& text, const char* key);
std::string canonical(std::string name);

std::string shellsJsonPath()
{
    return shareDir() + "/shells.json";
}

std::string readWhole(const std::string& path)
{
    std::ifstream in(path);
    if (!in)
    {
        return {};
    }
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::vector<SavedShell> readShellsFile()
{
    const std::string text = readWhole(shellsJsonPath());
    if (text.empty())
    {
        return {};
    }
    auto numberField = [](const std::string& object, const char* key) {
        const std::string pattern = std::string("\"") + key + "\"";
        const size_t at = object.find(pattern);
        if (at == std::string::npos)
        {
            return 0;
        }
        const size_t colon = object.find(':', at + pattern.size());
        if (colon == std::string::npos)
        {
            return 0;
        }
        return std::atoi(object.c_str() + colon + 1);
    };
    std::vector<SavedShell> rows;
    size_t cursor = 0;
    while (cursor < text.size())
    {
        const size_t open = text.find('{', cursor);
        if (open == std::string::npos)
        {
            break;
        }
        const size_t close = text.find('}', open);
        if (close == std::string::npos)
        {
            break;
        }
        const std::string object = text.substr(open, close - open + 1);
        if (object.find("\"order\"") != std::string::npos && object.find("\"cwd\"") != std::string::npos)
        {
            SavedShell row;
            row.cwd = jsonString(object, "cwd");
            row.title = jsonString(object, "title");
            row.agent = canonical(jsonString(object, "agent"));
            row.agentSession = jsonString(object, "agentSession");
            row.textFile = jsonString(object, "textFile");
            row.order = numberField(object, "order");
            row.rows = numberField(object, "rows");
            row.cols = numberField(object, "cols");
            if (row.rows <= 0)
            {
                row.rows = 24;
            }
            if (row.cols <= 0)
            {
                row.cols = 80;
            }
            row.front = object.find("\"front\": true") != std::string::npos;
            if (!row.cwd.empty())
            {
                rows.push_back(std::move(row));
            }
        }
        cursor = close + 1;
    }
    std::sort(rows.begin(), rows.end(), [](const SavedShell& a, const SavedShell& b) { return a.order < b.order; });
    return rows;
}

std::string lowerCopy(std::string text)
{
    for (char& c : text)
    {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

std::string baseName(const std::string& path)
{
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string canonical(std::string name)
{
    name = lowerCopy(baseName(name));
    if (name == "grok-cli" || name == "grok-build" || name == "agent" || name == "agent-host")
    {
        return "grok";
    }
    if (name == "codex-cli")
    {
        return "codex";
    }
    return name;
}

bool knownAgent(const std::string& name)
{
    static const char* names[] = {"grok", "agent", "agent-host", "codex", "opencode", "claude", "aider", "gemini",
                                  "cursor-agent", "crush", "amp", "copilot", "goose", "openhands", "aichat", "sgpt",
                                  "ollama", "kimi", "qwen", "chatgpt", "openai", "cline", "continue", "hermes"};
    for (const char* item : names)
    {
        if (name == item)
        {
            return true;
        }
    }
    return false;
}

bool safeToken(const std::string& text)
{
    if (text.empty() || text.size() > 128)
    {
        return false;
    }
    for (char c : text)
    {
        if (std::isalnum(static_cast<unsigned char>(c)) == 0 && c != '-' && c != '_' && c != '.')
        {
            return false;
        }
    }
    return true;
}

std::string shareDir()
{
    const char* home = std::getenv("HOME");
    const std::string root = home != nullptr && home[0] != '\0' ? home : "/tmp";
    const std::string dir = root + "/.local/share/h4ck";
    ::mkdir((root + "/.local").c_str(), 0755);
    ::mkdir((root + "/.local/share").c_str(), 0755);
    ::mkdir(dir.c_str(), 0755);
    return dir;
}

std::string agentPath()
{
    return shareDir() + "/agent.json";
}

std::string jsonEscape(const std::string& text)
{
    std::string out;
    for (char c : text)
    {
        if (c == '\\' || c == '"')
        {
            out.push_back('\\');
        }
        if (c == '\n' || c == '\r')
        {
            continue;
        }
        out.push_back(c);
    }
    return out;
}

std::string jsonString(const std::string& text, const char* key)
{
    const std::string pattern = std::string("\"") + key + "\"";
    const size_t at = text.find(pattern);
    if (at == std::string::npos)
    {
        return {};
    }
    const size_t colon = text.find(':', at + pattern.size());
    if (colon == std::string::npos)
    {
        return {};
    }
    const size_t quote = text.find('"', colon + 1);
    if (quote == std::string::npos)
    {
        return {};
    }
    std::string out;
    for (size_t i = quote + 1; i < text.size(); ++i)
    {
        if (text[i] == '\\' && i + 1 < text.size())
        {
            out.push_back(text[++i]);
            continue;
        }
        if (text[i] == '"')
        {
            break;
        }
        out.push_back(text[i]);
    }
    return out;
}

bool writeRecord(const Record& record)
{
    const std::string path = agentPath();
    const std::string tmp = path + ".tmp";
    FILE* file = std::fopen(tmp.c_str(), "w");
    if (file == nullptr)
    {
        return false;
    }
    const std::string body = std::string("{\n  \"agent\": \"") + jsonEscape(record.agent) + "\",\n  \"cwd\": \"" +
                              jsonEscape(record.cwd) + "\",\n  \"session\": \"" + jsonEscape(record.session) + "\"\n}\n";
    const bool ok = std::fputs(body.c_str(), file) >= 0 && std::fclose(file) == 0;
    if (!ok)
    {
        return false;
    }
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

Record readRecord()
{
    Record record;
    std::ifstream in(agentPath());
    if (!in)
    {
        return record;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    record.agent = canonical(jsonString(text, "agent"));
    record.cwd = jsonString(text, "cwd");
    record.session = jsonString(text, "session");
    if (!knownAgent(record.agent))
    {
        return Record{};
    }
    if (!record.session.empty() && !safeToken(record.session))
    {
        record.session.clear();
    }
    return record;
}

void loadOnce()
{
    if (g_loaded)
    {
        return;
    }
    g_saved = readRecord();
    g_loaded = true;
}

std::string readLink(const std::string& path)
{
    char buffer[4096];
    const ssize_t n = ::readlink(path.c_str(), buffer, sizeof buffer - 1);
    if (n <= 0)
    {
        return {};
    }
    buffer[n] = '\0';
    return buffer;
}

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

std::vector<std::string> commandArgs(int pid)
{
    const std::string text = readProcFile("/proc/" + std::to_string(pid) + "/cmdline");
    std::vector<std::string> args;
    std::string current;
    for (char c : text)
    {
        if (c == '\0')
        {
            if (!current.empty())
            {
                args.push_back(current);
                current.clear();
            }
            continue;
        }
        current.push_back(c);
    }
    if (!current.empty())
    {
        args.push_back(current);
    }
    return args;
}

std::string argToken(const std::string& arg)
{
    if (arg.compare(0, 9, "--resume=") == 0)
    {
        return arg.substr(9);
    }
    if (arg.compare(0, 10, "--session=") == 0)
    {
        return arg.substr(10);
    }
    return {};
}

std::string sessionFromArgs(const std::vector<std::string>& args)
{
    for (size_t i = 0; i < args.size(); ++i)
    {
        const std::string inlineId = argToken(args[i]);
        if (safeToken(inlineId))
        {
            return inlineId;
        }
        const bool flag = args[i] == "--resume" || args[i] == "--session" || args[i] == "-r" || args[i] == "-s" ||
                          args[i] == "resume";
        if (flag && i + 1 < args.size() && safeToken(args[i + 1]))
        {
            return args[i + 1];
        }
    }
    return {};
}

void collectPids(int pid, std::vector<int>& out, int depth)
{
    if (pid <= 1 || depth > 6 || out.size() > 48)
    {
        return;
    }
    for (int seen : out)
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
        collectPids(child, out, depth + 1);
    }
}

std::string grokSession(const std::vector<int>& pids, const std::string& cwd)
{
    const char* home = std::getenv("HOME");
    if (home == nullptr || home[0] == '\0')
    {
        return {};
    }
    std::ifstream in(std::string(home) + "/.grok/active_sessions.json");
    if (!in)
    {
        return {};
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string cwdId;
    std::string cwdOpened;
    size_t start = 0;
    while (start < text.size())
    {
        const size_t open = text.find('{', start);
        if (open == std::string::npos)
        {
            break;
        }
        const size_t close = text.find('}', open);
        if (close == std::string::npos)
        {
            break;
        }
        const std::string object = text.substr(open, close - open + 1);
        const std::string id = jsonString(object, "session_id");
        const std::string rowCwd = jsonString(object, "cwd");
        const std::string opened = jsonString(object, "opened_at");
        int rowPid = 0;
        const size_t pidKey = object.find("\"pid\"");
        if (pidKey != std::string::npos)
        {
            const size_t colon = object.find(':', pidKey + 5);
            if (colon != std::string::npos)
            {
                rowPid = std::atoi(object.c_str() + colon + 1);
            }
        }
        if (safeToken(id))
        {
            for (int pid : pids)
            {
                if (pid == rowPid)
                {
                    return id;
                }
            }
            if (!cwd.empty() && rowCwd == cwd && (cwdOpened.empty() || opened > cwdOpened))
            {
                cwdId = id;
                cwdOpened = opened;
            }
        }
        start = close + 1;
    }
    return cwdId;
}

std::string resumeLine(const Record& record)
{
    if (!knownAgent(record.agent))
    {
        return {};
    }
    const std::string& agent = record.agent;
    const std::string& session = record.session;
    if (safeToken(session))
    {
        if (agent == "opencode" || agent == "kimi")
        {
            return agent + " --session " + session + "\n";
        }
        if (agent == "codex")
        {
            return "codex resume " + session + "\n";
        }
        if (agent == "copilot")
        {
            return "copilot --resume=" + session + "\n";
        }
        return agent + " --resume " + session + "\n";
    }
    if (agent == "grok" || agent == "opencode" || agent == "cursor-agent")
    {
        return agent + " -c\n";
    }
    return agent + "\n";
}

std::string matchedName(const std::string& token)
{
    const std::string name = canonical(token);
    return knownAgent(name) ? name : std::string();
}

} // namespace

std::string agentName(int pid)
{
    if (pid <= 1)
    {
        return {};
    }
    std::string name = readProcFile("/proc/" + std::to_string(pid) + "/comm");
    if (!name.empty())
    {
        if (name.back() == '\n')
        {
            name.pop_back();
        }
        const std::string matched = matchedName(name);
        if (!matched.empty())
        {
            return matched;
        }
    }
    const std::vector<std::string> args = commandArgs(pid);
    if (args.empty())
    {
        return {};
    }
    const std::string first = matchedName(args[0]);
    if (!first.empty())
    {
        return first;
    }
    const std::string program = lowerCopy(baseName(args[0]));
    if (program != "node" && program != "python" && program != "python3" && program != "bun" && program != "deno")
    {
        return {};
    }
    if (args.size() < 2)
    {
        return {};
    }
    return matchedName(args[1]);
}

void rememberAgent(int aiPid)
{
    loadOnce();
    const std::string agent = agentName(aiPid);
    if (agent.empty())
    {
        return;
    }
    const std::string cwd = readLink("/proc/" + std::to_string(aiPid) + "/cwd");
    if (cwd.empty() || cwd.find('\n') != std::string::npos)
    {
        return;
    }
    std::vector<int> pids;
    collectPids(aiPid, pids, 0);
    std::string session = sessionFromArgs(commandArgs(aiPid));
    if (session.empty() && agent == "grok")
    {
        session = grokSession(pids, cwd);
    }
    if (!session.empty() && !safeToken(session))
    {
        session.clear();
    }
    if (session.empty() && g_saved.agent == agent && g_saved.cwd == cwd)
    {
        session = g_saved.session;
    }
    Record next;
    next.agent = agent;
    next.cwd = cwd;
    next.session = session;
    if (next.same(g_saved))
    {
        return;
    }
    if (!writeRecord(next))
    {
        return;
    }
    g_saved = next;
}

static bool restoreShellsJson(h4ck::IHarness* harness)
{
    const std::vector<SavedShell> shells = readShellsFile();
    if (shells.empty())
    {
        return false;
    }
    int frontId = -1;
  std::vector<std::pair<int, SavedShell>> opened;
    for (const SavedShell& row : shells)
    {
        struct stat folder
        {
        };
        if (::stat(row.cwd.c_str(), &folder) != 0 || S_ISDIR(folder.st_mode) == 0)
        {
            continue;
        }
        const int session = harness->spawnInRestore(nullptr, row.cwd.c_str());
        if (session < 0)
        {
            continue;
        }
        if (row.rows > 0 && row.cols > 0)
        {
            harness->resize(session, row.rows, row.cols);
        }
        if (!row.textFile.empty())
        {
            const std::string text = readWhole(shareDir() + "/" + row.textFile);
            if (!text.empty())
            {
                harness->primeSession(session, text.data(), static_cast<int>(text.size()));
            }
            else
            {
                harness->primeSession(session, nullptr, 0);
            }
        }
        if (!row.agent.empty())
        {
            Record rec;
            rec.agent = row.agent;
            rec.cwd = row.cwd;
            rec.session = row.agentSession;
            const std::string line = resumeLine(rec);
            if (!line.empty())
            {
                harness->writeBytes(session, line.data(), static_cast<int>(line.size()));
            }
        }
        opened.emplace_back(session, row);
        if (row.front)
        {
            frontId = session;
        }
    }
    if (opened.empty())
    {
        return false;
    }
    if (frontId < 0)
    {
        frontId = opened.front().first;
    }
    harness->selectSession(frontId);
    g_shellsJsonRestored = true;
    h4ck::requestLayoutReapplyAfterShellRestore();
    CARB_LOG_INFO("h4ck: restored %zu shells", opened.size());
    return true;
}

h4ck::ShellSaveMeta shellMetaForSave(int sessionId, int shellPid)
{
    h4ck::ShellSaveMeta meta;
    const std::string needle = "###h4ck-" + std::to_string(sessionId);
    for (const auto& handle : omni::ui::Workspace::getWindows())
    {
        if (!handle)
        {
            continue;
        }
        const std::string title = handle->getTitle();
        if (title.find(needle) == std::string::npos)
        {
            continue;
        }
        const size_t cut = title.find("###");
        meta.title = cut == std::string::npos ? title : title.substr(0, cut);
        break;
    }
    std::vector<int> pids;
    collectPids(shellPid, pids, 0);
    for (const int pid : pids)
    {
        const std::string agent = agentName(pid);
        if (agent.empty())
        {
            continue;
        }
        meta.agent = agent;
        meta.agentSession = sessionFromArgs(commandArgs(pid));
        if (meta.agentSession.empty() && agent == "grok")
        {
            const std::string cwd = readLink("/proc/" + std::to_string(pid) + "/cwd");
            meta.agentSession = grokSession(pids, cwd);
        }
        if (!meta.agentSession.empty() && !safeToken(meta.agentSession))
        {
            meta.agentSession.clear();
        }
        break;
    }
    return meta;
}

void installShellPersistence()
{
    auto* harness = carb::getCachedInterface<h4ck::IHarness>();
    if (harness != nullptr && harness->setShellSaveMetaHook != nullptr)
    {
        harness->setShellSaveMetaHook(reinterpret_cast<void*>(shellMetaForSave));
    }
}

void restoreLastAgent(h4ck::IHarness* harness)
{
    if (g_restored || harness == nullptr || harness->sessionCount() > 0)
    {
        if (harness != nullptr)
        {
            g_restored = true;
        }
        return;
    }
    g_restored = true;
    if (restoreShellsJson(harness))
    {
        return;
    }
    loadOnce();
    if (g_saved.agent.empty() || g_saved.cwd.empty())
    {
        return;
    }
    struct stat folder
    {
    };
    if (::stat(g_saved.cwd.c_str(), &folder) != 0 || S_ISDIR(folder.st_mode) == 0)
    {
        return;
    }
    const std::string line = resumeLine(g_saved);
    if (line.empty())
    {
        return;
    }
    const int session = harness->spawnIn(nullptr, g_saved.cwd.c_str());
    if (session < 0)
    {
        return;
    }
    harness->writeBytes(session, line.data(), static_cast<int>(line.size()));
    CARB_LOG_INFO("h4ck: resume %s in %s", g_saved.agent.c_str(), g_saved.cwd.c_str());
}
