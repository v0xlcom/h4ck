#include "state.h"

#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/ioctl.h>
#include <termios.h>

#include <string>
#include <vector>

namespace h4ck
{

int openMaster(int rows, int cols)
{
    const int master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (master < 0)
    {
        return -1;
    }
    if (grantpt(master) != 0 || unlockpt(master) != 0)
    {
        close(master);
        return -1;
    }
    winsize size{};
    size.ws_row = static_cast<unsigned short>(rows);
    size.ws_col = static_cast<unsigned short>(cols);
    ioctl(master, TIOCSWINSZ, &size);
    const int flags = fcntl(master, F_GETFL, 0);
    if (flags >= 0)
    {
        fcntl(master, F_SETFL, flags | O_NONBLOCK);
    }
    return master;
}

bool spawnShell(int master, const char* cwd, const std::vector<std::string>& env, int* pidOut)
{
    char slave[64];
    if (ptsname_r(master, slave, sizeof slave) != 0)
    {
        return false;
    }

    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    if (posix_spawn_file_actions_init(&actions) != 0 || posix_spawnattr_init(&attr) != 0)
    {
        return false;
    }

    sigset_t empty;
    sigset_t def;
    sigemptyset(&empty);
    sigemptyset(&def);
    sigaddset(&def, SIGPIPE);
    sigaddset(&def, SIGINT);
    sigaddset(&def, SIGQUIT);
    sigaddset(&def, SIGHUP);
    sigaddset(&def, SIGTSTP);
    sigaddset(&def, SIGTTIN);
    sigaddset(&def, SIGTTOU);

    const short flags = POSIX_SPAWN_SETSID | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
    bool ok = posix_spawnattr_setflags(&attr, flags) == 0 && posix_spawnattr_setsigmask(&attr, &empty) == 0 &&
              posix_spawnattr_setsigdefault(&attr, &def) == 0;
    ok = ok && posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, slave, O_RDWR, 0) == 0;
    ok = ok && posix_spawn_file_actions_adddup2(&actions, STDIN_FILENO, STDOUT_FILENO) == 0;
    ok = ok && posix_spawn_file_actions_adddup2(&actions, STDIN_FILENO, STDERR_FILENO) == 0;
    ok = ok && posix_spawn_file_actions_addchdir_np(&actions, cwd) == 0;
    ok = ok && posix_spawn_file_actions_addclosefrom_np(&actions, STDERR_FILENO + 1) == 0;

    std::vector<char*> envp;
    envp.reserve(env.size() + 1);
    for (const std::string& entry : env)
    {
        envp.push_back(const_cast<char*>(entry.c_str()));
    }
    envp.push_back(nullptr);

    char path[PATH_MAX];
    const char* shell = getenv("SHELL");
    const size_t shellLen = shell != nullptr ? strlen(shell) : 0;
    const bool bash = shell != nullptr && shell[0] == '/' && shellLen + 1 <= sizeof path && access(shell, X_OK) == 0 &&
                      shellLen >= 4 && strcmp(shell + shellLen - 4, "bash") == 0;
    snprintf(path, sizeof path, "%s", bash ? shell : "/bin/bash");
    char rc[PATH_MAX];
    rc[0] = '\0';
    const std::string root = releaseDir();
    if (!root.empty())
    {
        const std::string rcPath = root + "/../../../tools/h4ck-shellrc";
        char resolved[PATH_MAX];
        if (realpath(rcPath.c_str(), resolved) != nullptr)
        {
            snprintf(rc, sizeof rc, "%s", resolved);
        }
    }
    char initFlag[] = "--init-file";
    char interactive[] = "-i";
    char* argvFull[] = { path, initFlag, rc, interactive, nullptr };
    char* argvPlain[] = { path, interactive, nullptr };
    char** argv = rc[0] != '\0' ? argvFull : argvPlain;

    pid_t pid = 0;
    if (ok)
    {
        ok = posix_spawn(&pid, path, &actions, &attr, argv, envp.data()) == 0;
    }
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    if (!ok)
    {
        return false;
    }
    *pidOut = static_cast<int>(pid);
    return true;
}

} // namespace h4ck
