#if defined(__linux__)
#include <core/global/globals.hpp>
#include <gdk/gdkwayland.h>
#include <gtk/gtk.h>
#include <algorithm>
#include <map>
#include <string>

namespace Soundux::Objects
{
    const std::vector<int> &getLayoutHotkeys(const Sound &);
    namespace
    {
        constexpr auto service = "org.freedesktop.portal.Desktop";
        constexpr auto desktop = "/org/freedesktop/portal/desktop";
        constexpr auto shortcuts = "org.freedesktop.portal.GlobalShortcuts";
        constexpr auto requests = "org.freedesktop.portal.Request";
        using Keys = std::vector<int>;
        using Bindings = std::map<std::string, Keys>;

        // All portal callbacks and GTK key events run on the GTK main context.
        GDBusConnection *bus = nullptr;
        guint timer = 0, responses = 0, activations = 0;
        std::string session, pending;
        Bindings bindings;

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
                    for (const auto &[id, keys] : bindings)
                    {
                        GVariantBuilder properties;
                        g_variant_builder_init(&properties, G_VARIANT_TYPE_VARDICT);
                        auto description = "Soundux+ " + Globals::gHotKeys.getKeySequence(keys);
                        g_variant_builder_add(&properties, "{sv}", "description", g_variant_new_string(description.c_str()));
                        g_variant_builder_add(&properties, "{sv}", "preferred_trigger", g_variant_new_string(trigger(keys).c_str()));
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
            if (it != bindings.end())
                Globals::gHotKeys.activateShortcut(it->second);
        }
    }

    bool Hotkeys::useWayland() const
    {
        return GDK_IS_WAYLAND_DISPLAY(gdk_display_get_default());
    }

    std::string Hotkeys::waylandName(int code) const
    {
        GdkKeymapKey key{static_cast<guint>(code), 0, 0};
        auto value = gdk_keymap_lookup_key(gdk_keymap_get_for_display(gdk_display_get_default()), &key);
        const auto *name = value ? gdk_keyval_name(value) : nullptr;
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
        Bindings next;
        if (Globals::gSettings.waylandGlobalHotkeys)
        {
            auto add = [&](const Keys &keys) {
                if (keys.empty())
                    return;
                std::string id = "key";
                for (int key : keys)
                    id += "_" + std::to_string(key);
                if (bindings.count(id) || !trigger(keys).empty())
                    next.emplace(id, keys);
            };
            add(Globals::gSettings.stopHotkey);
            add(Globals::gSettings.randomPitchHotkey);
            add(Globals::gSettings.rollingRecordingHotkey);
            auto sounds = Globals::gSounds.scoped();
            for (const auto &entry : *sounds)
                add(getLayoutHotkeys(entry.second.get()));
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
            auto key = +[](GtkWidget *, GdkEventKey *event, gpointer) -> gboolean {
                if (event->type == GDK_KEY_PRESS)
                    Globals::gHotKeys.onKeyDown(event->hardware_keycode);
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
        g_source_remove(timer);
        closeSession();
        bindings.clear();
        g_dbus_connection_signal_unsubscribe(bus, responses);
        g_dbus_connection_signal_unsubscribe(bus, activations);
        g_clear_object(&bus);
    }
}
#endif
