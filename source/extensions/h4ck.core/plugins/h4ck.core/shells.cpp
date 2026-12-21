#include "state.h"

#include <h4ck/core/shell_persist.h>

#include <carb/Framework.h>
#include <carb/InterfaceUtils.h>
#include <carb/dictionary/IDictionary.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace h4ck
{
namespace
{

ShellSaveMetaFn g_shellMeta = nullptr;

std::string shareRoot()
{
    const char* home = std::getenv("HOME");
    const std::string root = home != nullptr && home[0] != '\0' ? home : "/tmp";
    return root;
}

std::string shareDir()
{
    const std::string root = shareRoot();
    const std::string dir = root + "/.local/share/h4ck";
    ::mkdir((root + "/.local").c_str(), 0755);
    ::mkdir((root + "/.local/share").c_str(), 0755);
    ::mkdir(dir.c_str(), 0755);
    return dir;
}

std::string shellsDir()
{
    const std::string dir = shareDir() + "/shells";
    ::mkdir(dir.c_str(), 0755);
    return dir;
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

std::string readCwd(int pid)
{
    if (pid <= 0)
    {
        return {};
    }
    char link[64];
    std::snprintf(link, sizeof link, "/proc/%d/cwd", pid);
    char path[4096];
    const ssize_t n = ::readlink(link, path, sizeof path - 1);
    if (n <= 0)
    {
        return {};
    }
    path[n] = '\0';
    return path;
}

bool writeFileMode(const std::string& path, const std::string& body, mode_t mode)
{
    const std::string tmp = path + ".tmp";
    FILE* file = std::fopen(tmp.c_str(), "w");
    if (file == nullptr)
    {
        return false;
    }
    const bool ok = std::fwrite(body.data(), 1, body.size(), file) == body.size() && std::fclose(file) == 0;
    if (!ok)
    {
        return false;
    }
    ::chmod(tmp.c_str(), mode);
    if (std::rename(tmp.c_str(), path.c_str()) != 0)
    {
        return false;
    }
    ::chmod(path.c_str(), mode);
    return true;
}

bool saveTextEnabled()
{
    auto* dict = carb::getCachedInterface<carb::dictionary::IDictionary>();
    if (dict == nullptr)
    {
        return true;
    }
    const carb::dictionary::Item* settings = dict->getItem(nullptr, "/exts/h4ck/shells");
    if (settings == nullptr)
    {
        return true;
    }
    const carb::dictionary::Item* saveText = dict->getItem(settings, "saveText");
    if (saveText == nullptr)
    {
        return true;
    }
    return dict->getAsBool(saveText);
}

} // namespace

void setShellSaveMeta(ShellSaveMetaFn hook)
{
    g_shellMeta = hook;
}

bool saveShellsFile(Harness& state)
{
    const std::string dir = shareDir();
    const std::string shells = shellsDir();
    ::chmod(shells.c_str(), 0700);
    const int front = state.selectedSession;
    std::ostringstream json;
    json << "{\n  \"version\": 1,\n  \"shells\": [\n";
    int order = 0;
    const bool saveText = saveTextEnabled();
    for (int id : state.sessionOrder)
    {
        auto it = state.sessions.find(id);
        if (it == state.sessions.end() || it->second == nullptr)
        {
            continue;
        }
        Session& session = *it->second;
        if (!session.alive)
        {
            continue;
        }
        const std::string cwd = readCwd(session.pid);
        ShellSaveMeta meta;
        if (g_shellMeta != nullptr)
        {
            meta = g_shellMeta(session.id, session.pid);
        }
        std::string title = meta.title;
        if (title.empty())
        {
            title = cwd.empty() ? session.space : cwd;
        }
        std::string textFile;
        if (saveText)
        {
            textFile = "shells/" + std::to_string(order) + ".txt";
            const std::string textPath = dir + "/" + textFile;
            const std::string body = sessionTranscript(session, 2000);
            if (!writeFileMode(textPath, body, 0600))
            {
                return false;
            }
        }
        if (order != 0)
        {
            json << ",\n";
        }
        json << "    {\n"
             << "      \"order\": " << order << ",\n"
             << "      \"session\": " << session.id << ",\n"
             << "      \"cwd\": \"" << jsonEscape(cwd) << "\",\n"
             << "      \"title\": \"" << jsonEscape(title) << "\",\n"
             << "      \"front\": " << (session.id == front ? "true" : "false") << ",\n"
             << "      \"agent\": \"" << jsonEscape(meta.agent) << "\",\n"
             << "      \"agentSession\": \"" << jsonEscape(meta.agentSession) << "\",\n"
             << "      \"rows\": " << session.rows << ",\n"
             << "      \"cols\": " << session.cols << ",\n"
             << "      \"textFile\": \"" << jsonEscape(textFile) << "\"\n"
             << "    }";
        ++order;
    }
    json << "\n  ]\n}\n";
    const std::string path = dir + "/shells.json";
    if (!writeFileMode(path, json.str(), 0600))
    {
        return false;
    }
    return true;
}

} // namespace h4ck