// Which tools and commands the chat-only lock lets through.
#include "chatonly.h"
#include "whole.h"

int main()
{
    int bad = 0;
    int count = 0;
    const auto check = [&](bool got, bool want, const std::string& what) {
        ++count;
        if (got != want)
        {
            ++bad;
            std::printf("FAIL %s: %s\n", want ? "should be allowed" : "should be refused", what.c_str());
        }
    };
    for (const char* line : { "ls -la /tmp", "cat a.txt | grep -n 'x$' | head -5", "cd /home && git status --short", "git -C /x log --oneline -5", "grep -rn \"foo bar$\" src 2>/dev/null",
                              "find . -name '*.md' -mtime -1", "sed -n 10,20p a.txt", "sed -n '5p' a.txt", "sort -rn a | uniq -c", "ls 2>&1 | tail -3", "ls &>/dev/null; pwd",
                              "echo \"$HOME\"", "/usr/bin/ls", "date +%F", "nvidia-smi --query-gpu=name --format=csv", "journalctl -k --since today", "ls\npwd", "rg --pretty x", "echo 'rm -rf x; $(y)'",
                              "echo \"a > b\"", "systemctl --user status pipewire", "git diff HEAD~1 -- a.txt", "echo a#b" })
    {
        check(h4ck::chatonly::looksOnly(line), true, line);
    }
    for (const char* line : { "", " ", "rm a", "touch a", "ls; rm a", "ls && rm a", "ls | tee a", "ls\nrm a", "echo x > a", "echo x >> a", "echo x >a", "echo x &> a", "echo x >| a", "echo x >&a",
                              "echo x > /dev/nullx", "echo x > /dev/null/../../tmp/a", "echo x 2>a", "cat <<X > a", "echo $(rm a)", "echo `rm a`", "echo \"$(rm a)\"", "echo \"`rm a`\"", "find . -delete", "find . -exec rm {} +",
                              "find . -{delete,x}", "find . \"-del\"'ete'", "find . $X", "ls # it's\nrm x # '", "X=1 ls", "env rm a", "xargs rm", "sed -i s/a/b/ a", "sed -n 'w a' b", "sed -n 1p a -i", "sort -o a b", "sort -ro a b",
                              "sort --outp=a b", "uniq a b", "git commit -m x", "git -c core.pager=x log", "git push", "git diff --output=a", "git checkout .", "git grep -Ovi x", "git", "awk '{print > \"a\"}' b", "python3 -c 'x'",
                              "bash -c 'rm a'", "rg --pre x y", "date -s 1", "nvidia-smi -r", "journalctl --rotate", "systemctl stop x", "(rm a)", "{ rm a; }", "! rm a", "if true; then rm a; fi", "\\rm a", "'rm' a", "r\"m\" a", "l\\\ns; rm a",
                              "curl -o a http://x", "tree -o a", "eval rm", "ls & rm a", "ls || rm a", "diff <(rm a) b", "echo \"${x:=$(rm a)}\"", "make", "/tmp/ls" })
    {
        check(h4ck::chatonly::looksOnly(line), false, line);
    }
    for (const char* tool : { "Read", "Grep", "WebSearch", "read_file", "list_dir", "view_image", "mcp__h4ck-mcp__session_screen", "h4ck-mcp__app_status", "mcp__x__getStatus", "mcp__t4lk_mcp__app_notes", "Agent" })
    {
        check(h4ck::chatonly::allowed(tool, ""), true, tool);
    }
    for (const char* tool : { "Edit", "Write", "MultiEdit", "NotebookEdit", "apply_patch", "search_replace", "hashline_edit", "edit", "write", "patch", "execute", "spawn_subagent", "spawn_agent", "mcp__h4ck-mcp__session_write", "mcp__h4ck-mcp__app_quit",
                              "mcp__x__get_or_create", "mcp__x__setStatus", "mcp__x__frobnicate", "ExitPlanMode", "Monitor", "SomethingNew", "" })
    {
        check(h4ck::chatonly::allowed(tool, ""), false, tool);
    }
    for (const char* prompt : { "Read the log", "Say why", "Lies das Log", "Lie\xC3\x9F das", "Lese das", "Lesen Sie das", "Sag mir warum", "Sage es", "Sagen Sie mir", "Bitte lies es", "Vorlesen" })
    {
        check(h4ck::beginningOf(prompt).chatOnly, true, prompt);
    }
    for (const char* prompt : { "Fix it", "Tell me why and fix it", "Erz\xC3\xA4hl mir und repariere es", "Sprich weiter", "Create a file", "Erstelle eine Datei", "Do not write", "Write a file", "Please write it", "Schreib eine Datei",
                                "Schreibe es", "Schreiben Sie es", "Bitte schreib es", "" })
    {
        check(h4ck::beginningOf(prompt).chatOnly, false, prompt);
    }
    std::printf("%d checks, %d failed\n", count, bad);
    return bad != 0;
}
