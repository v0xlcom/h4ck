#pragma once

#include <carb/Interface.h>

#include <stdint.h>

namespace h4ck
{

constexpr int kModNone = 0;
constexpr int kModShift = 1;
constexpr int kModAlt = 2;
constexpr int kModCtrl = 4;

struct Cell
{
    uint32_t codepoint;
    uint32_t fg;
    uint32_t bg;
    uint32_t flags;
};

// Spaces, shells, and the screen. The windows, the headless commands, and the MCP server all call this.
struct IHarness
{
    CARB_PLUGIN_INTERFACE("h4ck.IHarness", 1, 0)

    bool(CARB_ABI* createSpace)(const char* name, const char* folder);
    bool(CARB_ABI* renameSpace)(const char* name, const char* newName);
    bool(CARB_ABI* removeSpace)(const char* name);
    bool(CARB_ABI* selectSpace)(const char* name);
    int(CARB_ABI* spaceCount)();
    bool(CARB_ABI* spaceAt)(int index, char* name, int nameCap, char* folder, int folderCap);

    // Returns a session id, or -1. Starts in the space folder.
    int(CARB_ABI* spawn)(const char* spaceName);
    // Like spawn, but the shell starts in folder when that directory exists.
    int(CARB_ABI* spawnIn)(const char* spaceName, const char* folder);
    bool(CARB_ABI* closeSession)(int session);
    bool(CARB_ABI* writeBytes)(int session, const char* bytes, int length);
    bool(CARB_ABI* resize)(int session, int rows, int cols);
    bool(CARB_ABI* sendKey)(int session, int key, int mods);
    bool(CARB_ABI* sendChar)(int session, uint32_t codepoint, int mods);

    int(CARB_ABI* copyScreen)(int session, char* text, int cap);
    int(CARB_ABI* copyRecentOutput)(int session, char* text, int cap);
    int(CARB_ABI* copyDirtyRows)(int session, int* rows, int cap);
    int(CARB_ABI* copyRow)(int session, int row, Cell* cells, int cap);
    // Copies rowCount rows starting at row into cells, row-major, cols wide. Returns rows copied.
    int(CARB_ABI* copyRows)(int session, int row, int rowCount, Cell* cells, int cols);

    bool(CARB_ABI* saveSpaces)();
    bool(CARB_ABI* loadSpaces)();

    int(CARB_ABI* sessionCount)();
    bool(CARB_ABI* sessionAt)(int index, int* id, char* space, int spaceCap, int* alive, int* exitCode);
    bool(CARB_ABI* selectSession)(int id);
    int(CARB_ABI* selectedSession)();
    int(CARB_ABI* copyScrollback)(int session, char* text, int cap);

    // Copied length, or -1. Empty when nothing is selected.
    int(CARB_ABI* selectedSpace)(char* name, int nameCap);
    // True when the screen or recent output contains needle before millis elapse.
    bool(CARB_ABI* waitMatch)(int session, const char* needle, int millis);
    // True when the shell has exited. exitCode may be null.
    bool(CARB_ABI* waitExit)(int session, int millis, int* exitCode);
    // Like copyDirtyRows, but leaves the dirty flags for the window.
    int(CARB_ABI* peekDirtyRows)(int session, int* rows, int cap);

    // The UI thread takes one posted window command. Returns 1 when a command is waiting.
    int(CARB_ABI* takeWindowRequest)(char* action, int actionCap, char* title, int titleCap);
    void(CARB_ABI* finishWindowRequest)(const char* resultJson);

    // Current working directory of the shell. Copied length, or -1.
    int(CARB_ABI* copySessionCwd)(int session, char* path, int cap);

    // Cursor cell. Returns 1 when the session exists. visible is 1 or 0.
    int(CARB_ABI* copyCursor)(int session, int* row, int* col, int* visible);

    // Shell pid is written to pid when non-null. Returns a counter that increases when the pane's visible text changes, or -1.
    int(CARB_ABI* copySessionPulse)(int session, int* pid);

    // Wheel and click. Button 4 is wheel up, 5 is wheel down. Returns 1 when the
    // program is tracking the mouse, 0 when it is not, -1 when the session is missing.
    int(CARB_ABI* sendMouse)(int session, int button, int row, int col, int mods);

    // Fills a view shifted linesUp rows above the live screen. Returns the scrollback length, or -1.
    int(CARB_ABI* copyViewport)(int session, int linesUp, Cell* cells, int rows, int cols);

    // Milliseconds since the last write, key, character, mouse, or resize sent to this session, or -1.
    int(CARB_ABI* sessionInputAgeMs)(int session);

    // Scrollback plus live screen as UTF-8. Returns bytes written, or -1.
    int(CARB_ABI* copySessionTranscript)(int session, char* out, int cap, int maxLines);

    // Feeds bytes to the vterm only and ends a read hold from spawnInRestore. Returns 1 on success, -1 on error.
    int(CARB_ABI* primeSession)(int session, const char* bytes, int len);

    // Like spawnIn, but holds PTY reads until primeSession runs. For session restore.
    int(CARB_ABI* spawnInRestore)(const char* spaceName, const char* folder);

    // Writes shells.json and transcript files. Returns shell count, or -1.
    int(CARB_ABI* saveShells)();

    // The UI thread takes one posted browser command. Returns 1 when a command is waiting.
    int(CARB_ABI* takeBrowserRequest)(char* action, int actionCap, char* url, int urlCap);
    void(CARB_ABI* finishBrowserRequest)(const char* resultJson);

    // Terminal registers the shells.json metadata hook. hook is a ShellSaveMetaFn.
    void(CARB_ABI* setShellSaveMetaHook)(void* hook);

    // Returns the scrollback length, or -1. firstLine is the number of the oldest kept line. A line keeps its
    // number while it scrolls, so the live screen starts at firstLine plus the returned length.
    // altScreen is 1 while a full-screen program is drawing.
    int(CARB_ABI* viewState)(int session, int64_t* firstLine, int* altScreen);

    // Text from (line0, col0) up to but not including (line1, col1), as UTF-8. Lines are numbered as in viewState.
    // Wrapped rows are joined. Returns the full length, which can exceed what fits in cap, or -1.
    int(CARB_ABI* copySelection)(int session, int64_t line0, int col0, int64_t line1, int col1, char* text, int cap);

    // Pastes as a terminal does: newlines become Enter, control characters are dropped, and the text is
    // bracketed when the program asked for that.
    bool(CARB_ABI* pasteText)(int session, const char* text, int length);

    // Returns 1 when the text from (line0, col0) to (line1, col1) is in the input with the cursor and the program
    // reads single keys, so arrow keys and Backspace can edit it. toStart and toEnd are the arrow keys from the cursor
    // to the start and the end, negative to the left and 0 only when the cursor is there. In an AI CLI, which breaks
    // lines itself, more can be needed: a line break is counted only when nothing else is left (see EraseWalk).
    // With trim, blank cells after the text are cut from line1 and col1.
    int(CARB_ABI* inputMark)(int session, int64_t line0, int col0, int64_t* line1, int* col1, bool trim, int* toStart,
                             int* toEnd);
};

} // namespace h4ck
