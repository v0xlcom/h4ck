#include "state.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iterator>

#include <termios.h>

namespace h4ck
{
namespace
{

Session* fromUser(void* user)
{
    return static_cast<Session*>(user);
}

int onDamage(VTermRect rect, void* user)
{
    Session* session = fromUser(user);
    if (rect.start_row < 0)
    {
        rect.start_row = 0;
    }
    if (rect.end_row > session->rows)
    {
        rect.end_row = session->rows;
    }
    for (int row = rect.start_row; row < rect.end_row; ++row)
    {
        if (row >= 0 && row < static_cast<int>(session->dirty.size()))
        {
            session->dirty[static_cast<size_t>(row)] = 1;
        }
    }
    return 1;
}

int onMoveRect(VTermRect, VTermRect, void*)
{
    // 0 marks the destination rows dirty. 1 would mean the pixels were already moved.
    return 0;
}

int onMoveCursor(VTermPos pos, VTermPos old, int visible, void* user)
{
    Session* session = fromUser(user);
    const int previous = session->cursorRow;
    session->cursorRow = pos.row;
    session->cursorCol = pos.col;
    session->cursorVisible = visible;
    const int rows[] = { previous, old.row, pos.row };
    for (int row : rows)
    {
        if (row >= 0 && row < static_cast<int>(session->dirty.size()))
        {
            session->dirty[static_cast<size_t>(row)] = 1;
        }
    }
    return 1;
}

int onProp(VTermProp prop, VTermValue* value, void* user)
{
    // Showing or hiding the cursor does not move it, so onMoveCursor is not called.
    if (prop == VTERM_PROP_CURSORVISIBLE)
    {
        Session* session = fromUser(user);
        session->cursorVisible = value->boolean;
        const int row = session->cursorRow;
        if (row >= 0 && row < static_cast<int>(session->dirty.size()))
        {
            session->dirty[static_cast<size_t>(row)] = 1;
        }
    }
    if (prop == VTERM_PROP_ALTSCREEN)
    {
        fromUser(user)->altScreen = value->boolean != 0;
    }
    return 1;
}

int onBell(void*)
{
    return 1;
}

int onResize(int, int, void*)
{
    return 1;
}

int onPushLine(int cols, const VTermScreenCell* cells, void* user)
{
    Session* session = fromUser(user);
    // libvterm has already moved its line info up, so row 0 describes the line after this one.
    const VTermLineInfo* next =
        session->resizing ? nullptr : vterm_state_get_lineinfo(vterm_obtain_state(session->vt), 0);
    session->scrollbackWrap.push_back(next != nullptr && next->continuation ? 1 : 0);
    if (session->scrollback.size() >= 2000)
    {
        session->scrollbackWrap.pop_front();
        ++session->scrollbackDropped;
        session->scrollback.splice(session->scrollback.end(), session->scrollback, session->scrollback.begin());
        std::vector<VTermScreenCell>& line = session->scrollback.back();
        if (static_cast<int>(line.capacity()) < cols)
        {
            line.reserve(static_cast<size_t>(cols));
        }
        line.assign(cells, cells + cols);
        return 1;
    }
    session->scrollback.emplace_back(cells, cells + cols);
    return 1;
}

int onPopLine(int cols, VTermScreenCell* cells, void* user)
{
    Session* session = fromUser(user);
    if (session->scrollback.empty())
    {
        return 0;
    }
    const std::vector<VTermScreenCell>& line = session->scrollback.back();
    const int n = cols < static_cast<int>(line.size()) ? cols : static_cast<int>(line.size());
    std::memcpy(cells, line.data(), static_cast<size_t>(n) * sizeof(VTermScreenCell));
    // libvterm walks a popped row by cell.width. A zero-padded cell never advances.
    for (int i = 0; i < n; ++i)
    {
        if (cells[i].width < 1)
        {
            cells[i].width = 1;
        }
    }
    if (n < cols)
    {
        VTermScreenCell blank{};
        blank.width = 1;
        for (int i = n; i < cols; ++i)
        {
            cells[i] = blank;
        }
    }
    session->scrollback.pop_back();
    if (!session->scrollbackWrap.empty())
    {
        session->scrollbackWrap.pop_back();
    }
    return 1;
}

int onClear(void* user)
{
    Session* session = fromUser(user);
    session->scrollbackDropped += static_cast<int64_t>(session->scrollback.size());
    session->scrollback.clear();
    session->scrollbackWrap.clear();
    return 1;
}

void onOutput(const char* bytes, size_t length, void* user)
{
    noteOutput(*fromUser(user), bytes, length);
}

} // namespace

void touchInput(Session& session)
{
    session.lastInput = std::chrono::steady_clock::now();
}

void noteOutput(Session& session, const char* bytes, size_t length)
{
    session.recentOutput.append(bytes, length);
    if (session.recentOutput.size() > 512)
    {
        session.recentOutput.erase(0, session.recentOutput.size() - 512);
    }
    session.writeQueue.insert(session.writeQueue.end(), bytes, bytes + length);
}

void applyTerminalColors(Session& session)
{
    // GNOME Terminal on this desktop: Mint-L-Dark-Teal fg/bg, profile Tango palette, bold is bright.
    static const unsigned char kPalette[16][3] = {
        { 0x2E, 0x34, 0x36 }, { 0xCC, 0x00, 0x00 }, { 0x4E, 0x9A, 0x06 }, { 0xC4, 0xA0, 0x00 },
        { 0x34, 0x65, 0xA4 }, { 0x75, 0x50, 0x7B }, { 0x06, 0x98, 0x9A }, { 0xD3, 0xD7, 0xCF },
        { 0x55, 0x57, 0x53 }, { 0xEF, 0x29, 0x29 }, { 0x8A, 0xE2, 0x34 }, { 0xFC, 0xE9, 0x4F },
        { 0x72, 0x9F, 0xCF }, { 0xAD, 0x7F, 0xA8 }, { 0x34, 0xE2, 0xE2 }, { 0xEE, 0xEE, 0xEC },
    };
    VTermState* state = vterm_obtain_state(session.vt);
    for (int i = 0; i < 16; ++i)
    {
        VTermColor color;
        vterm_color_rgb(&color, kPalette[i][0], kPalette[i][1], kPalette[i][2]);
        vterm_state_set_palette_color(state, i, &color);
    }
    vterm_state_set_bold_highbright(state, 1);
    VTermColor fg;
    VTermColor bg;
    vterm_color_rgb(&fg, 0xFF, 0xFF, 0xFF);
    vterm_color_rgb(&bg, 0x3F, 0x3F, 0x3F);
    vterm_screen_set_default_colors(session.screen, &fg, &bg);
}

void setupScreen(Session& session)
{
    session.dirty.assign(static_cast<size_t>(session.rows), 0);
    session.vt = vterm_new(session.rows, session.cols);
    vterm_set_utf8(session.vt, 1);
    session.screen = vterm_obtain_screen(session.vt);
    session.callbacks.damage = onDamage;
    session.callbacks.moverect = onMoveRect;
    session.callbacks.movecursor = onMoveCursor;
    session.callbacks.settermprop = onProp;
    session.callbacks.bell = onBell;
    session.callbacks.resize = onResize;
    session.callbacks.sb_pushline = onPushLine;
    session.callbacks.sb_popline = onPopLine;
    session.callbacks.sb_clear = onClear;
    vterm_screen_set_callbacks(session.screen, &session.callbacks, &session);
    vterm_screen_enable_altscreen(session.screen, 1);
    vterm_screen_set_damage_merge(session.screen, VTERM_DAMAGE_ROW);
    vterm_screen_reset(session.screen, 1);
    applyTerminalColors(session);
    vterm_output_set_callback(session.vt, onOutput, &session);
    session.dirty.assign(static_cast<size_t>(session.rows), 1);
}

void freeScreen(Session& session)
{
    if (session.vt != nullptr)
    {
        vterm_free(session.vt);
        session.vt = nullptr;
        session.screen = nullptr;
    }
}

static void lineToUtf8(const std::vector<VTermScreenCell>& line, std::string& out)
{
    for (const VTermScreenCell& cell : line)
    {
        const uint32_t cp = cell.chars[0];
        if (cp == 0)
        {
            continue;
        }
        if (cp < 128)
        {
            out.push_back(static_cast<char>(cp));
        }
        else if (cp < 0x800)
        {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        else if (cp < 0x10000)
        {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    while (!out.empty() && out.back() == ' ')
    {
        out.pop_back();
    }
}

std::string sessionTranscript(Session& session, int maxLines)
{
    std::string text;
    if (maxLines < 1)
    {
        maxLines = 2000;
    }
    std::vector<std::vector<VTermScreenCell>> lines;
    for (const std::vector<VTermScreenCell>& line : session.scrollback)
    {
        lines.push_back(line);
    }
    if (session.screen != nullptr && session.cols > 0 && session.rows > 0)
    {
        for (int y = 0; y < session.rows; ++y)
        {
            std::vector<VTermScreenCell> line(static_cast<size_t>(session.cols));
            for (int col = 0; col < session.cols; ++col)
            {
                VTermPos pos{ y, col };
                vterm_screen_get_cell(session.screen, pos, &line[static_cast<size_t>(col)]);
            }
            lines.push_back(std::move(line));
        }
    }
    const int drop = static_cast<int>(lines.size()) > maxLines ? static_cast<int>(lines.size()) - maxLines : 0;
    for (int i = drop; i < static_cast<int>(lines.size()); ++i)
    {
        std::string row;
        lineToUtf8(lines[static_cast<size_t>(i)], row);
        text += row;
        text.push_back('\n');
    }
    return text;
}

static void appendUtf8(uint32_t cp, std::string& out)
{
    if (cp < 0x80)
    {
        out.push_back(static_cast<char>(cp));
    }
    else if (cp < 0x800)
    {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else if (cp < 0x10000)
    {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else if (cp < 0x110000)
    {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string selectionText(Session& session, int64_t line0, int col0, int64_t line1, int col1)
{
    std::string text;
    if (session.screen == nullptr)
    {
        return text;
    }
    const int64_t first = session.scrollbackDropped;
    const int64_t live = first + static_cast<int64_t>(session.scrollback.size());
    const int64_t end = live + session.rows;
    if (line0 < first)
    {
        line0 = first;
        col0 = 0;
    }
    if (line1 >= end)
    {
        line1 = end - 1;
        col1 = session.cols;
    }
    auto history = session.scrollback.begin();
    if (line0 < live)
    {
        std::advance(history, line0 - first);
    }
    const VTermState* state = vterm_obtain_state(session.vt);
    std::vector<VTermScreenCell> screenRow;
    for (int64_t line = line0; line <= line1; ++line)
    {
        const std::vector<VTermScreenCell>* cells = nullptr;
        bool wraps = false;
        if (line < live)
        {
            cells = &*history;
            ++history;
            const size_t index = static_cast<size_t>(line - first);
            wraps = index < session.scrollbackWrap.size() && session.scrollbackWrap[index] != 0;
        }
        else
        {
            const int row = static_cast<int>(line - live);
            screenRow.assign(static_cast<size_t>(session.cols), VTermScreenCell{});
            for (int col = 0; col < session.cols; ++col)
            {
                vterm_screen_get_cell(session.screen, VTermPos{ row, col }, &screenRow[static_cast<size_t>(col)]);
            }
            cells = &screenRow;
            if (row + 1 < session.rows)
            {
                const VTermLineInfo* next = vterm_state_get_lineinfo(state, row + 1);
                wraps = next != nullptr && next->continuation;
            }
        }
        const int width = static_cast<int>(cells->size());
        const int left = line == line0 ? std::max(col0, 0) : 0;
        int right = line == line1 ? std::min(col1, width) : width;
        const bool wholeEnd = line != line1 || right >= width;
        // Cells never written are not text. Programs that pad a row with spaces would add them to every line.
        while (right > left)
        {
            const uint32_t cp = (*cells)[static_cast<size_t>(right - 1)].chars[0];
            if (cp != 0 && (cp != ' ' || !wholeEnd || wraps))
            {
                break;
            }
            --right;
        }
        for (int col = left; col < right; ++col)
        {
            const VTermScreenCell& cell = (*cells)[static_cast<size_t>(col)];
            if (cell.chars[0] == static_cast<uint32_t>(-1))
            {
                continue; // Right half of a wide character.
            }
            if (cell.chars[0] == 0)
            {
                text.push_back(' ');
                continue;
            }
            for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && cell.chars[i] != 0; ++i)
            {
                appendUtf8(cell.chars[i], text);
            }
        }
        if (line != line1 && !wraps)
        {
            text.push_back('\n');
        }
    }
    return text;
}

bool inputMark(Session& session, int64_t line0, int col0, int64_t& line1, int& col1, bool trim, int& toStart, int& length)
{
    termios mode{};
    // A program that reads whole lines would get the arrow keys as text.
    if (session.screen == nullptr || !session.alive || tcgetattr(session.master, &mode) != 0 ||
        (mode.c_lflag & ICANON) != 0)
    {
        return false;
    }
    const VTermState* state = vterm_obtain_state(session.vt);
    const auto continues = [&](int row) {
        const VTermLineInfo* info = vterm_state_get_lineinfo(state, row);
        return info != nullptr && info->continuation;
    };
    int first = session.cursorRow;
    while (first > 0 && continues(first))
    {
        --first;
    }
    int last = session.cursorRow;
    while (last + 1 < session.rows && continues(last + 1))
    {
        ++last;
    }
    const int64_t live = session.scrollbackDropped + static_cast<int64_t>(session.scrollback.size());
    if (line0 < live + first || line1 > live + last || line1 < line0)
    {
        return false;
    }
    // Cells counted from the first row of the line.
    const int cols = session.cols;
    const int start = static_cast<int>(line0 - live - first) * cols + std::clamp(col0, 0, cols);
    int end = static_cast<int>(line1 - live - first) * cols + std::clamp(col1, 0, cols);
    const int cursor = (session.cursorRow - first) * cols + session.cursorCol;
    const auto codepoint = [&](int at) {
        VTermScreenCell cell{};
        vterm_screen_get_cell(session.screen, VTermPos{ first + at / cols, at % cols }, &cell);
        return cell.chars[0];
    };
    if (trim)
    {
        while (end > start && end > cursor && (codepoint(end - 1) == 0 || codepoint(end - 1) == ' '))
        {
            --end;
        }
        if (end > start)
        {
            line1 = live + first + (end - 1) / cols;
            col1 = (end - 1) % cols + 1;
        }
    }
    const auto characters = [&](int from, int to) {
        int count = 0;
        for (int at = from; at < to; ++at)
        {
            count += codepoint(at) != static_cast<uint32_t>(-1) ? 1 : 0;
        }
        return count;
    };
    toStart = start >= cursor ? characters(cursor, start) : -characters(start, cursor);
    length = characters(start, end);
    return length > 0;
}

std::string pasteBytes(const std::string& text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i)
    {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == '\r' || c == '\n')
        {
            if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n')
            {
                ++i;
            }
            out.push_back('\r');
            continue;
        }
        // Escape would let pasted text end the bracketed paste and run as typed input.
        if ((c < 0x20 && c != '\t') || c == 0x7F)
        {
            continue;
        }
        // U+0080 to U+009F are control characters too.
        if (c == 0xC2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) >= 0x80 &&
            static_cast<unsigned char>(text[i + 1]) <= 0x9F)
        {
            ++i;
            continue;
        }
        out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string screenText(Session& session)
{
    std::string text;
    std::vector<char> row(static_cast<size_t>(session.cols) * 4 + 1);
    for (int y = 0; y < session.rows; ++y)
    {
        VTermRect rect{ y, y + 1, 0, session.cols };
        const size_t n = vterm_screen_get_text(session.screen, row.data(), row.size(), rect);
        size_t end = n;
        while (end > 0 && (row[end - 1] == ' ' || row[end - 1] == '\0'))
        {
            --end;
        }
        text.append(row.data(), end);
        text.push_back('\n');
    }
    return text;
}

void noteVisibleOutput(Session& session)
{
    if (session.screen == nullptr)
    {
        return;
    }
    uint64_t hash = 1469598103934665603ull;
    std::vector<char> row(static_cast<size_t>(session.cols) * 4 + 1);
    for (int y = 0; y < session.rows; ++y)
    {
        VTermRect rect{ y, y + 1, 0, session.cols };
        const size_t n = vterm_screen_get_text(session.screen, row.data(), row.size(), rect);
        size_t end = n;
        while (end > 0 && (row[end - 1] == ' ' || row[end - 1] == '\0'))
        {
            --end;
        }
        for (size_t i = 0; i < end; ++i)
        {
            hash ^= static_cast<unsigned char>(row[i]);
            hash *= 1099511628211ull;
        }
        hash ^= static_cast<unsigned char>('\n');
        hash *= 1099511628211ull;
    }
    if (hash == session.screenHash)
    {
        return;
    }
    session.screenHash = hash;
    // A resize reflows the grid and the program repaints. That is not new text.
    if (std::chrono::steady_clock::now() < session.resizeQuietUntil)
    {
        return;
    }
    ++session.outputClock;
}

} // namespace h4ck
