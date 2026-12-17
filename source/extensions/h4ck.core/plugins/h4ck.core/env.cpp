#include "state.h"

#include <dlfcn.h>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

extern char** environ;

namespace h4ck
{
namespace
{

bool keepVar(const char* entry)
{
    const char* eq = std::strchr(entry, '=');
    if (eq == nullptr || eq == entry)
    {
        return false;
    }
    const auto nameLen = static_cast<size_t>(eq - entry);
    auto starts = [&](const char* prefix) {
        const size_t n = std::strlen(prefix);
        return nameLen >= n && std::strncmp(entry, prefix, n) == 0;
    };
    if (starts("OMNI_") || starts("CARB_") || starts("KIT_") || starts("WARP_"))
    {
        return false;
    }
    auto isName = [&](const char* name) { return nameLen == std::strlen(name) && std::strncmp(entry, name, nameLen) == 0; };
    if (isName("PYTHONPATH") || isName("PYTHONHOME") || isName("PYTHONEXECUTABLE") || isName("LD_LIBRARY_PATH") ||
        isName("LD_PRELOAD") || isName("TERM") || isName("COLORTERM") || isName("PS1"))
    {
        return false;
    }
    return true;
}

} // namespace

std::string releaseDir()
{
    Dl_info info{};
    if (::dladdr(reinterpret_cast<void*>(&releaseDir), &info) == 0 || info.dli_fname == nullptr)
    {
        return {};
    }
    std::string path(info.dli_fname);
    for (int i = 0; i < 4; ++i)
    {
        const size_t slash = path.rfind('/');
        if (slash == std::string::npos)
        {
            return {};
        }
        path.resize(slash);
    }
    return path;
}

std::vector<std::string> buildEnv(const std::string& space, int session)
{
    std::vector<std::string> env;
    for (char** cur = ::environ; cur != nullptr && *cur != nullptr; ++cur)
    {
        if (keepVar(*cur))
        {
            env.emplace_back(*cur);
        }
    }
    std::string binDir = releaseDir();
    if (!binDir.empty() && ::access((binDir + "/h4ck").c_str(), X_OK) != 0)
    {
        binDir.clear();
    }
    if (!binDir.empty())
    {
        bool sawPath = false;
        for (std::string& entry : env)
        {
            if (entry.compare(0, 5, "PATH=") == 0)
            {
                entry.insert(5, binDir + ":");
                sawPath = true;
                break;
            }
        }
        if (!sawPath)
        {
            env.emplace_back("PATH=" + binDir);
        }
        env.emplace_back("H4CK_BIN=" + binDir + "/h4ck");
    }
    env.emplace_back("TERM=xterm-256color");
    env.emplace_back("COLORTERM=truecolor");
    env.emplace_back("H4CK_SPACE=" + space);
    env.emplace_back("H4CK_SESSION=" + std::to_string(session));
    return env;
}

} // namespace h4ck
