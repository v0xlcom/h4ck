#pragma once

#include <h4ck/core/IHarness.h>

#include <vterm.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <list>
#include <mutex>
#include <string>
#include <thread>
#include <memory>
#include <unordered_map>
#include <vector>

namespace h4ck
{

struct Space
{
    std::string name;
    std::string folder;
};

struct Session
{
    int id = 0;
    std::string space;
    int master = -1;
    int pidfd = -1;
    int pid = -1;
    int rows = 24;
    int cols = 80;
    int cursorRow = 0;
    int cursorCol = 0;
    int cursorVisible = 1;
    int outputClock = 0;
    uint64_t screenHash = 0;
    std::chrono::steady_clock::time_point resizeQuietUntil{};
    std::chrono::steady_clock::time_point lastInput{};
    bool holdReads = false;
    std::vector<char> heldInput;
    bool alive = false;
    int exitCode = -1;
    VTerm* vt = nullptr;
    VTermScreen* screen = nullptr;
    VTermScreenCallbacks callbacks{};
    std::vector<uint8_t> dirty;
    std::vector<char> writeQueue;
    std::string recentOutput;
    std::list<std::vector<VTermScreenCell>> scrollback;
    // One per scrollback line: 1 when the next line continues it.
    std::deque<uint8_t> scrollbackWrap;
    // Lines that have left the scrollback, so a line number stays with its text.
    int64_t scrollbackDropped = 0;
    bool altScreen = false;
    bool resizing = false;
};

void noteVisibleOutput(Session& session);

enum class Op
{
    CreateSpace,
    RenameSpace,
    RemoveSpace,
    SelectSpace,
    SpaceCount,
    SpaceAt,
    Spawn,
    Close,
    Write,
    Resize,
    Key,
    Char,
    Screen,
    Recent,
    Dirty,
    Row,
    Span,
    Save,
    Load,
    SessionCount,
    SessionAt,
    SelectSession,
    Selected,
    Scrollback,
    SelectedSpace,
    PeekDirty,
    Cwd,
    Cursor,
    Pulse,
    Mouse,
    Viewport,
    InputAge,
    Transcript,
    Prime,
    SaveShells,
    ViewState,
    Selection,
    Paste,
    InputMark,
};

void touchInput(Session& session);
std::string sessionTranscript(Session& session, int maxLines);
std::string selectionText(Session& session, int64_t line0, int col0, int64_t line1, int col1);
bool inputMark(Session& session, int64_t line0, int col0, int64_t& line1, int& col1, bool trim, int& toStart, int& length);
std::string pasteBytes(const std::string& text);
struct Harness;
bool saveShellsFile(Harness& state);

struct Cmd
{
    Op op;
    int session = 0;
    int a = 0;
    int b = 0;
    uint32_t codepoint = 0;
    int64_t line0 = 0;
    int64_t line1 = 0;
    std::string text;
    std::string text2;
    char* out = nullptr;
    int outCap = 0;
    char* out2 = nullptr;
    int out2Cap = 0;
    int* rows = nullptr;
    Cell* cells = nullptr;
    int* idOut = nullptr;
    int* aliveOut = nullptr;
    int* exitOut = nullptr;
    int result = 0;
    bool ok = false;
    bool done = false;
};

struct Harness
{
    std::mutex startMu;
    std::mutex mu;
    std::condition_variable cv;
    std::deque<Cmd*> queue;
    int eventFd = -1;
    int epfd = -1;
    std::thread io;
    std::atomic<bool> started{ false };
    std::atomic<bool> stop{ false };
    std::vector<Space> spaces;
    std::string selected;
    std::vector<int> sessionOrder;
    int selectedSession = -1;
    std::unordered_map<int, std::unique_ptr<Session>> sessions;
    int nextSession = 1;
};

Harness& harness();
void ensureStarted();
void shutdownHarness();
int submit(Cmd& cmd);

std::vector<std::string> buildEnv(const std::string& space, int session);
std::string releaseDir();
int openMaster(int rows, int cols);
bool spawnShell(int master, const char* cwd, const std::vector<std::string>& env, int* pid);
void setupScreen(Session& session);
void freeScreen(Session& session);
std::string screenText(Session& session);
void noteOutput(Session& session, const char* bytes, size_t length);
bool saveSpacesFile();
bool loadSpacesFile();
void startSocket();
void stopSocket();
bool waitMatch(int session, const char* needle, int millis);
bool waitExit(int session, int millis, int* exitCode);
int takeWindowRequest(char* action, int actionCap, char* title, int titleCap);
void finishWindowRequest(const char* resultJson);
std::string waitWindowRequest(const std::string& action, const std::string& title);
int takeBrowserRequest(char* action, int actionCap, char* url, int urlCap);
void finishBrowserRequest(const char* resultJson);
std::string waitBrowserRequest(const std::string& action, const std::string& url);

} // namespace h4ck
