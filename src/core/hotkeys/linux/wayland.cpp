#if defined(__linux__)
#include "../hotkeys.hpp"
#include <core/global/globals.hpp>
#include <helper/misc/misc.hpp>
#include <gdk/gdk.h>
#include <gio/gio.h>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <map>
#include <utility>

namespace Soundux::Objects
{
    namespace
    {
        constexpr int WaylandKey = 0x10000000;
        constexpr auto Portal = "org.freedesktop.portal.Desktop";
        constexpr auto PortalPath = "/org/freedesktop/portal/desktop";
        constexpr auto Shortcuts = "org.freedesktop.portal.GlobalShortcuts";
        using Variant = std::unique_ptr<GVariant, decltype(&g_variant_unref)>;

        std::string triggerFor(const std::vector<int> &keys)
        {
            bool ctrl = false, alt = false, shift = false, logo = false;
            std::string trigger;
            for (const auto key : keys)
            {
                if (!(key & WaylandKey))
                    return {};
                const auto *name = gdk_keyval_name(key & ~WaylandKey);
                if (!name)
                    return {};
                const std::string keyName(name);
                if (keyName == "Control_L" || keyName == "Control_R")
                    ctrl = true;
                else if (keyName == "Alt_L" || keyName == "Alt_R")
                    alt = true;
                else if (keyName == "Shift_L" || keyName == "Shift_R")
                    shift = true;
                else if (keyName == "Super_L" || keyName == "Super_R")
                    logo = true;
                else if (trigger.empty())
                    trigger = keyName;
                else
                    return {};
            }
            if (trigger.empty())
                return {};
            return std::string(ctrl ? "CTRL+" : "") + (alt ? "ALT+" : "") +
                   (shift ? "SHIFT+" : "") + (logo ? "LOGO+" : "") + trigger;
        }
    }

    bool Hotkeys::usesWayland()
    {
        const auto *session = std::getenv("XDG_SESSION_TYPE");
        if (session && *session)
            return std::string(session) == "wayland";
        const auto *displayName = std::getenv("WAYLAND_DISPLAY");
        return displayName && *displayName;
    }

    void Hotkeys::captureWaylandShortcut(const std::vector<std::string> &names)
    {
        if (!usesWayland() || !notify)
            return;
        std::vector<int> keys;
        for (const auto &name : names)
        {
            const auto key = gdk_keyval_from_name(name.c_str());
            if (key == GDK_KEY_VoidSymbol)
                return;
            keys.push_back(static_cast<int>(gdk_keyval_to_lower(key)) | WaylandKey);
        }
        if (!triggerFor(keys).empty() && notify.exchange(false))
            Globals::gGui->onHotKeyReceived(keys);
    }

    void Hotkeys::configureWaylandShortcuts()
    {
        if (!usesWayland())
            return;
        std::map<std::string, Shortcut> bindings;
        const auto add = [&](const std::vector<int> &keys, const std::string &description) {
            const auto trigger = triggerFor(keys);
            if (!trigger.empty())
                bindings.try_emplace(trigger, Shortcut{"key-" + trigger, description, trigger, keys});
        };
        add(Globals::gSettings.stopHotkey, "Stop sounds");
        add(Globals::gSettings.randomPitchHotkey, "Toggle random pitch");
        add(Globals::gSettings.rollingRecordingHotkey, "Save rolling recording");
        for (const auto &tab : Globals::gData.getTabs())
        {
            for (const auto &sound : tab.sounds)
            {
                add(sound.hotkeys, sound.name);
                for (const auto &keys : sound.hotkeyLayouts)
                    add(keys, sound.name);
            }
        }

        std::vector<Shortcut> shortcuts;
        for (int layout = 0; layout < static_cast<int>(HotkeyLayoutCount); ++layout)
        {
            shortcuts.push_back({"layout-" + std::to_string(layout),
                                 "Select layout " + std::to_string(layout),
                                 "ALT+KP_" + std::to_string(layout), {}, layout});
        }
        for (auto &entry : bindings)
            shortcuts.push_back(std::move(entry.second));

        std::lock_guard<std::mutex> lock(portalMutex);
        if (shortcuts.size() == portalShortcuts.size() &&
            std::equal(shortcuts.begin(), shortcuts.end(), portalShortcuts.begin(),
                       [](const auto &a, const auto &b) { return a.id == b.id && a.keys == b.keys; }))
            return;
        portalShortcuts = std::move(shortcuts);
        portalRefresh = true;
    }

    void Hotkeys::listenWayland()
    {
        using namespace std::chrono_literals;
        auto *loop = g_main_context_new();
        g_main_context_push_thread_default(loop);
        auto *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
        if (!bus)
        {
            Helpers::logTiming("WAYLAND_SHORTCUTS session bus unavailable");
            g_main_context_pop_thread_default(loop);
            g_main_context_unref(loop);
            return;
        }
        if (!std::getenv("FLATPAK_ID"))
        {
            GVariantBuilder options;
            g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
            // Older portal versions do not provide Registry.
            Variant registration(g_dbus_connection_call_sync(
                bus, Portal, PortalPath, "org.freedesktop.host.portal.Registry", "Register",
                g_variant_new("(sa{sv})", "io.github.Soundux", &options), nullptr,
                G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, nullptr), g_variant_unref);
        }

        struct State
        {
            Hotkeys *hotkeys;
            std::string session;
            std::vector<Shortcut> shortcuts;
        } state{this, {}, {}};
        const auto subscription = g_dbus_connection_signal_subscribe(
            bus, Portal, Shortcuts, "Activated", PortalPath, nullptr, G_DBUS_SIGNAL_FLAGS_NONE,
            [](GDBusConnection *, const gchar *, const gchar *, const gchar *, const gchar *,
               GVariant *parameters, gpointer data) {
                auto &active = *static_cast<State *>(data);
                const gchar *session, *id;
                g_variant_get_child(parameters, 0, "&o", &session);
                g_variant_get_child(parameters, 1, "&s", &id);
                if (active.session != session || active.hotkeys->notify || active.hotkeys->kill)
                    return;
                for (const auto &shortcut : active.shortcuts)
                {
                    if (shortcut.id != id)
                        continue;
                    if (shortcut.layout >= 0)
                    {
                        Globals::gSettings.hotkeyLayout = static_cast<std::uint32_t>(shortcut.layout);
                        Globals::gGui->onSettingsChanged();
                    }
                    else
                        active.hotkeys->activateKeys(shortcut.keys);
                    return;
                }
            }, &state, nullptr);

        const auto close = [&](const std::string &path, const char *interface) {
            if (!path.empty())
                g_dbus_connection_call(bus, Portal, path.c_str(), interface, "Close", nullptr, nullptr,
                                       G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, nullptr, nullptr);
        };
        const auto call = [&](const char *method, GVariant *arguments) {
            GError *error = nullptr;
            Variant result(g_dbus_connection_call_sync(bus, Portal, PortalPath, Shortcuts, method, arguments,
                               G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 2500, nullptr, &error),
                           g_variant_unref);
            if (error)
            {
                Helpers::logTiming(std::string("WAYLAND_SHORTCUTS ") + method + ": " + error->message);
                g_error_free(error);
            }
            return result;
        };

        std::string sender = g_dbus_connection_get_unique_name(bus) + 1;
        std::replace(sender.begin(), sender.end(), '.', '_');
        unsigned counter = 0;
        const auto request = [&](const char *method, auto makeArguments) {
            const auto token = "soundux_" + std::to_string(++counter);
            const auto path = "/org/freedesktop/portal/desktop/request/" + sender + "/" + token;
            Variant response(nullptr, g_variant_unref);
            const auto signal = g_dbus_connection_signal_subscribe(
                bus, Portal, "org.freedesktop.portal.Request", "Response", path.c_str(), nullptr,
                G_DBUS_SIGNAL_FLAGS_NONE, [](GDBusConnection *, const gchar *, const gchar *, const gchar *,
                    const gchar *, GVariant *value, gpointer data) {
                    static_cast<Variant *>(data)->reset(g_variant_ref(value));
                }, &response, nullptr);
            const auto handle = call(method, makeArguments(token));
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(5);
            while (handle && !response && !kill && std::chrono::steady_clock::now() < deadline)
            {
                g_main_context_iteration(loop, false);
                std::this_thread::sleep_for(10ms);
            }
            g_dbus_connection_signal_unsubscribe(bus, signal);
            if (handle && !response)
                close(path, "org.freedesktop.portal.Request");
            return response;
        };

        while (!kill)
        {
            bool refresh;
            {
                std::lock_guard<std::mutex> lock(portalMutex);
                refresh = std::exchange(portalRefresh, false);
                if (refresh)
                    state.shortcuts = portalShortcuts;
            }
            if (refresh)
            {
                close(state.session, "org.freedesktop.portal.Session");
                state.session.clear();
                auto response = request("CreateSession", [](const auto &token) {
                    GVariantBuilder options;
                    g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
                    g_variant_builder_add(&options, "{sv}", "handle_token", g_variant_new_string(token.c_str()));
                    g_variant_builder_add(&options, "{sv}", "session_handle_token",
                                          g_variant_new_string(token.c_str()));
                    return g_variant_new("(a{sv})", &options);
                });
                guint32 status = 2;
                if (response)
                {
                    const gchar *session = nullptr;
                    g_variant_get_child(response.get(), 0, "u", &status);
                    Variant results(g_variant_get_child_value(response.get(), 1), g_variant_unref);
                    if (status == 0 && (g_variant_lookup(results.get(), "session_handle", "&s", &session) ||
                                        g_variant_lookup(results.get(), "session_handle", "&o", &session)))
                        state.session = session;
                }
                if (!state.session.empty() && !kill)
                {
                    response = request("BindShortcuts", [&](const auto &token) {
                        GVariantBuilder bindings, options;
                        g_variant_builder_init(&bindings, G_VARIANT_TYPE("a(sa{sv})"));
                        for (const auto &shortcut : state.shortcuts)
                        {
                            GVariantBuilder properties;
                            g_variant_builder_init(&properties, G_VARIANT_TYPE_VARDICT);
                            g_variant_builder_add(&properties, "{sv}", "description",
                                                  g_variant_new_string(shortcut.description.c_str()));
                            g_variant_builder_add(&properties, "{sv}", "preferred_trigger",
                                                  g_variant_new_string(shortcut.trigger.c_str()));
                            g_variant_builder_add(&bindings, "(sa{sv})", shortcut.id.c_str(), &properties);
                        }
                        g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
                        g_variant_builder_add(&options, "{sv}", "handle_token", g_variant_new_string(token.c_str()));
                        return g_variant_new("(oa(sa{sv})sa{sv})", state.session.c_str(), &bindings, "", &options);
                    });
                    status = 2;
                    if (response)
                        g_variant_get_child(response.get(), 0, "u", &status);
                }
                Helpers::logTiming("WAYLAND_SHORTCUTS registration result=" + std::to_string(status));
                if (status != 0)
                {
                    close(state.session, "org.freedesktop.portal.Session");
                    state.session.clear();
                }
            }
            while (g_main_context_iteration(loop, false) && !kill)
            {
            }
            std::this_thread::sleep_for(10ms);
        }
        close(state.session, "org.freedesktop.portal.Session");
        g_dbus_connection_signal_unsubscribe(bus, subscription);
        g_object_unref(bus);
        g_main_context_pop_thread_default(loop);
        g_main_context_unref(loop);
    }
}
#endif
