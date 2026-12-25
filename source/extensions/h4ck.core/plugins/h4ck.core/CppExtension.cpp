#include "state.h"

#include <h4ck/core/shell_persist.h>

#include <carb/PluginUtils.h>
#include <carb/logging/Log.h>

#include <omni/ext/IExt.h>
#include <omni/kit/IApp.h>

namespace
{

const carb::PluginImplDesc kPluginImpl = {
    "h4ck.core.plugin",
    "Spaces and shell sessions.",
    "NVIDIA",
    carb::PluginHotReload::eDisabled,
    "dev",
};

class CoreExt : public omni::ext::IExt
{
public:
    void onStartup(const char*) override
    {
        h4ck::ensureStarted();
    }

    void onShutdown() override
    {
        h4ck::shutdownHarness();
    }
};

} // namespace

CARB_PLUGIN_IMPL(kPluginImpl, CoreExt, h4ck::IHarness)
CARB_PLUGIN_IMPL_DEPS(omni::kit::IApp, carb::logging::ILogging, carb::dictionary::IDictionary)

void fillInterface(CoreExt&)
{
}

void fillInterface(h4ck::IHarness& iface)
{
    using h4ck::Cmd;
    using h4ck::Op;
    iface.createSpace = [](const char* name, const char* folder) {
        Cmd cmd{ Op::CreateSpace };
        cmd.text = name != nullptr ? name : "";
        cmd.text2 = folder != nullptr ? folder : "";
        h4ck::submit(cmd);
        return cmd.ok;
    };
    iface.renameSpace = [](const char* name, const char* newName) {
        Cmd cmd{ Op::RenameSpace };
        cmd.text = name != nullptr ? name : "";
        cmd.text2 = newName != nullptr ? newName : "";
        h4ck::submit(cmd);
        return cmd.ok;
    };
    iface.removeSpace = [](const char* name) {
        Cmd cmd{ Op::RemoveSpace };
        cmd.text = name != nullptr ? name : "";
        h4ck::submit(cmd);
        return cmd.ok;
    };
    iface.selectSpace = [](const char* name) {
        Cmd cmd{ Op::SelectSpace };
        cmd.text = name != nullptr ? name : "";
        h4ck::submit(cmd);
        return cmd.ok;
    };
    iface.spaceCount = []() {
        Cmd cmd{ Op::SpaceCount };
        return h4ck::submit(cmd);
    };
    iface.spaceAt = [](int index, char* name, int nameCap, char* folder, int folderCap) {
        Cmd cmd{ Op::SpaceAt };
        cmd.a = index;
        cmd.out = name;
        cmd.outCap = nameCap;
        cmd.out2 = folder;
        cmd.out2Cap = folderCap;
        h4ck::submit(cmd);
        return cmd.ok;
    };
    iface.spawn = [](const char* spaceName) {
        Cmd cmd{ Op::Spawn };
        cmd.text = spaceName != nullptr ? spaceName : "";
        return h4ck::submit(cmd);
    };
    iface.spawnIn = [](const char* spaceName, const char* folder) {
        Cmd cmd{ Op::Spawn };
        cmd.text = spaceName != nullptr ? spaceName : "";
        cmd.text2 = folder != nullptr ? folder : "";
        return h4ck::submit(cmd);
    };
    iface.closeSession = [](int session) {
        Cmd cmd{ Op::Close };
        cmd.session = session;
        h4ck::submit(cmd);
        return cmd.ok;
    };
    iface.writeBytes = [](int session, const char* bytes, int length) {
        Cmd cmd{ Op::Write };
        cmd.session = session;
        if (bytes != nullptr && length > 0)
        {
            cmd.text.assign(bytes, static_cast<size_t>(length));
        }
        h4ck::submit(cmd);
        return cmd.ok;
    };
    iface.resize = [](int session, int rows, int cols) {
        Cmd cmd{ Op::Resize };
        cmd.session = session;
        cmd.a = rows;
        cmd.b = cols;
        h4ck::submit(cmd);
        return cmd.ok;
    };
    iface.sendKey = [](int session, int key, int mods) {
        Cmd cmd{ Op::Key };
        cmd.session = session;
        cmd.a = key;
        cmd.b = mods;
        h4ck::submit(cmd);
        return cmd.ok;
    };
    iface.sendChar = [](int session, uint32_t codepoint, int mods) {
        Cmd cmd{ Op::Char };
        cmd.session = session;
        cmd.codepoint = codepoint;
        cmd.a = mods;
        h4ck::submit(cmd);
        return cmd.ok;
    };
    iface.copyScreen = [](int session, char* text, int cap) {
        Cmd cmd{ Op::Screen };
        cmd.session = session;
        cmd.out = text;
        cmd.outCap = cap;
        h4ck::submit(cmd);
        return cmd.ok ? static_cast<int>(text != nullptr ? std::strlen(text) : 0) : -1;
    };
    iface.copyRecentOutput = [](int session, char* text, int cap) {
        Cmd cmd{ Op::Recent };
        cmd.session = session;
        cmd.out = text;
        cmd.outCap = cap;
        h4ck::submit(cmd);
        return cmd.ok ? static_cast<int>(text != nullptr ? std::strlen(text) : 0) : -1;
    };
    iface.copyDirtyRows = [](int session, int* rows, int cap) {
        Cmd cmd{ Op::Dirty };
        cmd.session = session;
        cmd.rows = rows;
        cmd.outCap = cap;
        return h4ck::submit(cmd);
    };
    iface.copyRow = [](int session, int row, h4ck::Cell* cells, int cap) {
        Cmd cmd{ Op::Row };
        cmd.session = session;
        cmd.a = row;
        cmd.b = cap;
        cmd.cells = cells;
        return h4ck::submit(cmd);
    };
    iface.copyRows = [](int session, int row, int rowCount, h4ck::Cell* cells, int cols) {
        Cmd cmd{ Op::Span };
        cmd.session = session;
        cmd.a = row;
        cmd.b = rowCount;
        cmd.outCap = cols;
        cmd.cells = cells;
        return h4ck::submit(cmd);
    };
    iface.saveSpaces = []() {
        Cmd cmd{ Op::Save };
        h4ck::submit(cmd);
        return cmd.ok;
    };
    iface.loadSpaces = []() {
        Cmd cmd{ Op::Load };
        h4ck::submit(cmd);
        return cmd.ok;
    };
    iface.sessionCount = []() {
        Cmd cmd{ Op::SessionCount };
        return h4ck::submit(cmd);
    };
    iface.sessionAt = [](int index, int* id, char* space, int spaceCap, int* alive, int* exitCode) {
        Cmd cmd{ Op::SessionAt };
        cmd.a = index;
        cmd.idOut = id;
        cmd.out = space;
        cmd.outCap = spaceCap;
        cmd.aliveOut = alive;
        cmd.exitOut = exitCode;
        h4ck::submit(cmd);
        return cmd.ok;
    };
    iface.selectSession = [](int id) {
        Cmd cmd{ Op::SelectSession };
        cmd.session = id;
        h4ck::submit(cmd);
        return cmd.ok;
    };
    iface.selectedSession = []() {
        Cmd cmd{ Op::Selected };
        return h4ck::submit(cmd);
    };
    iface.copyScrollback = [](int session, char* text, int cap) {
        Cmd cmd{ Op::Scrollback };
        cmd.session = session;
        cmd.out = text;
        cmd.outCap = cap;
        h4ck::submit(cmd);
        return cmd.ok ? static_cast<int>(text != nullptr ? std::strlen(text) : 0) : -1;
    };
    iface.selectedSpace = [](char* name, int nameCap) {
        Cmd cmd{ Op::SelectedSpace };
        cmd.out = name;
        cmd.outCap = nameCap;
        h4ck::submit(cmd);
        return cmd.ok ? cmd.result : -1;
    };
    iface.waitMatch = [](int session, const char* needle, int millis) {
        return h4ck::waitMatch(session, needle, millis);
    };
    iface.waitExit = [](int session, int millis, int* exitCode) {
        return h4ck::waitExit(session, millis, exitCode);
    };
    iface.peekDirtyRows = [](int session, int* rows, int cap) {
        Cmd cmd{ Op::PeekDirty };
        cmd.session = session;
        cmd.rows = rows;
        cmd.outCap = cap;
        return h4ck::submit(cmd);
    };
    iface.takeWindowRequest = [](char* action, int actionCap, char* title, int titleCap) {
        return h4ck::takeWindowRequest(action, actionCap, title, titleCap);
    };
    iface.finishWindowRequest = [](const char* resultJson) { h4ck::finishWindowRequest(resultJson); };
    iface.copySessionCwd = [](int session, char* path, int cap) {
        Cmd cmd{ Op::Cwd };
        cmd.session = session;
        cmd.out = path;
        cmd.outCap = cap;
        h4ck::submit(cmd);
        return cmd.ok ? cmd.result : -1;
    };
    iface.copyCursor = [](int session, int* row, int* col, int* visible) {
        Cmd cmd{ Op::Cursor };
        cmd.session = session;
        cmd.idOut = row;
        cmd.aliveOut = col;
        cmd.exitOut = visible;
        h4ck::submit(cmd);
        return cmd.ok ? 1 : 0;
    };
    iface.copySessionPulse = [](int session, int* pid) {
        Cmd cmd{ Op::Pulse };
        cmd.session = session;
        cmd.idOut = pid;
        h4ck::submit(cmd);
        return cmd.ok ? cmd.result : -1;
    };
    iface.sendMouse = [](int session, int button, int row, int col, int mods) {
        Cmd cmd{ Op::Mouse };
        cmd.session = session;
        cmd.a = row;
        cmd.b = col;
        cmd.codepoint = static_cast<uint32_t>(button) | (static_cast<uint32_t>(mods) << 8);
        h4ck::submit(cmd);
        return cmd.ok ? cmd.result : -1;
    };
    iface.copyViewport = [](int session, int linesUp, h4ck::Cell* cells, int rows, int cols) {
        Cmd cmd{ Op::Viewport };
        cmd.session = session;
        cmd.a = linesUp;
        cmd.b = rows;
        cmd.outCap = cols;
        cmd.cells = cells;
        h4ck::submit(cmd);
        return cmd.ok ? cmd.result : -1;
    };
    iface.sessionInputAgeMs = [](int session) {
        Cmd cmd{ Op::InputAge };
        cmd.session = session;
        h4ck::submit(cmd);
        return cmd.ok ? cmd.result : -1;
    };
    iface.copySessionTranscript = [](int session, char* out, int cap, int maxLines) {
        Cmd cmd{ Op::Transcript };
        cmd.session = session;
        cmd.out = out;
        cmd.outCap = cap;
        cmd.a = maxLines;
        h4ck::submit(cmd);
        return cmd.ok ? cmd.result : -1;
    };
    iface.primeSession = [](int session, const char* bytes, int len) {
        Cmd cmd{ Op::Prime };
        cmd.session = session;
        if (bytes != nullptr && len > 0)
        {
            cmd.text.assign(bytes, static_cast<size_t>(len));
        }
        h4ck::submit(cmd);
        return cmd.ok ? cmd.result : -1;
    };
    iface.spawnInRestore = [](const char* spaceName, const char* folder) {
        Cmd cmd{ Op::Spawn };
        cmd.text = spaceName != nullptr ? spaceName : "";
        cmd.text2 = folder != nullptr ? folder : "";
        cmd.a = 1;
        return h4ck::submit(cmd);
    };
    iface.saveShells = []() {
        Cmd cmd{ Op::SaveShells };
        h4ck::submit(cmd);
        return cmd.ok ? cmd.result : -1;
    };
    iface.viewState = [](int session, int64_t* firstLine, int* altScreen) {
        Cmd cmd{ Op::ViewState };
        cmd.session = session;
        h4ck::submit(cmd);
        if (!cmd.ok)
        {
            return -1;
        }
        if (firstLine != nullptr)
        {
            *firstLine = cmd.line0;
        }
        if (altScreen != nullptr)
        {
            *altScreen = cmd.a;
        }
        return cmd.result;
    };
    iface.copySelection = [](int session, int64_t line0, int col0, int64_t line1, int col1, char* text, int cap) {
        Cmd cmd{ Op::Selection };
        cmd.session = session;
        cmd.line0 = line0;
        cmd.a = col0;
        cmd.line1 = line1;
        cmd.b = col1;
        cmd.out = text;
        cmd.outCap = cap;
        h4ck::submit(cmd);
        return cmd.ok ? cmd.result : -1;
    };
    iface.inputMark = [](int session, int64_t line0, int col0, int64_t* line1, int* col1, bool trim, int* toStart,
                         int* length) {
        Cmd cmd{ Op::InputMark };
        cmd.session = session;
        cmd.line0 = line0;
        cmd.a = col0;
        cmd.line1 = *line1;
        cmd.b = *col1;
        cmd.codepoint = trim ? 1u : 0u;
        h4ck::submit(cmd);
        if (!cmd.ok || cmd.result == 0)
        {
            return 0;
        }
        *line1 = cmd.line1;
        *col1 = cmd.b;
        *toStart = cmd.outCap;
        *length = cmd.out2Cap;
        return 1;
    };
    iface.pasteText = [](int session, const char* text, int length) {
        Cmd cmd{ Op::Paste };
        cmd.session = session;
        if (text != nullptr && length > 0)
        {
            cmd.text.assign(text, static_cast<size_t>(length));
        }
        h4ck::submit(cmd);
        return cmd.ok;
    };
    iface.takeBrowserRequest = [](char* action, int actionCap, char* url, int urlCap) {
        return h4ck::takeBrowserRequest(action, actionCap, url, urlCap);
    };
    iface.finishBrowserRequest = [](const char* resultJson) { h4ck::finishBrowserRequest(resultJson); };
    iface.setShellSaveMetaHook = [](void* hook) {
        h4ck::setShellSaveMeta(reinterpret_cast<h4ck::ShellSaveMetaFn>(hook));
    };
}
