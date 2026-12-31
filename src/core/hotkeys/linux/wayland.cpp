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
        constexpr auto service = "org.freedesktop.portal.Desktop";
        constexpr auto desktop = "/org/freedesktop/portal/desktop";
        constexpr auto shortcuts = "org.freedesktop.portal.GlobalShortcuts";
        constexpr auto requests = "org.freedesktop.portal.Request";
        using Keys = std::vector<int>;
        using Bindings = std::map<std::string, std::variant<Keys, unsigned>>;

        // All portal callbacks and GTK key events run on the GTK main context.
        GDBusConnection *bus = nullptr;
        guint timer = 0, responses = 0, activations = 0;
        std::string session, pending;
        Bindings bindings;
        guint lockSignal = 0;
        GtkWindow *mainWindow = nullptr;

        std::string trigger(const Keys &keys)
        {
            std::string modifiers, base;
            for (int code : keys)
            {
                auto name = Globals::gHotKeys.waylandName(code);
                if (name == "Control_L" || name == "Control_R")
                    modifiers += "CTRL+";
                else if (name == "Shift_L" || name == "Shift_R")
                    modifiers += "SHIFT+";
                else if (name == "Alt_L" || name == "Alt_R")
                    modifiers += "ALT+";
                else if (name == "Super_L" || name == "Super_R")
                    modifiers += "LOGO+";
                else if (name.empty() || name.rfind("KEY_", 0) == 0 || !base.empty())
                    return {};
                else
                    base = name;
            }
            return base.empty() ? "" : modifiers + base;
        }

        // GTK reports the navigation symbol at level zero, even with Num Lock on.
        // Use the keypad digit for both the local key label and the portal.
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

        std::string layoutTrigger(unsigned layout)
        {
            return "ALT+KP_" + std::to_string(layout);
        }

        void selectLayout(unsigned layout)
        {
            if (Globals::gSettings.hotkeyLayout != layout)
            {
                Globals::gSettings.hotkeyLayout = layout;
                Globals::gGui->onSettingsChanged();
            }
        }

        void closeHandle(std::string &handle, const char *interface)
        {
            if (handle.empty())
                return;
            g_dbus_connection_call(bus, service, handle.c_str(), interface, "Close", nullptr, nullptr,
                                   G_DBUS_CALL_FLAGS_NONE, -1, nullptr, nullptr, nullptr);
            handle.clear();
        }

        void closeSession()
        {
            closeHandle(pending, requests);
            closeHandle(session, "org.freedesktop.portal.Session");
        }

        void request(const char *method, GVariantBuilder &options, GVariantBuilder *entries = nullptr)
        {
            // Subscribe before sending. A portal may emit Response before the method reply.
            static unsigned serial = 0;
            auto token = "soundux_" + std::to_string(++serial);
            std::string sender = g_dbus_connection_get_unique_name(bus) + 1;
            std::replace(sender.begin(), sender.end(), '.', '_');
            pending = std::string(desktop) + "/request/" + sender + "/" + token;
            g_variant_builder_add(&options, "{sv}", "handle_token", g_variant_new_string(token.c_str()));
            if (!entries)
                g_variant_builder_add(&options, "{sv}", "session_handle_token", g_variant_new_string(token.c_str()));
            auto *args = entries ? g_variant_new("(oa(sa{sv})sa{sv})", session.c_str(), entries, "", &options)
                                 : g_variant_new("(a{sv})", &options);
            g_dbus_connection_call(bus, service, desktop, shortcuts, method, args, G_VARIANT_TYPE("(o)"),
                G_DBUS_CALL_FLAGS_NONE, -1, nullptr,
                [](GObject *source, GAsyncResult *result, gpointer) {
                    GError *error = nullptr;
                    auto *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
                    if (reply)
                        g_variant_unref(reply);
                    else
                    {
                        g_warning("Wayland global shortcuts: %s", error->message);
                        g_error_free(error);
                    }
                }, nullptr);
        }

        void response(GDBusConnection *, const gchar *, const gchar *path, const gchar *, const gchar *,
                      GVariant *parameters, gpointer)
        {
            if (pending != path)
                return;
            pending.clear();
            guint status;
            GVariant *results;
            g_variant_get(parameters, "(u@a{sv})", &status, &results);
            if (status != 0)
            {
                g_message("Global shortcuts cancelled or denied (%u)", status);
                closeSession();
            }
            else if (session.empty())
            {
                const gchar *handle = nullptr;
                if (g_variant_lookup(results, "session_handle", "&s", &handle) && g_variant_is_object_path(handle))
                {
                    session = handle;
                    GVariantBuilder entries, options;
                    g_variant_builder_init(&entries, G_VARIANT_TYPE("a(sa{sv})"));
                    for (const auto &[id, action] : bindings)
                    {
                        GVariantBuilder properties;
                        g_variant_builder_init(&properties, G_VARIANT_TYPE_VARDICT);
                        const auto *layout = std::get_if<unsigned>(&action);
                        const auto description = layout ? "Soundux+ switch to layout " + std::to_string(*layout)
                            : "Soundux+ " + Globals::gHotKeys.getKeySequence(std::get<Keys>(action));
                        const auto preferred = layout ? layoutTrigger(*layout) : trigger(std::get<Keys>(action));
                        g_variant_builder_add(&properties, "{sv}", "description", g_variant_new_string(description.c_str()));
                        g_variant_builder_add(&properties, "{sv}", "preferred_trigger", g_variant_new_string(preferred.c_str()));
                        g_variant_builder_add(&entries, "(sa{sv})", id.c_str(), &properties);
                    }
                    g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
                    request("BindShortcuts", options, &entries);
                }
            }
            else
                g_message("Wayland global shortcut request completed");
            g_variant_unref(results);
        }

        void activated(GDBusConnection *, const gchar *, const gchar *, const gchar *, const gchar *,
                       GVariant *parameters, gpointer)
        {
            const gchar *handle, *id;
            g_variant_get_child(parameters, 0, "&o", &handle);
            g_variant_get_child(parameters, 1, "&s", &id);
            if (session != handle || !pending.empty())
                return;
            auto it = bindings.find(id);
            if (it == bindings.end())
                return;
            if (const auto *layout = std::get_if<unsigned>(&it->second))
                selectLayout(*layout);
            else
                Globals::gHotKeys.activateShortcut(std::get<Keys>(it->second));
        }
    }

    namespace
    {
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

        void stopSharing(bool restore = true)
        {
            if (watch)
                g_source_remove(watch);
            watch = 0;
            if (channel >= 0)
                close(channel);
            channel = -1;
            actions.clear();
            ready = false;
            if (restore)
                Globals::gHotKeys.refreshWayland();
        }

        gboolean keyboardReady(gint fd, GIOCondition condition, gpointer)
        {
            Shortcuts::Match event{};
            if ((condition & (G_IO_ERR | G_IO_HUP)) ||
                recv(fd, &event, sizeof(event), MSG_TRUNC) != sizeof(event))
            {
                sharingError = ready ? "Pass-through stopped. Check the keyboard and desktop session."
                                     : "Keyboard access cancelled or unavailable. Your desktop shortcuts are unchanged.";
                stopSharing();
                return G_SOURCE_REMOVE;
            }
            if (event.generation != generation || event.action > actions.size())
                return G_SOURCE_CONTINUE;
            if (!event.action)
            {
                ready = true;
                closeSession();
                bindings.clear();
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
                else
                    Globals::gHotKeys.activateShortcut(std::get<Keys>(action));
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
                stopSharing(false);
                return "Could not start the shortcut helper. Check that Polkit is installed.";
            }
            watch = g_unix_fd_add(channel, GIOCondition(G_IO_IN | G_IO_HUP | G_IO_ERR), keyboardReady, nullptr);
            return {};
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
            stopSharing();
            return {};
        }
        if (!bus || !mainWindow)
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
            "Keyboard access is sensitive. Only use a keyboard you trust. This replaces KDE shortcuts\n"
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
            if (response == GTK_RESPONSE_ACCEPT && bus && channel < 0)
            {
                const auto *path = gtk_combo_box_get_active_id(GTK_COMBO_BOX(data));
                sharingError = path ? startSharing(path) : "No keyboard found.";
            }
            gtk_widget_destroy(GTK_WIDGET(chooser));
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

    void Hotkeys::refreshWayland()
    {
        if (!bus)
            return;
        if (sharingWaylandKeys())
        {
            if (!updateActions())
            {
                sharingError = "Could not update keyboard shortcuts.";
                stopSharing(false);
            }
            if (ready)
                return;
        }
        Bindings next;
        if (Globals::gSettings.waylandGlobalHotkeys)
        {
            std::set<std::string> requested;
            for (unsigned layout = 0; layout < HotkeyLayoutCount; ++layout)
            {
                requested.emplace(layoutTrigger(layout));
                next.emplace("layout_" + std::to_string(layout), layout);
            }
            auto add = [&](const Keys &keys) {
                if (keys.empty())
                    return;
                auto preferred = trigger(keys);
                if (preferred.empty() || !requested.insert(preferred).second)
                    return;
                // A new ID prevents KDE restoring the old navigation-key assignment.
                std::string id = preferred.find("KP_") == std::string::npos ? "key" : "keypad";
                for (int key : keys)
                    id += "_" + std::to_string(key);
                next.emplace(id, keys);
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
        }
        if (next == bindings)
            return;
        // BindShortcuts can only be called once per portal session.
        closeSession();
        bindings = std::move(next);
        if (!bindings.empty())
        {
            GVariantBuilder options;
            g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
            request("CreateSession", options);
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
        if (!bus)
            return;
        lockSignal = g_dbus_connection_signal_subscribe(bus, "org.freedesktop.ScreenSaver",
            "org.freedesktop.ScreenSaver", "ActiveChanged", nullptr, nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
            [](GDBusConnection *, const gchar *, const gchar *, const gchar *, const gchar *, GVariant *args, gpointer) {
                gboolean locked;
                g_variant_get(args, "(b)", &locked);
                if (locked && sharingWaylandKeys())
                    stopSharing();
            }, nullptr, nullptr);
        responses = g_dbus_connection_signal_subscribe(bus, service, requests, "Response", nullptr, nullptr,
                                                      G_DBUS_SIGNAL_FLAGS_NONE, response, nullptr, nullptr);
        activations = g_dbus_connection_signal_subscribe(bus, service, shortcuts, "Activated", desktop, nullptr,
                                                        G_DBUS_SIGNAL_FLAGS_NONE, activated, nullptr, nullptr);
        refreshWayland();
        timer = g_timeout_add_seconds(2, [](gpointer) -> gboolean {
            Globals::gHotKeys.refreshWayland();
            return G_SOURCE_CONTINUE;
        }, nullptr);
    }

    void Hotkeys::stopWayland()
    {
        if (!bus)
            return;
        stopSharing(false);
        g_dbus_connection_signal_unsubscribe(bus, lockSignal);
        g_source_remove(timer);
        closeSession();
        bindings.clear();
        g_dbus_connection_signal_unsubscribe(bus, responses);
        g_dbus_connection_signal_unsubscribe(bus, activations);
        g_clear_object(&bus);
    }
}
#endif
