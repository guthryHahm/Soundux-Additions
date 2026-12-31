#if defined(__linux__)
#include <core/global/globals.hpp>
#include <gdk/gdkwayland.h>
#include <gtk/gtk.h>
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <variant>
#include "passthrough.hpp"
#include "shortcut_protocol.hpp"
#include <glib-unix.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <filesystem>
#include <fstream>

namespace Soundux::Objects
{
    namespace
    {
        using Keys = std::vector<int>;
        GDBusConnection *bus = nullptr;
        guint timer = 0, lockSignal = 0;
        GtkWindow *mainWindow = nullptr;
        std::atomic<bool> blocked{false};

        // GTK reports the navigation symbol at level zero, even with Num Lock on.
        guint keypadSymbol(guint value)
        {
            switch (value)
            {
            case GDK_KEY_KP_Insert: return GDK_KEY_KP_0;
            case GDK_KEY_KP_End: return GDK_KEY_KP_1;
            case GDK_KEY_KP_Down: return GDK_KEY_KP_2;
            case GDK_KEY_KP_Page_Down: return GDK_KEY_KP_3;
            case GDK_KEY_KP_Left: return GDK_KEY_KP_4;
            case GDK_KEY_KP_Begin: return GDK_KEY_KP_5;
            case GDK_KEY_KP_Right: return GDK_KEY_KP_6;
            case GDK_KEY_KP_Home: return GDK_KEY_KP_7;
            case GDK_KEY_KP_Up: return GDK_KEY_KP_8;
            case GDK_KEY_KP_Page_Up: return GDK_KEY_KP_9;
            case GDK_KEY_KP_Delete: return GDK_KEY_KP_Decimal;
            default: return value;
            }
        }

        void selectLayout(unsigned layout)
        {
            if (Globals::gSettings.hotkeyLayout != layout)
            {
                Globals::gSettings.hotkeyLayout = layout;
                Globals::gGui->onSettingsChanged();
            }
        }

        using Actions = std::map<Shortcuts::Chord, std::variant<Keys, unsigned>>;
        Actions sharedActions()
        {
            Actions actions;
            for (unsigned i = 0; i < Shortcuts::keypad.size(); ++i)
                for (auto alt : {KEY_LEFTALT, KEY_RIGHTALT})
                    actions.emplace(Shortcuts::Chord{static_cast<uint16_t>(alt),
                        static_cast<uint16_t>(Shortcuts::keypad[i])}, i);

            auto add = [&](const Keys &keys) {
                Shortcuts::Chord chord{};
                if (keys.empty() || keys.size() > chord.size())
                    return;
                for (std::size_t i = 0; i < keys.size(); ++i)
                {
                    auto code = keys[i] - static_cast<int>(Shortcuts::offset);
                    if (code <= 0 || code >= BTN_MISC)
                        return;
                    chord[i] = static_cast<uint16_t>(code);
                }
                actions.emplace(chord, keys);
            };
            add(Globals::gSettings.stopHotkey);
            add(Globals::gSettings.randomPitchHotkey);
            add(Globals::gSettings.rollingRecordingHotkey);
            auto sounds = Globals::gSounds.scoped();
            for (const auto &entry : *sounds)
            {
                const auto &sound = entry.second.get();
                if (sound.hotkeyLayouts.empty())
                    add(sound.hotkeys);
                for (const auto &keys : sound.hotkeyLayouts)
                    add(keys);
            }
            return actions;
        }

        int channel = -1;
        guint watch = 0;
        bool ready = false;
        std::string sharingError;
        std::string selectedKeyboard;

        std::filesystem::path keyboardPreference()
        {
            return std::filesystem::path(g_get_user_config_dir()) / "Soundux" / "keyboard-device";
        }

        Actions actions;
        std::uint32_t generation = 0;

        bool updateActions()
        {
            auto next = sharedActions();
            if (actions == next)
                return true;
            if (next.size() > Shortcuts::maxBindings)
                return false;
            Shortcuts::Update message{};
            message.generation = ++generation;
            for (const auto &item : next)
                message.chords[message.count++] = item.first;
            if (send(channel, &message, sizeof(message), MSG_NOSIGNAL | MSG_DONTWAIT) != sizeof(message))
                return false;
            actions = std::move(next);
            return true;
        }

        void requireKeyboard();
        void showRecovery();

        gboolean keyboardReady(gint fd, GIOCondition condition, gpointer)
        {
            Shortcuts::Match event{};
            const auto received = recv(fd, &event, sizeof(event), MSG_TRUNC | MSG_DONTWAIT);
            // Older helpers send just generation and action.
            if ((condition & (G_IO_ERR | G_IO_HUP)) ||
                (received != sizeof(event) && received != 2 * sizeof(std::uint32_t)))
            {
                sharingError = ready ? "Pass-through stopped. Check the keyboard and desktop session."
                                     : "Keyboard access was cancelled or unavailable.";
                Globals::gHotKeys.stopSharing();
                return G_SOURCE_REMOVE;
            }
            if (event.generation != generation || event.action > actions.size())
                return G_SOURCE_CONTINUE;
            if (!event.action)
            {
                ready = true;
                blocked = false;
                if (mainWindow)
                    gtk_widget_set_sensitive(GTK_WIDGET(mainWindow), TRUE);
            }
            else if (ready && mainWindow && !gtk_window_is_active(mainWindow))
            {
                // An authorized device may be a secondary interface that never
                // produces typing events. Remember it only after a real match.
                if (!selectedKeyboard.empty())
                {
                    g_file_set_contents(keyboardPreference().c_str(), selectedKeyboard.c_str(), -1, nullptr);
                    selectedKeyboard.clear();
                }
                const auto &action = std::next(actions.begin(), event.action - 1)->second;
                if (const auto *layout = std::get_if<unsigned>(&action))
                    selectLayout(*layout);
                else if (!event.includes(event.action - 1))
                    Globals::gHotKeys.activateShortcut(std::get<Keys>(action));
                else
                {
                    Keys keys;
                    unsigned index = 0;
                    for (const auto &item : actions)
                    {
                        if (!event.includes(index++))
                            continue;
                        for (int key : std::get<Keys>(item.second))
                            if (std::find(keys.begin(), keys.end(), key) == keys.end())
                                keys.push_back(key);
                    }
                    // A non-key prevents a subset from becoming a false exact match.
                    keys.push_back(-1);
                    Globals::gHotKeys.activateShortcut(keys);
                }
            }
            return G_SOURCE_CONTINUE;
        }

        std::string startSharing(const char *path)
        {
            struct stat info{};
            if (lstat(Shortcuts::helper, &info) || !S_ISREG(info.st_mode) || info.st_uid ||
                (info.st_mode & (S_IWGRP | S_IWOTH)) || access(Shortcuts::helper, X_OK))
                return "Install the administrator-owned Soundux+ shortcut helper first.";
            int pair[2];
            if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair))
                return "Could not create the private shortcut channel.";
            auto *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
            g_subprocess_launcher_take_stdin_fd(launcher, pair[1]);
            auto *process = g_subprocess_launcher_spawn(launcher, nullptr, "/usr/bin/pkexec",
                "--disable-internal-agent", Shortcuts::helper, path, nullptr);
            g_object_unref(launcher);
            selectedKeyboard = path;
            channel = pair[0];
            const bool launched = process != nullptr;
            g_clear_object(&process);
            if (!launched || !updateActions())
            {
                Globals::gHotKeys.stopSharing(false);
                return "Could not start the shortcut helper. Check that Polkit is installed.";
            }
            watch = g_unix_fd_add(channel, GIOCondition(G_IO_IN | G_IO_HUP | G_IO_ERR), keyboardReady, nullptr);
            return {};
        }
    }

    bool keyboardPlaybackBlocked() { return blocked; }
    void Hotkeys::stopSharing(bool recover)
    {
        if (watch)
            g_source_remove(watch);
        watch = 0;
        if (channel >= 0)
            close(channel);
        channel = -1;
        actions.clear();
        const bool wasReady = ready;
        ready = false;
        if (recover && Globals::gSettings.requireWaylandKeyboard && mainWindow)
        {
            blocked = true;
            gtk_widget_set_sensitive(GTK_WIDGET(mainWindow), FALSE);
            if (wasReady)
                Globals::gGui->stopSounds(true);
            showRecovery();
        }
    }

    bool sharingWaylandKeys() { return channel >= 0; }
    std::string waylandSharingStatus()
    {
        return channel >= 0 && !ready ? "Waiting for keyboard authorization…" : sharingError;
    }

    std::string configureWaylandSharing()
    {
        sharingError.clear();
        if (sharingWaylandKeys())
        {
            Globals::gHotKeys.stopSharing();
            return {};
        }
        if (!mainWindow)
            return sharingError = "Pass-through requires an active Wayland session.";

        static GtkWidget *dialog = nullptr;
        if (dialog)
        {
            gtk_window_present(GTK_WINDOW(dialog));
            return {};
        }
        dialog = gtk_dialog_new_with_buttons("Pass keys through", mainWindow,
            GtkDialogFlags(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
            "Cancel", GTK_RESPONSE_CANCEL, "Use selected keyboard", GTK_RESPONSE_ACCEPT, nullptr);
        auto *content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
        gtk_container_set_border_width(GTK_CONTAINER(content), 16);
        auto *description = gtk_label_new("Authorize one keyboard for this session. Only matched shortcuts are sent to Soundux+.\n"
            "Keyboard access is sensitive. Only use a keyboard you trust. Access lasts\n"
            "until you turn it off, lock the screen or quit Soundux+.");
        gtk_container_add(GTK_CONTAINER(content), description);
        auto *devices = GTK_COMBO_BOX_TEXT(gtk_combo_box_text_new());
        std::error_code error;
        std::string previous;
        std::ifstream preference(keyboardPreference());
        std::getline(preference, previous);
        std::map<std::filesystem::path, std::string> paths;
        for (const auto &entry : std::filesystem::directory_iterator("/dev/input/by-path", error))
        {
            auto path = entry.path().string();
            if (path.size() < 10 || path.compare(path.size() - 10, 10, "-event-kbd") != 0)
                continue;
            auto device = std::filesystem::canonical(entry.path(), error);
            if (error)
                continue;
            auto &chosen = paths[device];
            if (chosen.empty() || path == previous || (chosen != previous && path < chosen))
                chosen = path;
        }
        for (const auto &[device, path] : paths)
        {
            const auto node = device.filename();
            std::ifstream input(std::filesystem::path("/sys/class/input") / node / "device/name");
            std::string name;
            std::getline(input, name);
            if (name.empty() || !g_utf8_validate(name.c_str(), -1, nullptr))
                name = std::filesystem::path(path).filename().string();
            const auto label = name + " (" + node.string() + ")";
            gtk_combo_box_text_append(devices, path.c_str(), label.c_str());
        }
        gtk_container_add(GTK_CONTAINER(content), GTK_WIDGET(devices));
        if (previous.empty() || !gtk_combo_box_set_active_id(GTK_COMBO_BOX(devices), previous.c_str()))
            gtk_combo_box_set_active(GTK_COMBO_BOX(devices), 0);
        gtk_widget_set_sensitive(gtk_dialog_get_widget_for_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT),
                                 !paths.empty());
        // Return to WebKit before showing the chooser. A nested GTK loop here
        // can re-enter the webview bridge while it holds its functions mutex.
        g_object_add_weak_pointer(G_OBJECT(dialog), reinterpret_cast<gpointer *>(&dialog));
        g_signal_connect(dialog, "response", G_CALLBACK(+[](GtkDialog *chooser, gint response, gpointer data) {
            if (response == GTK_RESPONSE_ACCEPT && mainWindow && channel < 0)
            {
                const auto *path = gtk_combo_box_get_active_id(GTK_COMBO_BOX(data));
                sharingError = path ? startSharing(path) : "No keyboard found.";
            }
            gtk_widget_destroy(GTK_WIDGET(chooser));
            if (blocked && channel < 0 && mainWindow)
                showRecovery();
        }), devices);
        gtk_widget_show_all(dialog);
        return {};
    }

    bool Hotkeys::useWayland() const
    {
        return GDK_IS_WAYLAND_DISPLAY(gdk_display_get_default());
    }

    std::string Hotkeys::waylandName(int code) const
    {
        GdkKeymapKey key{static_cast<guint>(code), 0, 0};
        auto value = gdk_keymap_lookup_key(gdk_keymap_get_for_display(gdk_display_get_default()), &key);
        const auto *name = value ? gdk_keyval_name(keypadSymbol(value)) : nullptr;
        return name ? name : "KEY_" + std::to_string(code);
    }

    void Hotkeys::activateShortcut(const Keys &keys)
    {
        if (notify || keys.empty())
            return;
        // Dispatch the complete chord once, without firing its individual keys.
        auto local = std::move(pressedKeys);
        pressedKeys.assign(keys.begin(), keys.end() - 1);
        onKeyDown(keys.back());
        pressedKeys = std::move(local);
    }

    namespace
    {
        void showRecovery()
        {
            if (!mainWindow || !blocked)
                return;
            auto *dialog = gtk_message_dialog_new(mainWindow,
                GtkDialogFlags(GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT),
                GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE, "Pass-through is required for playback");
            gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s",
                sharingError.empty() ? "Authorize your keyboard to resume Soundux+." : sharingError.c_str());
            gtk_dialog_add_buttons(GTK_DIALOG(dialog), "Quit", GTK_RESPONSE_CLOSE, "Choose keyboard…",
                                   GTK_RESPONSE_APPLY, "Retry", GTK_RESPONSE_ACCEPT, nullptr);
            g_signal_connect(dialog, "response", G_CALLBACK(+[](GtkDialog *widget, gint response, gpointer) {
                gtk_widget_destroy(GTK_WIDGET(widget));
                if (!mainWindow)
                    return;
                if (response == GTK_RESPONSE_ACCEPT)
                    requireKeyboard();
                else if (response == GTK_RESPONSE_APPLY)
                    configureWaylandSharing();
                else
                    gtk_widget_destroy(GTK_WIDGET(mainWindow));
            }), nullptr);
            gtk_widget_show_all(dialog);
        }

        void requireKeyboard()
        {
            blocked = true;
            gtk_widget_set_sensitive(GTK_WIDGET(mainWindow), FALSE);
            std::string previous;
            std::ifstream preference(keyboardPreference());
            std::getline(preference, previous);
            if (previous.empty() || access(previous.c_str(), F_OK))
            {
                configureWaylandSharing();
                return;
            }
            sharingError = startSharing(previous.c_str());
            if (!sharingError.empty())
                showRecovery();
        }
    }

    void Hotkeys::startWayland()
    {
        auto *windows = gtk_window_list_toplevels();
        for (auto *item = windows; item; item = item->next)
        {
            auto *window = GTK_WINDOW(item->data);
            if (g_strcmp0(gtk_window_get_title(window), "Soundux") != 0)
                continue;
            mainWindow = window;
            g_object_add_weak_pointer(G_OBJECT(window), reinterpret_cast<gpointer *>(&mainWindow));
            auto key = +[](GtkWidget *, GdkEventKey *event, gpointer) -> gboolean {
                if (event->type == GDK_KEY_PRESS)
                {
                    const auto symbol = keypadSymbol(event->keyval);
                    if (!Globals::gHotKeys.notify && (event->state & GDK_MOD1_MASK) &&
                        symbol >= GDK_KEY_KP_0 && symbol <= GDK_KEY_KP_9)
                    {
                        selectLayout(symbol - GDK_KEY_KP_0);
                        return TRUE;
                    }
                    Globals::gHotKeys.onKeyDown(event->hardware_keycode);
                }
                else
                    Globals::gHotKeys.onKeyUp(event->hardware_keycode);
                return FALSE;
            };
            g_signal_connect(window, "key-press-event", G_CALLBACK(key), nullptr);
            g_signal_connect(window, "key-release-event", G_CALLBACK(key), nullptr);
            g_signal_connect(window, "focus-out-event", G_CALLBACK(+[](GtkWidget *, GdkEventFocus *, gpointer) -> gboolean {
                Globals::gHotKeys.pressedKeys.clear();
                return FALSE;
            }), nullptr);
        }
        g_list_free(windows);
        bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
        if (bus)
            lockSignal = g_dbus_connection_signal_subscribe(bus, "org.freedesktop.ScreenSaver",
            "org.freedesktop.ScreenSaver", "ActiveChanged", nullptr, nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
            [](GDBusConnection *, const gchar *, const gchar *, const gchar *, const gchar *, GVariant *args, gpointer) {
                gboolean locked;
                g_variant_get(args, "(b)", &locked);
                if (locked && sharingWaylandKeys())
                {
                    sharingError = "Pass-through ended when the screen locked.";
                    Globals::gHotKeys.stopSharing();
                }
            }, nullptr, nullptr);
        timer = g_timeout_add_seconds(2, [](gpointer) -> gboolean {
            if (sharingWaylandKeys() && !updateActions())
            {
                sharingError = "Could not update keyboard shortcuts.";
                Globals::gHotKeys.stopSharing();
            }
            return G_SOURCE_CONTINUE;
        }, nullptr);
        if (mainWindow && Globals::gSettings.requireWaylandKeyboard)
            requireKeyboard();
    }

    void Hotkeys::stopWayland()
    {
        stopSharing(false);
        if (timer)
            g_source_remove(timer);
        if (bus)
        {
            g_dbus_connection_signal_unsubscribe(bus, lockSignal);
            g_clear_object(&bus);
        }
    }
}
#endif
