#include "state.h"

#include <cstdio>
#include <cstring>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/pidfd.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <algorithm>
#include <chrono>
#include <thread>

namespace h4ck
{
namespace
{

Harness g_harness;

void copyOut(char* dst, int cap, const std::string& src)
{
    if (dst == nullptr || cap <= 0)
    {
        return;
    }
    const size_t n = std::min(src.size(), static_cast<size_t>(cap - 1));
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

Space* findSpace(Harness& state, const std::string& name)
{
    for (Space& space : state.spaces)
    {
        if (space.name == name)
        {
            return &space;
        }
    }
    return nullptr;
}

void watchMaster(Harness& state, Session& session)
{
    epoll_event event{};
    event.data.fd = session.master;
    event.events = EPOLLIN;
    if (!session.writeQueue.empty())
    {
        event.events |= EPOLLOUT;
    }
    epoll_ctl(state.epfd, EPOLL_CTL_MOD, session.master, &event);
}

void flushWrites(Harness& state, Session& session)
{
    while (!session.writeQueue.empty())
    {
        const ssize_t n = ::write(session.master, session.writeQueue.data(), session.writeQueue.size());
        if (n < 0)
        {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                break;
            }
            session.writeQueue.clear();
            break;
        }
        session.writeQueue.erase(session.writeQueue.begin(), session.writeQueue.begin() + n);
    }
    watchMaster(state, session);
}

void readMaster(Session& session)
{
    char buffer[65536];
    while (true)
    {
        const ssize_t n = ::read(session.master, buffer, sizeof buffer);
        if (n > 0)
        {
            if (session.holdReads)
            {
                session.heldInput.insert(session.heldInput.end(), buffer, buffer + n);
                continue;
            }
            vterm_input_write(session.vt, buffer, static_cast<size_t>(n));
            noteVisibleOutput(session);
            continue;
        }
        break;
    }
}

void reap(Harness& state, Session& session)
{
    if (!session.alive)
    {
        return;
    }
    int status = 0;
    if (waitpid(session.pid, &status, WNOHANG) == 0)
    {
        return;
    }
    session.alive = false;
    if (WIFEXITED(status))
    {
        session.exitCode = WEXITSTATUS(status);
    }
    else if (WIFSIGNALED(status))
    {
        session.exitCode = 128 + WTERMSIG(status);
    }
    epoll_ctl(state.epfd, EPOLL_CTL_DEL, session.pidfd, nullptr);
    epoll_ctl(state.epfd, EPOLL_CTL_DEL, session.master, nullptr);
    close(session.pidfd);
    close(session.master);
    session.pidfd = -1;
    session.master = -1;
}

void closeSession(Harness& state, int id)
{
    const auto it = state.sessions.find(id);
    if (it == state.sessions.end())
    {
        return;
    }
    Session& session = *it->second;
    if (session.alive)
    {
        kill(-session.pid, SIGHUP);
        for (int i = 0; i < 20 && session.alive; ++i)
        {
            pollfd pfd{ session.pidfd, POLLIN, 0 };
            if (poll(&pfd, 1, 100) > 0)
            {
                reap(state, session);
            }
        }
        if (session.alive)
        {
            kill(-session.pid, SIGKILL);
            waitpid(session.pid, nullptr, 0);
            session.alive = false;
            session.exitCode = 128 + SIGKILL;
            epoll_ctl(state.epfd, EPOLL_CTL_DEL, session.pidfd, nullptr);
            epoll_ctl(state.epfd, EPOLL_CTL_DEL, session.master, nullptr);
            close(session.pidfd);
            close(session.master);
            session.pidfd = -1;
            session.master = -1;
        }
    }
    freeScreen(session);
    state.sessions.erase(it);
    state.sessionOrder.erase(std::remove(state.sessionOrder.begin(), state.sessionOrder.end(), id), state.sessionOrder.end());
    if (state.selectedSession == id)
    {
        state.selectedSession = state.sessionOrder.empty() ? -1 : state.sessionOrder.back();
    }
}

Session* findSession(Harness& state, int id)
{
    const auto it = state.sessions.find(id);
    return it == state.sessions.end() ? nullptr : it->second.get();
}

uint32_t packColor(const VTermColor& color, bool foreground)
{
    if (foreground && VTERM_COLOR_IS_DEFAULT_FG(&color))
    {
        return 0xFFFFFFu;
    }
    if (!foreground && VTERM_COLOR_IS_DEFAULT_BG(&color))
    {
        return 0x3F3F3Fu;
    }
    if (!VTERM_COLOR_IS_RGB(&color))
    {
        return foreground ? 0xFFFFFFu : 0x3F3F3Fu;
    }
    return (uint32_t)color.rgb.red << 16 | (uint32_t)color.rgb.green << 8 | (uint32_t)color.rgb.blue;
}

Cell blankCell()
{
    Cell cell{};
    cell.fg = 0xFFFFFFu;
    cell.bg = 0x3F3F3Fu;
    return cell;
}

Cell packCell(Session& session, const VTermScreenCell& cell, bool cursor)
{
    VTermColor fg = cell.fg;
    VTermColor bg = cell.bg;
    if (session.screen != nullptr)
    {
        vterm_screen_convert_color_to_rgb(session.screen, &fg);
        vterm_screen_convert_color_to_rgb(session.screen, &bg);
    }
    Cell packed = blankCell();
    packed.codepoint = cell.chars[0];
    packed.fg = packColor(fg, true);
    packed.bg = packColor(bg, false);
    uint32_t flags = 0;
    if (cell.attrs.bold)
    {
        flags |= 1u;
    }
    if (cell.attrs.underline)
    {
        flags |= 2u;
    }
    if (cell.attrs.reverse)
    {
        flags |= 4u;
    }
    if (cursor)
    {
        flags |= 8u;
    }
    if (cell.width > 1)
    {
        flags |= 16u;
    }
    if (cell.attrs.italic)
    {
        flags |= 32u;
    }
    if (cell.attrs.strike)
    {
        flags |= 64u;
    }
    packed.flags = flags;
    return packed;
}

void fillCells(Session& session, int row, Cell* dst, int cols)
{
    const int n = std::min(cols, session.cols);
    for (int col = 0; col < n; ++col)
    {
        VTermPos pos{ row, col };
        VTermScreenCell cell{};
        vterm_screen_get_cell(session.screen, pos, &cell);
        const bool cursor = session.cursorVisible && session.cursorRow == row && session.cursorCol == col;
        dst[col] = packCell(session, cell, cursor);
    }
}

void run(Harness& state, Cmd& cmd)
{
    switch (cmd.op)
    {
        case Op::CreateSpace:
        {
            if (cmd.text.empty() || findSpace(state, cmd.text) != nullptr)
            {
                break;
            }
            struct stat info
            {
            };
            if (stat(cmd.text2.c_str(), &info) != 0 || !S_ISDIR(info.st_mode))
            {
                break;
            }
            state.spaces.push_back(Space{ cmd.text, cmd.text2 });
            if (state.selected.empty())
            {
                state.selected = cmd.text;
            }
            cmd.ok = true;
            break;
        }
        case Op::RenameSpace:
        {
            Space* space = findSpace(state, cmd.text);
            if (space == nullptr || cmd.text2.empty() || findSpace(state, cmd.text2) != nullptr)
            {
                break;
            }
            if (state.selected == space->name)
            {
                state.selected = cmd.text2;
            }
            space->name = cmd.text2;
            cmd.ok = true;
            break;
        }
        case Op::RemoveSpace:
        {
            const auto it = std::find_if(state.spaces.begin(), state.spaces.end(), [&](const Space& space) {
                return space.name == cmd.text;
            });
            if (it == state.spaces.end())
            {
                break;
            }
            state.spaces.erase(it);
            if (state.selected == cmd.text)
            {
                state.selected = state.spaces.empty() ? std::string() : state.spaces.front().name;
            }
            cmd.ok = true;
            break;
        }
        case Op::SelectSpace:
        {
            if (findSpace(state, cmd.text) == nullptr)
            {
                break;
            }
            state.selected = cmd.text;
            cmd.ok = saveSpacesFile();
            break;
        }
        case Op::SpaceCount:
            cmd.result = static_cast<int>(state.spaces.size());
            cmd.ok = true;
            break;
        case Op::SpaceAt:
        {
            if (cmd.a < 0 || cmd.a >= static_cast<int>(state.spaces.size()))
            {
                break;
            }
            copyOut(cmd.out, cmd.outCap, state.spaces[static_cast<size_t>(cmd.a)].name);
            copyOut(cmd.out2, cmd.out2Cap, state.spaces[static_cast<size_t>(cmd.a)].folder);
            cmd.ok = true;
            break;
        }
        case Op::SelectedSpace:
        {
            copyOut(cmd.out, cmd.outCap, state.selected);
            const int room = cmd.outCap > 0 ? cmd.outCap - 1 : 0;
            cmd.result = static_cast<int>(std::min(state.selected.size(), static_cast<size_t>(std::max(room, 0))));
            cmd.ok = cmd.out != nullptr && cmd.outCap > 0;
            break;
        }
        case Op::Spawn:
        {
            const std::string name = cmd.text.empty() ? state.selected : cmd.text;
            Space* space = findSpace(state, name);
            if (space == nullptr)
            {
                cmd.result = -1;
                break;
            }
            const int master = openMaster(24, 80);
            if (master < 0)
            {
                cmd.result = -1;
                break;
            }
            const int id = state.nextSession++;
            const std::vector<std::string> env = buildEnv(space->name, id);
            const char* cwd = space->folder.c_str();
            struct stat folderInfo{};
            if (!cmd.text2.empty() && ::stat(cmd.text2.c_str(), &folderInfo) == 0 && S_ISDIR(folderInfo.st_mode))
            {
                cwd = cmd.text2.c_str();
            }
            int pid = 0;
            if (!spawnShell(master, cwd, env, &pid))
            {
                close(master);
                cmd.result = -1;
                break;
            }
            const int pidfd = pidfd_open(pid, 0);
            if (pidfd < 0)
            {
                kill(pid, SIGKILL);
                close(master);
                cmd.result = -1;
                break;
            }
            auto held = std::make_unique<Session>();
            Session& session = *held;
            session.id = id;
            session.space = space->name;
            session.master = master;
            session.pidfd = pidfd;
            session.pid = pid;
            session.alive = true;
            session.holdReads = cmd.a != 0;
            setupScreen(session);
            epoll_event masterEvent{};
            masterEvent.data.fd = master;
            masterEvent.events = EPOLLIN;
            epoll_event pidEvent{};
            pidEvent.data.fd = pidfd;
            pidEvent.events = EPOLLIN;
            epoll_ctl(state.epfd, EPOLL_CTL_ADD, master, &masterEvent);
            epoll_ctl(state.epfd, EPOLL_CTL_ADD, pidfd, &pidEvent);
            state.sessions.emplace(id, std::move(held));
            state.sessionOrder.push_back(id);
            state.selectedSession = id;
            cmd.result = id;
            cmd.ok = true;
            break;
        }
        case Op::Cwd:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr || session->pid <= 0 || cmd.out == nullptr || cmd.outCap <= 1)
            {
                break;
            }
            char link[64];
            std::snprintf(link, sizeof link, "/proc/%d/cwd", session->pid);
            char path[4096];
            const ssize_t n = ::readlink(link, path, sizeof path - 1);
            if (n < 0)
            {
                break;
            }
            path[n] = '\0';
            copyOut(cmd.out, cmd.outCap, path);
            cmd.result = static_cast<int>(std::strlen(cmd.out));
            cmd.ok = true;
            break;
        }
        case Op::Cursor:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr)
            {
                break;
            }
            if (cmd.idOut != nullptr)
            {
                *cmd.idOut = session->cursorRow;
            }
            if (cmd.aliveOut != nullptr)
            {
                *cmd.aliveOut = session->cursorCol;
            }
            if (cmd.exitOut != nullptr)
            {
                *cmd.exitOut = session->cursorVisible ? 1 : 0;
            }
            cmd.ok = true;
            cmd.result = 1;
            break;
        }
        case Op::Pulse:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr)
            {
                break;
            }
            if (cmd.idOut != nullptr)
            {
                *cmd.idOut = session->pid;
            }
            cmd.result = session->outputClock;
            cmd.ok = true;
            break;
        }
        case Op::Close:
        {
            if (findSession(state, cmd.session) == nullptr)
            {
                break;
            }
            closeSession(state, cmd.session);
            cmd.ok = true;
            break;
        }
        case Op::Write:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr || !session->alive)
            {
                break;
            }
            touchInput(*session);
            session->writeQueue.insert(session->writeQueue.end(), cmd.text.begin(), cmd.text.end());
            flushWrites(state, *session);
            cmd.ok = true;
            break;
        }
        case Op::Resize:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr || cmd.a < 1 || cmd.b < 1)
            {
                break;
            }
            touchInput(*session);
            session->rows = cmd.a;
            session->cols = cmd.b;
            session->resizing = true;
            vterm_set_size(session->vt, session->rows, session->cols);
            session->resizing = false;
            session->resizeQuietUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(800);
            noteVisibleOutput(*session);
            session->dirty.assign(static_cast<size_t>(session->rows), 1);
            winsize size{};
            size.ws_row = static_cast<unsigned short>(session->rows);
            size.ws_col = static_cast<unsigned short>(session->cols);
            ioctl(session->master, TIOCSWINSZ, &size);
            cmd.ok = true;
            break;
        }
        case Op::Key:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr)
            {
                break;
            }
            touchInput(*session);
            vterm_keyboard_key(session->vt, static_cast<VTermKey>(cmd.a), static_cast<VTermModifier>(cmd.b));
            flushWrites(state, *session);
            cmd.ok = true;
            break;
        }
        case Op::Char:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr)
            {
                break;
            }
            touchInput(*session);
            vterm_keyboard_unichar(session->vt, cmd.codepoint, static_cast<VTermModifier>(cmd.a));
            flushWrites(state, *session);
            cmd.ok = true;
            break;
        }
        case Op::Screen:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr)
            {
                break;
            }
            std::string text = screenText(*session);
            if (cmd.outCap > 1 && static_cast<int>(text.size()) + 1 > cmd.outCap)
            {
                text.erase(0, text.size() - static_cast<size_t>(cmd.outCap - 1));
            }
            copyOut(cmd.out, cmd.outCap, text);
            cmd.ok = true;
            break;
        }
        case Op::Recent:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr)
            {
                break;
            }
            copyOut(cmd.out, cmd.outCap, session->recentOutput);
            cmd.ok = true;
            break;
        }
        case Op::Dirty:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr || cmd.rows == nullptr)
            {
                break;
            }
            int count = 0;
            for (int row = 0; row < static_cast<int>(session->dirty.size()) && count < cmd.outCap; ++row)
            {
                if (session->dirty[static_cast<size_t>(row)] != 0)
                {
                    cmd.rows[count++] = row;
                    session->dirty[static_cast<size_t>(row)] = 0;
                }
            }
            cmd.result = count;
            cmd.ok = true;
            break;
        }
        case Op::PeekDirty:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr || cmd.rows == nullptr)
            {
                break;
            }
            int count = 0;
            for (int row = 0; row < static_cast<int>(session->dirty.size()) && count < cmd.outCap; ++row)
            {
                if (session->dirty[static_cast<size_t>(row)] != 0)
                {
                    cmd.rows[count++] = row;
                }
            }
            cmd.result = count;
            cmd.ok = true;
            break;
        }
        case Op::Row:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr || cmd.cells == nullptr || cmd.a < 0 || cmd.a >= session->rows)
            {
                break;
            }
            const int n = std::min(cmd.b, session->cols);
            fillCells(*session, cmd.a, cmd.cells, n);
            cmd.result = n;
            cmd.ok = true;
            break;
        }
        case Op::Span:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr || cmd.cells == nullptr || cmd.a < 0 || cmd.b < 1 || cmd.outCap < 1)
            {
                break;
            }
            int written = 0;
            for (int row = 0; row < cmd.b && cmd.a + row < session->rows; ++row)
            {
                fillCells(*session, cmd.a + row, cmd.cells + static_cast<size_t>(written) * cmd.outCap, cmd.outCap);
                ++written;
            }
            cmd.result = written;
            cmd.ok = written > 0;
            break;
        }
        case Op::SessionCount:
            cmd.result = static_cast<int>(state.sessionOrder.size());
            cmd.ok = true;
            break;
        case Op::SessionAt:
        {
            if (cmd.a < 0 || cmd.a >= static_cast<int>(state.sessionOrder.size()) || cmd.idOut == nullptr)
            {
                break;
            }
            Session* session = findSession(state, state.sessionOrder[static_cast<size_t>(cmd.a)]);
            if (session == nullptr)
            {
                break;
            }
            *cmd.idOut = session->id;
            copyOut(cmd.out, cmd.outCap, session->space);
            if (cmd.aliveOut != nullptr)
            {
                *cmd.aliveOut = session->alive ? 1 : 0;
            }
            if (cmd.exitOut != nullptr)
            {
                *cmd.exitOut = session->exitCode;
            }
            cmd.ok = true;
            break;
        }
        case Op::SelectSession:
        {
            if (findSession(state, cmd.session) == nullptr)
            {
                break;
            }
            state.selectedSession = cmd.session;
            cmd.ok = true;
            break;
        }
        case Op::Selected:
            cmd.result = state.selectedSession;
            cmd.ok = true;
            break;
        case Op::Scrollback:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr)
            {
                break;
            }
            std::string text;
            for (const std::vector<VTermScreenCell>& line : session->scrollback)
            {
                for (const VTermScreenCell& cell : line)
                {
                    const uint32_t cp = cell.chars[0];
                    if (cp >= 32 && cp < 127)
                    {
                        text.push_back(static_cast<char>(cp));
                    }
                }
                text.push_back('\n');
            }
            copyOut(cmd.out, cmd.outCap, text);
            cmd.ok = true;
            break;
        }
        case Op::Mouse:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr || session->vt == nullptr)
            {
                break;
            }
            int row = cmd.a;
            int col = cmd.b;
            if (row < 0)
            {
                row = 0;
            }
            if (col < 0)
            {
                col = 0;
            }
            if (session->rows > 0 && row >= session->rows)
            {
                row = session->rows - 1;
            }
            if (session->cols > 0 && col >= session->cols)
            {
                col = session->cols - 1;
            }
            const int button = static_cast<int>(cmd.codepoint & 0xffu);
            const auto mods = static_cast<VTermModifier>((cmd.codepoint >> 8) & 0xffu);
            touchInput(*session);
            const size_t before = session->writeQueue.size();
            vterm_mouse_move(session->vt, row, col, mods);
            if (button > 0)
            {
                vterm_mouse_button(session->vt, button, true, mods);
            }
            const bool delivered = session->writeQueue.size() > before;
            flushWrites(state, *session);
            cmd.result = delivered ? 1 : 0;
            cmd.ok = true;
            break;
        }
        case Op::Viewport:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr || session->screen == nullptr)
            {
                break;
            }
            const int history = static_cast<int>(session->scrollback.size());
            cmd.result = history;
            const int rows = cmd.b;
            const int cols = cmd.outCap;
            if (cmd.cells == nullptr || rows < 1 || cols < 1)
            {
                cmd.ok = true;
                break;
            }
            int linesUp = cmd.a;
            if (linesUp < 0)
            {
                linesUp = 0;
            }
            if (linesUp > history)
            {
                linesUp = history;
            }
            const int top = history - linesUp;
            for (int y = 0; y < rows; ++y)
            {
                Cell* dst = cmd.cells + static_cast<size_t>(y) * static_cast<size_t>(cols);
                const int index = top + y;
                if (index < 0 || index >= history + session->rows)
                {
                    for (int x = 0; x < cols; ++x)
                    {
                        dst[x] = blankCell();
                    }
                    continue;
                }
                if (index < history)
                {
                    auto line = session->scrollback.begin();
                    std::advance(line, index);
                    for (int x = 0; x < cols; ++x)
                    {
                        if (x < static_cast<int>(line->size()))
                        {
                            dst[x] = packCell(*session, (*line)[static_cast<size_t>(x)], false);
                        }
                        else
                        {
                            dst[x] = blankCell();
                        }
                    }
                    continue;
                }
                const int live = index - history;
                const int n = std::min(cols, session->cols);
                fillCells(*session, live, dst, n);
                for (int x = n; x < cols; ++x)
                {
                    dst[x] = blankCell();
                }
            }
            cmd.ok = true;
            break;
        }
        case Op::ViewState:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr)
            {
                break;
            }
            cmd.line0 = session->scrollbackDropped;
            cmd.a = session->altScreen ? 1 : 0;
            cmd.result = static_cast<int>(session->scrollback.size());
            cmd.ok = true;
            break;
        }
        case Op::Selection:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr)
            {
                break;
            }
            const std::string text = selectionText(*session, cmd.line0, cmd.a, cmd.line1, cmd.b);
            copyOut(cmd.out, cmd.outCap, text);
            cmd.result = static_cast<int>(text.size());
            cmd.ok = true;
            break;
        }
        case Op::InputMark:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr)
            {
                break;
            }
            int toStart = 0;
            int length = 0;
            cmd.result = inputMark(*session, cmd.line0, cmd.a, cmd.line1, cmd.b, cmd.codepoint != 0, toStart, length) ? 1 : 0;
            cmd.outCap = toStart;
            cmd.out2Cap = length;
            cmd.ok = true;
            break;
        }
        case Op::Paste:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr || !session->alive || session->vt == nullptr)
            {
                break;
            }
            touchInput(*session);
            const std::string bytes = pasteBytes(cmd.text);
            if (!bytes.empty())
            {
                vterm_keyboard_start_paste(session->vt);
                session->writeQueue.insert(session->writeQueue.end(), bytes.begin(), bytes.end());
                vterm_keyboard_end_paste(session->vt);
                flushWrites(state, *session);
            }
            cmd.ok = true;
            break;
        }
        case Op::InputAge:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr)
            {
                break;
            }
            const auto now = std::chrono::steady_clock::now();
            if (session->lastInput.time_since_epoch().count() == 0)
            {
                cmd.result = -1;
            }
            else
            {
                cmd.result = static_cast<int>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - session->lastInput).count());
            }
            cmd.ok = true;
            break;
        }
        case Op::Transcript:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr || cmd.out == nullptr || cmd.outCap <= 0)
            {
                break;
            }
            const std::string text = sessionTranscript(*session, cmd.a > 0 ? cmd.a : 2000);
            const size_t n = std::min(text.size(), static_cast<size_t>(cmd.outCap - 1));
            std::memcpy(cmd.out, text.data(), n);
            cmd.out[n] = '\0';
            cmd.result = static_cast<int>(n);
            cmd.ok = true;
            break;
        }
        case Op::Prime:
        {
            Session* session = findSession(state, cmd.session);
            if (session == nullptr || session->vt == nullptr)
            {
                break;
            }
            constexpr size_t kPrimeCap = 512u * 1024u;
            if (cmd.text.size() > 0)
            {
                const size_t n = std::min(cmd.text.size(), kPrimeCap);
                vterm_input_write(session->vt, cmd.text.data(), n);
            }
            if (!session->heldInput.empty())
            {
                vterm_input_write(session->vt, session->heldInput.data(), session->heldInput.size());
                session->heldInput.clear();
            }
            vterm_input_write(session->vt, "\r\n", 2);
            session->holdReads = false;
            noteVisibleOutput(*session);
            session->dirty.assign(static_cast<size_t>(session->rows), 1);
            cmd.result = 1;
            cmd.ok = true;
            break;
        }
        case Op::SaveShells:
        {
            cmd.ok = saveShellsFile(state);
            cmd.result = cmd.ok ? static_cast<int>(state.sessionOrder.size()) : -1;
            break;
        }
        case Op::Save:
            cmd.ok = saveSpacesFile();
            break;
        case Op::Load:
            cmd.ok = loadSpacesFile();
            break;
    }
}

void drain(Harness& state)
{
    while (true)
    {
        Cmd* cmd = nullptr;
        {
            std::lock_guard<std::mutex> lock(state.mu);
            if (state.queue.empty())
            {
                break;
            }
            cmd = state.queue.front();
            state.queue.pop_front();
        }
        run(state, *cmd);
        {
            std::lock_guard<std::mutex> lock(state.mu);
            cmd->done = true;
            state.cv.notify_all();
        }
    }
}

void onFd(Harness& state, int fd)
{
    if (fd == state.eventFd)
    {
        uint64_t value = 0;
        while (::read(state.eventFd, &value, sizeof value) > 0)
        {
        }
        drain(state);
        return;
    }
    for (auto& entry : state.sessions)
    {
        Session& session = *entry.second;
        if (fd == session.master)
        {
            readMaster(session);
            flushWrites(state, session);
            return;
        }
        if (fd == session.pidfd)
        {
            reap(state, session);
            return;
        }
    }
}

void loop()
{
    Harness& state = g_harness;
    while (!state.stop.load())
    {
        epoll_event events[16];
        const int count = epoll_wait(state.epfd, events, 16, 200);
        for (int i = 0; i < count; ++i)
        {
            onFd(state, events[i].data.fd);
        }
        drain(state);
    }
    std::vector<int> ids;
    for (const auto& entry : state.sessions)
    {
        ids.push_back(entry.first);
    }
    for (int id : ids)
    {
        closeSession(state, id);
    }
}

} // namespace

Harness& harness()
{
    return g_harness;
}

void ensureStarted()
{
    std::lock_guard<std::mutex> lock(g_harness.startMu);
    if (g_harness.started.load())
    {
        return;
    }
    loadSpacesFile();
    g_harness.eventFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    g_harness.epfd = epoll_create1(EPOLL_CLOEXEC);
    epoll_event event{};
    event.data.fd = g_harness.eventFd;
    event.events = EPOLLIN;
    epoll_ctl(g_harness.epfd, EPOLL_CTL_ADD, g_harness.eventFd, &event);
    g_harness.stop.store(false);
    g_harness.io = std::thread(loop);
    g_harness.started.store(true);
    startSocket();
}

void shutdownHarness()
{
    std::lock_guard<std::mutex> lock(g_harness.startMu);
    if (!g_harness.started.load())
    {
        return;
    }
    stopSocket();
    g_harness.stop.store(true);
    const uint64_t one = 1;
    ::write(g_harness.eventFd, &one, sizeof one);
    if (g_harness.io.joinable())
    {
        g_harness.io.join();
    }
    close(g_harness.eventFd);
    close(g_harness.epfd);
    g_harness.eventFd = -1;
    g_harness.epfd = -1;
    g_harness.started.store(false);
}

bool waitMatch(int session, const char* needle, int millis)
{
    if (needle == nullptr || needle[0] == '\0' || millis < 0)
    {
        return false;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(millis);
    char screen[8192];
    char recent[8192];
    while (true)
    {
        screen[0] = '\0';
        recent[0] = '\0';
        Cmd screenCmd{ Op::Screen };
        screenCmd.session = session;
        screenCmd.out = screen;
        screenCmd.outCap = static_cast<int>(sizeof screen);
        submit(screenCmd);
        Cmd recentCmd{ Op::Recent };
        recentCmd.session = session;
        recentCmd.out = recent;
        recentCmd.outCap = static_cast<int>(sizeof recent);
        submit(recentCmd);
        if (!screenCmd.ok && !recentCmd.ok)
        {
            return false;
        }
        if (std::strstr(screen, needle) != nullptr || std::strstr(recent, needle) != nullptr)
        {
            return true;
        }
        if (std::chrono::steady_clock::now() >= deadline)
        {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

bool waitExit(int session, int millis, int* exitCode)
{
    if (millis < 0)
    {
        return false;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(millis);
    while (true)
    {
        Cmd count{ Op::SessionCount };
        const int n = submit(count);
        bool found = false;
        for (int i = 0; i < n; ++i)
        {
            int id = -1;
            int alive = 1;
            int code = -1;
            char space[8];
            Cmd at{ Op::SessionAt };
            at.a = i;
            at.idOut = &id;
            at.aliveOut = &alive;
            at.exitOut = &code;
            at.out = space;
            at.outCap = static_cast<int>(sizeof space);
            submit(at);
            if (!at.ok || id != session)
            {
                continue;
            }
            found = true;
            if (alive == 0)
            {
                if (exitCode != nullptr)
                {
                    *exitCode = code;
                }
                return true;
            }
        }
        if (!found || std::chrono::steady_clock::now() >= deadline)
        {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

int submit(Cmd& cmd)
{
    ensureStarted();
    {
        std::lock_guard<std::mutex> lock(g_harness.mu);
        g_harness.queue.push_back(&cmd);
    }
    const uint64_t one = 1;
    ::write(g_harness.eventFd, &one, sizeof one);
    std::unique_lock<std::mutex> lock(g_harness.mu);
    g_harness.cv.wait(lock, [&] { return cmd.done; });
    return cmd.result;
}

} // namespace h4ck
