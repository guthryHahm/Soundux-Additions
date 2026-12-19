#if defined(__linux__) && __has_include(<X11/Xlib.h>)
#include "../hotkeys.hpp"
#include <X11/X.h>
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/extensions/XI2.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XTest.h>
#include <chrono>
#include <cstdlib>
#include <fancy.hpp>
#include <thread>
#include <poll.h>

using namespace std::chrono_literals;

namespace Soundux::Objects
{
    Display *display;
    void Hotkeys::listen()
    {
        if (usesWayland())
        {
            listenWayland();
            return;
        }
        auto *displayenv = std::getenv("DISPLAY"); // NOLINT
        auto *x11Display = XOpenDisplay(displayenv);

        if (!x11Display)
        {
            Fancy::fancy.logTime().warning() << "DISPLAY is not set, defaulting to :0" << std::endl;
            if (!(x11Display = XOpenDisplay(":0")))
            {
                Fancy::fancy.logTime().failure() << "Could not open X11 Display" << std::endl;
                return;
            }
        }
        else
        {
            Fancy::fancy.logTime().message() << "Using DISPLAY " << displayenv << std::endl;
        }
        display = x11Display;

        int major_op = 0, event_rtn = 0, ext_rtn = 0;
        if (!XQueryExtension(display, "XInputExtension", &major_op, &event_rtn, &ext_rtn))
        {
            Fancy::fancy.logTime().failure() << "Failed to find XInputExtension" << std::endl;
            return;
        }

        Window root = DefaultRootWindow(display); // NOLINT

        XIEventMask mask;
        mask.deviceid = XIAllMasterDevices;
        mask.mask_len = XIMaskLen(XI_LASTEVENT);
        mask.mask = static_cast<unsigned char *>(calloc(mask.mask_len, sizeof(char)));

        XISetMask(mask.mask, XI_RawKeyPress);
        XISetMask(mask.mask, XI_RawKeyRelease);
        XISetMask(mask.mask, XI_RawButtonPress);
        XISetMask(mask.mask, XI_RawButtonRelease);
        XISelectEvents(display, root, &mask, 1);

        XSync(display, 0);
        free(mask.mask);

        while (!kill)
        {
            if (XPending(display) != 0)
            {
                XEvent event;
                XNextEvent(display, &event);
                auto *cookie = reinterpret_cast<XGenericEventCookie *>(&event.xcookie);

                const bool hasData = XGetEventData(display, cookie);
                if (hasData && cookie->type == GenericEvent && cookie->extension == major_op &&
                    (cookie->evtype == XI_RawKeyPress || cookie->evtype == XI_RawKeyRelease ||
                     cookie->evtype == XI_RawButtonPress || cookie->evtype == XI_RawButtonRelease))
                {
                    auto *data = reinterpret_cast<XIRawEvent *>(cookie->data);
                    auto key = data->detail;

                    if (key != 1 && (cookie->evtype == XI_RawKeyPress || cookie->evtype == XI_RawButtonPress))
                    {
                        onKeyDown(key);
                    }
                    else if (key != 1 && (cookie->evtype == XI_RawKeyRelease || cookie->evtype == XI_RawButtonRelease))
                    {
                        onKeyUp(key);
                    }
                }
                if (hasData)
                    XFreeEventData(display, cookie);
            }
            else
            {
                pollfd input{ConnectionNumber(display), POLLIN, 0};
                poll(&input, 1, 100);
            }
        }
    }

    int Hotkeys::getLayoutShortcut(int key) const
    {
        if (!display)
            return -1;

        const auto leftAlt = XKeysymToKeycode(display, XK_Alt_L);
        bool altPressed = false;
        for (const auto pressed : pressedKeys)
            altPressed |= leftAlt != 0 && pressed == leftAlt;
        if (!altPressed)
            return -1;

        // XKB may put the numeric keypad symbol in either level.
        for (int level = 0; level < 2; ++level)
        {
            const auto symbol = XkbKeycodeToKeysym(display, key, 0, level);
            if (symbol >= XK_KP_0 && symbol <= XK_KP_9)
                return static_cast<int>(symbol - XK_KP_0);
        }
        return -1;
    }

    std::string Hotkeys::getKeyName(const int &key)
    {
        constexpr int waylandKey = 0x10000000;
        if (key & waylandKey)
        {
            const auto *name = XKeysymToString(static_cast<KeySym>(key & ~waylandKey));
            return name ? name : "KEY_" + std::to_string(key);
        }
        // TODO(curve): There is no Keysym for the mouse buttons and I couldn't find any way to get the name for the
        // mouse buttons so they'll just be named KEY_1 (1 is the Keycode). Maybe someone will be able to help me but I
        // just can't figure it out

        if (!display)
            return "KEY_" + std::to_string(key);
        KeySym s = XkbKeycodeToKeysym(display, key, 0, 0);

        if (s == NoSymbol)
        {
            return "KEY_" + std::to_string(key);
        }

        auto *str = XKeysymToString(s);
        if (str == nullptr)
        {
            return "KEY_" + std::to_string(key);
        }

        return str;
    }

    void Hotkeys::stop()
    {
        kill = true;
        if (listener.joinable())
            listener.join();
    }

    void Hotkeys::pressKeys(const std::vector<int> &keys)
    {
        if (!display)
            return;
        keysToPress = keys;
        for (const auto &key : keys)
        {
            XTestFakeKeyEvent(display, key, True, 0);
        }
    }

    void Hotkeys::releaseKeys(const std::vector<int> &keys)
    {
        if (!display)
            return;
        keysToPress.clear();
        for (const auto &key : keys)
        {
            XTestFakeKeyEvent(display, key, False, 0);
        }
    }
} // namespace Soundux::Objects

#endif
