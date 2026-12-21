#pragma once

#include <string>

namespace h4ck
{

struct ShellSaveMeta
{
    std::string title;
    std::string agent;
    std::string agentSession;
};

using ShellSaveMetaFn = ShellSaveMeta (*)(int sessionId, int shellPid);

// Optional hook from h4ck.terminal for titles and AI CLI metadata when saving shells.json.
#if defined(_WIN32)
void setShellSaveMeta(ShellSaveMetaFn hook);
#else
__attribute__((visibility("default"))) void setShellSaveMeta(ShellSaveMetaFn hook);
#endif

} // namespace h4ck