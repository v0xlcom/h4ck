#pragma once

#include <h4ck/core/IHarness.h>

#include <string>

// Empty when pid is not a known AI CLI. Otherwise the program name, such as grok.
std::string agentName(int pid);

// The front shell's foreground CLI is written to ~/.local/share/h4ck/agent.json as it runs.
void rememberAgent(int aiPid);

// When no shell is open, start the last saved CLI again in its directory.
void restoreLastAgent(h4ck::IHarness* harness);

// Hooks shell metadata for shells.json and restores all shells on launch.
void installShellPersistence();
