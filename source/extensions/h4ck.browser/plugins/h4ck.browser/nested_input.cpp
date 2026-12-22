#include "nested_input.h"

#include <X11/XKBlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>

#include <png.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <unistd.h>
#include <vector>

namespace h4ck_browser
{
namespace
{

bool hasXTest(Display* dpy)
{
    int event = 0;
    int error = 0;
    int major = 0;
    int minor = 0;
    return XTestQueryExtension(dpy, &event, &error, &major, &minor) != 0;
}

void tapKey(Display* dpy, KeyCode code)
{
    XTestFakeKeyEvent(dpy, code, True, CurrentTime);
    XTestFakeKeyEvent(dpy, code, False, CurrentTime);
}

void holdKey(Display* dpy, KeySym sym, bool down)
{
    XTestFakeKeyEvent(dpy, XKeysymToKeycode(dpy, sym), down ? True : False, CurrentTime);
}

// The display has no window manager, so give the keyboard to the largest visible window.
void focusLargest(Display* dpy)
{
    Window root = 0;
    Window parent = 0;
    Window* children = nullptr;
    unsigned count = 0;
    if (XQueryTree(dpy, DefaultRootWindow(dpy), &root, &parent, &children, &count) == 0 || children == nullptr)
    {
        return;
    }
    Window best = 0;
    int bestArea = 64 * 64;
    for (unsigned i = 0; i < count; ++i)
    {
        XWindowAttributes attr{};
        if (XGetWindowAttributes(dpy, children[i], &attr) != 0 && attr.map_state == IsViewable &&
            attr.width * attr.height > bestArea)
        {
            bestArea = attr.width * attr.height;
            best = children[i];
        }
    }
    XFree(children);
    if (best != 0)
    {
        XSetInputFocus(dpy, best, RevertToPointerRoot, CurrentTime);
    }
}

bool decodeUtf8(const std::string& text, std::vector<uint32_t>& out)
{
    for (size_t i = 0; i < text.size();)
    {
        const unsigned char lead = static_cast<unsigned char>(text[i]);
        const int extra = lead < 0x80 ? 0 : (lead & 0xE0) == 0xC0 ? 1 : (lead & 0xF0) == 0xE0 ? 2 :
                          (lead & 0xF8) == 0xF0 ? 3 : -1;
        if (extra < 0 || i + static_cast<size_t>(extra) >= text.size())
        {
            return false;
        }
        uint32_t cp = extra == 0 ? lead : lead & (0x3F >> extra);
        for (int k = 1; k <= extra; ++k)
        {
            cp = (cp << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
        }
        out.push_back(cp);
        i += static_cast<size_t>(extra) + 1;
    }
    return true;
}

KeySym keysymFor(uint32_t cp)
{
    if (cp == '\n')
    {
        return XK_Return;
    }
    if (cp == '\t')
    {
        return XK_Tab;
    }
    if (cp < 0x20 || cp == 0x7F)
    {
        return NoSymbol;
    }
    return cp < 0x100 ? static_cast<KeySym>(cp) : static_cast<KeySym>(0x01000000u | cp);
}

struct Stroke
{
    KeyCode code = 0;
    bool shift = false;
};

bool mapped(Display* dpy, KeySym sym, Stroke& stroke)
{
    const KeyCode code = XKeysymToKeycode(dpy, sym);
    if (code == 0)
    {
        return false;
    }
    for (int level = 0; level < 2; ++level)
    {
        if (XkbKeycodeToKeysym(dpy, code, 0, level) == sym)
        {
            stroke = { code, level == 1 };
            return true;
        }
    }
    return false;
}

std::vector<KeyCode> spareKeys(Display* dpy)
{
    int low = 0;
    int high = 0;
    int per = 0;
    XDisplayKeycodes(dpy, &low, &high);
    KeySym* map = XGetKeyboardMapping(dpy, static_cast<KeyCode>(low), high - low + 1, &per);
    std::vector<KeyCode> spare;
    if (map == nullptr)
    {
        return spare;
    }
    for (int code = low; code <= high; ++code)
    {
        const KeySym* row = map + (code - low) * per;
        if (std::all_of(row, row + per, [](KeySym sym) { return sym == NoSymbol; }))
        {
            spare.push_back(static_cast<KeyCode>(code));
        }
    }
    XFree(map);
    return spare;
}

} // namespace

std::string screenshot(Display* dpy, const std::string& path, int& width, int& height)
{
    XWindowAttributes attr{};
    const Window root = DefaultRootWindow(dpy);
    if (XGetWindowAttributes(dpy, root, &attr) == 0)
    {
        return "no screen";
    }
    XImage* image = XGetImage(dpy, root, 0, 0, static_cast<unsigned>(attr.width), static_cast<unsigned>(attr.height),
                              AllPlanes, ZPixmap);
    if (image == nullptr)
    {
        return "capture failed";
    }
    if (image->bits_per_pixel != 32 || image->red_mask != 0xFF0000 || image->green_mask != 0xFF00 ||
        image->blue_mask != 0xFF)
    {
        XDestroyImage(image);
        return "unsupported screen format";
    }
    width = image->width;
    height = image->height;
    std::vector<unsigned char> rgb(static_cast<size_t>(width) * static_cast<size_t>(height) * 3);
    size_t at = 0;
    for (int y = 0; y < height; ++y)
    {
        const char* row = image->data + static_cast<size_t>(y) * static_cast<size_t>(image->bytes_per_line);
        for (int x = 0; x < width; ++x)
        {
            uint32_t pixel = 0;
            std::memcpy(&pixel, row + x * 4, 4);
            rgb[at++] = static_cast<unsigned char>(pixel >> 16);
            rgb[at++] = static_cast<unsigned char>(pixel >> 8);
            rgb[at++] = static_cast<unsigned char>(pixel);
        }
    }
    XDestroyImage(image);

    // The page can show logged-in sites, so only the user may read the file.
    ::unlink(path.c_str());
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    FILE* file = fd >= 0 ? fdopen(fd, "wb") : nullptr;
    if (file == nullptr)
    {
        if (fd >= 0)
        {
            ::close(fd);
        }
        return "cannot write screenshot";
    }
    png_image png{};
    png.version = PNG_IMAGE_VERSION;
    png.width = static_cast<png_uint_32>(width);
    png.height = static_cast<png_uint_32>(height);
    png.format = PNG_FORMAT_RGB;
    png.flags = PNG_IMAGE_FLAG_FAST;
    const bool wrote = png_image_write_to_stdio(&png, file, 0, rgb.data(), 0, nullptr) != 0;
    const bool closed = std::fclose(file) == 0;
    return wrote && closed ? std::string() : std::string("cannot write screenshot");
}

std::string mouse(Display* dpy, int button, int x, int y)
{
    if (!hasXTest(dpy))
    {
        return "XTEST is not available";
    }
    if (button < 0 || button > 5)
    {
        return "bad button";
    }
    // Ask the server: the nested screen resizes with the window, DisplayWidth does not.
    XWindowAttributes attr{};
    if (XGetWindowAttributes(dpy, DefaultRootWindow(dpy), &attr) == 0 || x < 0 || y < 0 || x >= attr.width ||
        y >= attr.height)
    {
        return "position is outside the page";
    }
    const int screen = DefaultScreen(dpy);
    XTestFakeMotionEvent(dpy, screen, x, y, CurrentTime);
    if (button != 0)
    {
        XTestFakeButtonEvent(dpy, static_cast<unsigned>(button), True, CurrentTime);
        XTestFakeButtonEvent(dpy, static_cast<unsigned>(button), False, CurrentTime);
    }
    XSync(dpy, False);
    return {};
}

std::string typeText(Display* dpy, const std::string& text)
{
    if (!hasXTest(dpy))
    {
        return "XTEST is not available";
    }
    std::vector<uint32_t> points;
    if (!decodeUtf8(text, points))
    {
        return "text is not UTF-8";
    }
    // Characters the layout lacks each get their own spare key, all bound before
    // typing starts, so the browser never reads a key that has been rebound.
    std::vector<KeyCode> spare = spareKeys(dpy);
    std::map<KeySym, Stroke> strokes;
    size_t used = 0;
    for (const uint32_t cp : points)
    {
        const KeySym sym = keysymFor(cp);
        if (sym == NoSymbol)
        {
            return "text has a control character";
        }
        Stroke stroke;
        if (strokes.count(sym) != 0)
        {
            continue;
        }
        if (!mapped(dpy, sym, stroke))
        {
            if (used >= spare.size())
            {
                return "too many different characters; type it in parts";
            }
            KeySym pair[2] = { sym, sym };
            stroke = { spare[used++], false };
            XChangeKeyboardMapping(dpy, stroke.code, 2, pair, 1);
        }
        strokes[sym] = stroke;
    }
    XSync(dpy, False);
    if (used != 0)
    {
        usleep(100000);
    }
    focusLargest(dpy);
    for (const uint32_t cp : points)
    {
        const Stroke stroke = strokes[keysymFor(cp)];
        if (stroke.shift)
        {
            holdKey(dpy, XK_Shift_L, true);
        }
        tapKey(dpy, stroke.code);
        if (stroke.shift)
        {
            holdKey(dpy, XK_Shift_L, false);
        }
    }
    XSync(dpy, False);
    // Rebound keys stay bound until the browser has read them.
    if (used != 0)
    {
        usleep(100000);
        KeySym none[2] = { NoSymbol, NoSymbol };
        for (size_t i = 0; i < used; ++i)
        {
            XChangeKeyboardMapping(dpy, spare[i], 2, none, 1);
        }
        XSync(dpy, False);
    }
    return {};
}

std::string press(Display* dpy, const std::string& keyName, int mods)
{
    if (!hasXTest(dpy))
    {
        return "XTEST is not available";
    }
    static const std::map<std::string, const char*> alias = {
        { "enter", "Return" }, { "tab", "Tab" },       { "backspace", "BackSpace" }, { "escape", "Escape" },
        { "up", "Up" },        { "down", "Down" },     { "left", "Left" },           { "right", "Right" },
        { "insert", "Insert" }, { "delete", "Delete" }, { "home", "Home" },          { "end", "End" },
        { "pageup", "Prior" }, { "pagedown", "Next" }, { "f1", "F1" },               { "f2", "F2" },
        { "f3", "F3" },        { "f4", "F4" },         { "f5", "F5" },               { "f6", "F6" },
        { "f7", "F7" },        { "f8", "F8" },         { "f9", "F9" },               { "f10", "F10" },
        { "f11", "F11" },      { "f12", "F12" },
    };
    KeySym sym = NoSymbol;
    const auto it = alias.find(keyName);
    if (it != alias.end())
    {
        sym = XStringToKeysym(it->second);
    }
    else if (keyName.size() == 1 && keyName[0] >= 0x20 && keyName[0] < 0x7F)
    {
        sym = static_cast<KeySym>(keyName[0]);
    }
    else
    {
        sym = XStringToKeysym(keyName.c_str());
    }
    Stroke stroke;
    if (sym == NoSymbol || !mapped(dpy, sym, stroke))
    {
        return "unknown key";
    }
    if (mods < 0 || mods > 7)
    {
        return "bad modifiers";
    }
    focusLargest(dpy);
    const bool shift = stroke.shift || (mods & 1) != 0;
    const KeySym held[3] = { XK_Shift_L, XK_Alt_L, XK_Control_L };
    const bool down[3] = { shift, (mods & 2) != 0, (mods & 4) != 0 };
    for (int i = 0; i < 3; ++i)
    {
        if (down[i])
        {
            holdKey(dpy, held[i], true);
        }
    }
    tapKey(dpy, stroke.code);
    for (int i = 2; i >= 0; --i)
    {
        if (down[i])
        {
            holdKey(dpy, held[i], false);
        }
    }
    XSync(dpy, False);
    return {};
}

} // namespace h4ck_browser
