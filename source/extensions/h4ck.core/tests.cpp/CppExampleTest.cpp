#include <h4ck/core/IHarness.h>

#include <carb/BindingsUtils.h>
#include <doctest/doctest.h>

#include <chrono>
#include <cstring>
#include <thread>

CARB_BINDINGS("h4ck.core.tests")

namespace
{

h4ck::IHarness* harness()
{
    return carb::getCachedInterface<h4ck::IHarness>();
}

bool waitFor(h4ck::IHarness* api, int session, const char* needle, int millis)
{
    char screen[8192];
    const int steps = millis / 50;
    for (int i = 0; i < steps; ++i)
    {
        api->copyScreen(session, screen, static_cast<int>(sizeof screen));
        if (std::strstr(screen, needle) != nullptr)
        {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return false;
}

} // namespace

TEST_SUITE("h4ck.core")
{
    TEST_CASE("printf hello lands on the screen")
    {
        h4ck::IHarness* api = harness();
        REQUIRE(api != nullptr);
        const int session = api->spawn(nullptr);
        REQUIRE(session > 0);
        REQUIRE(waitFor(api, session, "$", 3000));
        const char* command = "printf hello\\n";
        // The shell reads the line. A real newline ends it.
        const char line[] = "printf hello\n";
        CHECK(api->writeBytes(session, line, static_cast<int>(sizeof line) - 1));
        CHECK(waitFor(api, session, "hello", 3000));
        CHECK(api->closeSession(session));
        (void)command;
    }

    TEST_CASE("stty size follows the resize")
    {
        h4ck::IHarness* api = harness();
        REQUIRE(api != nullptr);
        const int session = api->spawn(nullptr);
        REQUIRE(session > 0);
        REQUIRE(waitFor(api, session, "$", 3000));
        const char first[] = "stty size\n";
        CHECK(api->writeBytes(session, first, static_cast<int>(sizeof first) - 1));
        CHECK(waitFor(api, session, "24 80", 3000));
        CHECK(api->resize(session, 40, 120));
        const char second[] = "stty size\n";
        CHECK(api->writeBytes(session, second, static_cast<int>(sizeof second) - 1));
        CHECK(waitFor(api, session, "40 120", 3000));
        CHECK(api->closeSession(session));
    }

    TEST_CASE("taller resize after narrower scrollback does not hang")
    {
        h4ck::IHarness* api = harness();
        REQUIRE(api != nullptr);
        const int session = api->spawn(nullptr);
        REQUIRE(session > 0);
        REQUIRE(waitFor(api, session, "$", 3000));
        CHECK(api->resize(session, 24, 40));
        const char fill[] = "seq 1 80\n";
        CHECK(api->writeBytes(session, fill, static_cast<int>(sizeof fill) - 1));
        CHECK(waitFor(api, session, "80", 3000));
        CHECK(api->resize(session, 40, 120));
        const char size[] = "stty size\n";
        CHECK(api->writeBytes(session, size, static_cast<int>(sizeof size) - 1));
        CHECK(waitFor(api, session, "40 120", 3000));
        CHECK(api->closeSession(session));
    }

    TEST_CASE("ctrl+c stops sleep")
    {
        h4ck::IHarness* api = harness();
        REQUIRE(api != nullptr);
        const int session = api->spawn(nullptr);
        REQUIRE(session > 0);
        REQUIRE(waitFor(api, session, "$", 3000));
        const char sleepLine[] = "sleep 30\n";
        CHECK(api->writeBytes(session, sleepLine, static_cast<int>(sizeof sleepLine) - 1));
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        CHECK(api->sendChar(session, static_cast<uint32_t>('c'), h4ck::kModCtrl));
        const char woke[] = "printf woke\n";
        CHECK(api->writeBytes(session, woke, static_cast<int>(sizeof woke) - 1));
        CHECK(waitFor(api, session, "woke", 3000));
        CHECK(api->closeSession(session));
    }

    TEST_CASE("yes pipe exits")
    {
        h4ck::IHarness* api = harness();
        REQUIRE(api != nullptr);
        const int session = api->spawn(nullptr);
        REQUIRE(session > 0);
        REQUIRE(waitFor(api, session, "$", 3000));
        const char line[] = "yes | head -n1; printf PIPEOK\n";
        CHECK(api->writeBytes(session, line, static_cast<int>(sizeof line) - 1));
        CHECK(waitFor(api, session, "PIPEOK", 3000));
        CHECK(api->closeSession(session));
    }

    TEST_CASE("cursor query gets a reply")
    {
        h4ck::IHarness* api = harness();
        REQUIRE(api != nullptr);
        const int session = api->spawn(nullptr);
        REQUIRE(session > 0);
        REQUIRE(waitFor(api, session, "$", 3000));
        const char line[] = "printf '\\033[6n'\n";
        CHECK(api->writeBytes(session, line, static_cast<int>(sizeof line) - 1));
        char recent[512];
        bool found = false;
        for (int i = 0; i < 40; ++i)
        {
            api->copyRecentOutput(session, recent, static_cast<int>(sizeof recent));
            if (std::strstr(recent, "R") != nullptr && std::strchr(recent, '[') != nullptr)
            {
                found = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        CHECK(found);
        CHECK(api->closeSession(session));
    }

    TEST_CASE("spaces json round trips")
    {
        h4ck::IHarness* api = harness();
        REQUIRE(api != nullptr);
        REQUIRE(api->createSpace("roundtrip", "/tmp"));
        REQUIRE(api->saveSpaces());
        REQUIRE(api->loadSpaces());
        const int count = api->spaceCount();
        bool found = false;
        char name[64];
        char folder[256];
        for (int i = 0; i < count; ++i)
        {
            REQUIRE(api->spaceAt(i, name, static_cast<int>(sizeof name), folder, static_cast<int>(sizeof folder)));
            if (std::strcmp(name, "roundtrip") == 0 && std::strcmp(folder, "/tmp") == 0)
            {
                found = true;
            }
        }
        CHECK(found);
        CHECK(api->removeSpace("roundtrip"));
        CHECK(api->saveSpaces());
    }

    TEST_CASE("cursor shown again without a move is drawn")
    {
        h4ck::IHarness* api = harness();
        REQUIRE(api != nullptr);
        const int session = api->spawn(nullptr);
        REQUIRE(session > 0);
        REQUIRE(waitFor(api, session, "$", 3000));
        const char line[] = "clear; printf '\\033[?25l\\033[5;5H\\033[?25h'; sleep 5\n";
        CHECK(api->writeBytes(session, line, static_cast<int>(sizeof line) - 1));
        h4ck::Cell cells[128];
        bool drawn = false;
        for (int i = 0; i < 40 && !drawn; ++i)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            drawn = api->copyRow(session, 4, cells, 128) > 4 && (cells[4].flags & 8u) != 0u;
        }
        CHECK(drawn);
        CHECK(api->closeSession(session));
    }

    TEST_CASE("selection keeps utf-8, joins wrapped rows and follows scrolling")
    {
        h4ck::IHarness* api = harness();
        REQUIRE(api != nullptr);
        const int session = api->spawn(nullptr);
        REQUIRE(session > 0);
        REQUIRE(waitFor(api, session, "$", 3000));
        CHECK(api->resize(session, 24, 40));
        // Row 0 has UTF-8 and a wide character, rows 1 and 2 are one 50-character line.
        const char line[] = "clear; printf 'h\\303\\251 \\346\\274\\242 x\\n%050d\\nEN''D\\n' 7\n";
        CHECK(api->writeBytes(session, line, static_cast<int>(sizeof line) - 1));
        REQUIRE(waitFor(api, session, "END", 3000));
        int64_t first = 0;
        int alt = -1;
        const int history = api->viewState(session, &first, &alt);
        REQUIRE(history >= 0);
        CHECK(alt == 0);
        const int64_t top = first + history;
        const std::string want = "h\303\251 \346\274\242 x\n" + std::string(49, '0') + "7\nEND";
        char text[512] = {};
        CHECK(api->copySelection(session, top, 0, top + 3, 3, text, sizeof text) == static_cast<int>(want.size()));
        CHECK(std::string(text) == want);
        const char fill[] = "seq 1 60; printf 'FIL''LED\\n'\n";
        CHECK(api->writeBytes(session, fill, static_cast<int>(sizeof fill) - 1));
        REQUIRE(waitFor(api, session, "FILLED", 3000));
        CHECK(api->copySelection(session, top, 0, top + 3, 3, text, sizeof text) == static_cast<int>(want.size()));
        CHECK(std::string(text) == want);
        CHECK(api->closeSession(session));
    }

    TEST_CASE("paste is bracketed and cannot end its own bracket")
    {
        h4ck::IHarness* api = harness();
        REQUIRE(api != nullptr);
        const int session = api->spawn(nullptr);
        REQUIRE(session > 0);
        REQUIRE(waitFor(api, session, "$", 3000));
        const char line[] = "printf '\\033[?2004hREA''DY\\n'; stty raw -echo; head -c 18 | od -An -c -w18; stty sane\n";
        CHECK(api->writeBytes(session, line, static_cast<int>(sizeof line) - 1));
        REQUIRE(waitFor(api, session, "READY", 3000));
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const char paste[] = "a\n\033b\r\nc";
        CHECK(api->pasteText(session, paste, static_cast<int>(sizeof paste) - 1));
        // 17 bytes arrive: ESC[200~ a CR b CR c ESC[201~. One more ends head.
        CHECK(api->writeBytes(session, "Z", 1));
        CHECK(waitFor(api, session, "033   [   2   0   0   ~   a  \\r   b  \\r   c 033   [   2   0   1   ~   Z", 3000));
        CHECK(api->closeSession(session));
    }

    TEST_CASE("only text on the input line can be edited")
    {
        h4ck::IHarness* api = harness();
        REQUIRE(api != nullptr);
        const int session = api->spawn(nullptr);
        REQUIRE(session > 0);
        REQUIRE(waitFor(api, session, "$", 3000));
        const char line[] = "PS1='> '; clear; echo RE''ADY\n";
        CHECK(api->writeBytes(session, line, static_cast<int>(sizeof line) - 1));
        REQUIRE(waitFor(api, session, "READY\n>", 3000));
        CHECK(api->writeBytes(session, "one two", 7));
        REQUIRE(waitFor(api, session, "> one two", 3000));
        int64_t top = 0;
        top += api->viewState(session, &top, nullptr);
        int toStart = 0;
        int length = 0;
        // The whole row: blanks after the text do not count.
        int64_t endLine = top + 1;
        int endCol = 80;
        CHECK(api->inputMark(session, top + 1, 2, &endLine, &endCol, true, &toStart, &length) == 1);
        CHECK(endCol == 9);
        CHECK(toStart == -7);
        CHECK(length == 7);
        // Output is not input.
        endLine = top;
        endCol = 5;
        CHECK(api->inputMark(session, top, 0, &endLine, &endCol, true, &toStart, &length) == 0);
        // While a command runs, keys would be echoed as text.
        CHECK(api->writeBytes(session, "\025sleep 5\n", 9));
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        endLine = top + 2;
        endCol = 5;
        CHECK(api->inputMark(session, top + 2, 0, &endLine, &endCol, false, &toStart, &length) == 0);
        CHECK(api->closeSession(session));
    }

    TEST_CASE("status cells dirty and wait")
    {
        h4ck::IHarness* api = harness();
        REQUIRE(api != nullptr);
        REQUIRE(api->createSpace("statusbox", "/tmp"));
        REQUIRE(api->selectSpace("statusbox"));
        char selected[64] = {};
        CHECK(api->selectedSpace(selected, static_cast<int>(sizeof selected)) > 0);
        CHECK(std::strcmp(selected, "statusbox") == 0);
        const int session = api->spawn("statusbox");
        REQUIRE(session > 0);
        REQUIRE(api->waitMatch(session, "$", 3000));
        const char line[] = "printf CELLOK\n";
        CHECK(api->writeBytes(session, line, static_cast<int>(sizeof line) - 1));
        REQUIRE(api->waitMatch(session, "CELLOK", 3000));
        h4ck::Cell cells[128];
        bool saw = false;
        for (int row = 0; row < 48; ++row)
        {
            const int cols = api->copyRow(session, row, cells, 128);
            if (cols < 0)
            {
                break;
            }
            for (int col = 0; col < cols; ++col)
            {
                if (cells[col].codepoint == static_cast<uint32_t>('C'))
                {
                    saw = true;
                }
            }
        }
        CHECK(saw);
        int dirty[64];
        CHECK(api->peekDirtyRows(session, dirty, 64) > 0);
        const char bye[] = "exit\n";
        CHECK(api->writeBytes(session, bye, static_cast<int>(sizeof bye) - 1));
        int code = -1;
        CHECK(api->waitExit(session, 3000, &code));
        CHECK(api->removeSpace("statusbox"));
        CHECK(api->saveSpaces());
    }

    TEST_CASE("missing folder and dead session")
    {
        h4ck::IHarness* api = harness();
        REQUIRE(api != nullptr);
        CHECK_FALSE(api->createSpace("missing", "/no/such/h4ck-folder"));
        CHECK_FALSE(api->writeBytes(424242, "x", 1));
        CHECK_FALSE(api->closeSession(424242));
    }
}
