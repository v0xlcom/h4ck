#pragma once

#include <X11/Xlib.h>

#include <string>

// Screenshot and input on the Browser's private nested display. No Kit dependencies.
// Each function returns an empty string on success, or the error text.
namespace h4ck_browser
{
std::string screenshot(Display* dpy, const std::string& path, int& width, int& height);

// button: 0 move, 1 left, 2 middle, 3 right, 4 wheel up, 5 wheel down.
std::string mouse(Display* dpy, int button, int x, int y);

// text is UTF-8. Newline presses Return and tab presses Tab.
std::string typeText(Display* dpy, const std::string& text);

// keyName is a name such as enter or pageup, or an X keysym name. mods: shift 1, alt 2, ctrl 4.
std::string press(Display* dpy, const std::string& keyName, int mods);
}
