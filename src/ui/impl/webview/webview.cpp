#include "webview.hpp"
#include <core/global/globals.hpp>
#include <chrono>
#include <cstdint>
#include <fancy.hpp>
#include <filesystem>
#include <helper/audio/linux/pulseaudio/pulseaudio.hpp>
#include <helper/audio/windows/winsound.hpp>
#include <helper/json/bindings.hpp>
#include <helper/misc/misc.hpp>
#include <helper/systeminfo/systeminfo.hpp>
#include <helper/version/check.hpp>
#include <helper/ytdl/youtube-dl.hpp>
#include <thread>

#ifdef _WIN32
#include "../../assets/icon.h"
#include <shellapi.h>
#include <windows.h>
#endif

namespace Soundux::Objects
{
    void WebView::setup()
    {
        Window::setup();

        webview =
            std::make_shared<Webview::Window>("Soundux", Soundux::Globals::gData.width, Soundux::Globals::gData.height);
        webview->setTitle("Soundux");
        webview->enableDevTools(std::getenv("SOUNDUX_DEBUG") != nullptr);    // NOLINT
        webview->enableContextMenu(std::getenv("SOUNDUX_DEBUG") != nullptr); // NOLINT

#ifdef _WIN32
        char rawPath[MAX_PATH];
        GetModuleFileNameA(nullptr, rawPath, MAX_PATH);

        auto path = std::filesystem::canonical(rawPath).parent_path() / "dist" / "index.html";
        tray = std::make_shared<Tray::Tray>("soundux-tray", IDI_ICON1);

        webview->disableAcceleratorKeys(true);
#endif
#if defined(__linux__)
        auto path = std::filesystem::canonical("/proc/self/exe").parent_path() / "dist" / "index.html";
        std::filesystem::path iconPath;

        if (std::filesystem::exists("/app/share/icons/hicolor/256x256/apps/io.github.Soundux.png"))
        {
            iconPath = "/app/share/icons/hicolor/256x256/apps/io.github.Soundux.png";
        }
        else if (std::filesystem::exists("/usr/share/pixmaps/soundux.png"))
        {
            iconPath = "/usr/share/pixmaps/soundux.png";
        }
        else
        {
            Fancy::fancy.logTime().warning() << "Failed to find iconPath for tray icon" << std::endl;
        }

        tray = std::make_shared<Tray::Tray>("soundux-tray", iconPath.u8string());
#endif

        exposeFunctions();
        fetchTranslations();
#if defined(__linux__)
        if (Globals::gHotKeys.usesWayland())
        {
            webview->injectCode(R"js(
                window.addEventListener("keydown", function(event) {
                    if (!window.sounduxWaylandCapture) return;
                    event.preventDefault();
                    event.stopImmediatePropagation();
                    if (event.repeat || ["Control", "Alt", "Shift", "Meta", "AltGraph"].includes(event.key)) return;
                    const keys = [];
                    if (event.ctrlKey) keys.push("Control_L");
                    if (event.altKey) keys.push("Alt_L");
                    if (event.shiftKey) keys.push("Shift_L");
                    if (event.metaKey) keys.push("Super_L");
                    const special = {
                        " ": "space", ArrowUp: "Up", ArrowDown: "Down", ArrowLeft: "Left",
                        ArrowRight: "Right", PageUp: "Page_Up", PageDown: "Page_Down",
                        Backspace: "BackSpace", Enter: "Return", ",": "comma", ".": "period",
                        "/": "slash", ";": "semicolon", "'": "apostrophe", "[": "bracketleft",
                        "]": "bracketright", "-": "minus", "=": "equal", "`": "grave"
                    };
                    let key = special[event.key] || event.key;
                    if (/^Numpad[0-9]$/.test(event.code)) key = "KP_" + event.code.slice(-1);
                    keys.push(key);
                    window.sounduxCaptureWaylandShortcut(keys);
                }, true);
            )js");
        }
#endif
        webview->injectCode(R"js(
            window.sounduxDiagLog = function(message) {
                if (window.sounduxNativeDiagLog) {
                    window.sounduxNativeDiagLog(String(message));
                }
            };

            window.sounduxInstallOutputDiagnostics = function() {
                if (window.sounduxOutputDiagInstalled || !window.getOutputs) {
                    return;
                }

                window.sounduxOutputDiagInstalled = true;
                const originalGetOutputs = window.getOutputs;
                window.getOutputs = function() {
                    window.sounduxDiagLog("AUDIO_DEVICE_DIAG JS getOutputs called");
                    try {
                        const result = originalGetOutputs.apply(this, arguments);
                        if (result && typeof result.then === "function") {
                            return result.then(function(outputs) {
                                const count = Array.isArray(outputs) ? outputs.length : -1;
                                window.sounduxDiagLog("AUDIO_DEVICE_DIAG JS getOutputs resolved count=" + count);
                                if (Array.isArray(outputs)) {
                                    outputs.forEach(function(output, index) {
                                        window.sounduxDiagLog("AUDIO_DEVICE_DIAG JS output index=" + index +
                                            " name=" + (output && output.name) +
                                            " default=" + (output && output.isDefault));
                                    });
                                }
                                return outputs;
                            }, function(error) {
                                window.sounduxDiagLog("AUDIO_DEVICE_DIAG JS getOutputs rejected " + error);
                                throw error;
                            });
                        }

                        const count = Array.isArray(result) ? result.length : -1;
                        window.sounduxDiagLog("AUDIO_DEVICE_DIAG JS getOutputs returned sync count=" + count);
                        return result;
                    } catch (error) {
                        window.sounduxDiagLog("AUDIO_DEVICE_DIAG JS getOutputs threw " + error);
                        throw error;
                    }
                };
                window.sounduxDiagLog("AUDIO_DEVICE_DIAG JS getOutputs wrapper installed");
            };

            window.sounduxInstallOutputDiagnostics();

            window.sounduxUpdateHotkeyLayoutIndicator = function(layout) {
                const id = "soundux-hotkey-layout-indicator";
                let badge = document.getElementById(id);
                if (!badge) {
                    badge = document.createElement("div");
                    badge.id = id;
                    badge.style.position = "fixed";
                    badge.style.top = "25px";
                    badge.style.left = "190px";
                    badge.style.zIndex = "2147483647";
                    badge.style.padding = "4px 10px";
                    badge.style.borderRadius = "4px";
                    badge.style.font = "500 20px Roboto, Arial, sans-serif";
                    badge.style.background = "rgba(33, 33, 33, 0.88)";
                    badge.style.color = "#fff";
                    badge.style.pointerEvents = "none";
                    badge.style.boxShadow = "0 1px 4px rgba(0,0,0,.25)";
                    document.body.appendChild(badge);
                }
                badge.textContent = "Layout " + layout;
            };

            window.sounduxUpdateRandomPitchUi = function(enabled, sequence) {
                window.sounduxRandomPitchState = { enabled: !!enabled, sequence: sequence || "" };
                const displayId = "soundux-random-pitch-indicator";
                let display = document.getElementById(displayId);
                if (!display) {
                    display = document.createElement("div");
                    display.id = displayId;
                    display.style.position = "fixed";
                    display.style.top = "27px";
                    display.style.left = "300px";
                    display.style.zIndex = "2147483647";
                    display.style.padding = "4px 10px";
                    display.style.borderRadius = "4px";
                    display.style.font = "500 16px Roboto, Arial, sans-serif";
                    display.style.background = "rgba(33, 33, 33, 0.88)";
                    display.style.color = "#fff";
                    display.style.pointerEvents = "none";
                    display.style.boxShadow = "0 1px 4px rgba(0,0,0,.25)";
                    document.body.appendChild(display);
                }
                const displayText = "R Pitch: " + (enabled ? "ON" : "OFF");
                if (display.textContent !== displayText) {
                    display.textContent = displayText;
                }

                const existing = document.getElementById("soundux-random-pitch-settings");
                const settingsGrid = document.querySelector(".settings-grid");
                const activeDialog = document.querySelector(".v-dialog__content--active .v-card-text") ||
                                     document.querySelector(".v-dialog .v-card-text");
                const parent = settingsGrid || activeDialog;
                if (!parent) {
                    window.setTimeout(function() {
                        const state = window.sounduxRandomPitchState;
                        if (state && window.sounduxUpdateRandomPitchUi) {
                            window.sounduxUpdateRandomPitchUi(state.enabled, state.sequence);
                        }
                    }, 100);
                    return;
                }

                let panel = existing;
                if (!panel) {
                    panel = document.createElement("div");
                    panel.id = "soundux-random-pitch-settings";
                    panel.style.display = "flex";
                    panel.style.alignItems = "center";
                    panel.style.gap = "8px";
                    panel.style.margin = "0";
                    panel.style.flexWrap = "wrap";
                    panel.style.minHeight = "32px";

                    const label = document.createElement("span");
                    label.textContent = "R Pitch:";
                    label.style.font = "500 14px Roboto, Arial, sans-serif";
                    panel.appendChild(label);

                    const toggle = document.createElement("button");
                    toggle.id = "soundux-random-pitch-toggle";
                    toggle.type = "button";
                    toggle.style.padding = "4px 10px";
                    toggle.style.border = "1px solid rgba(255,255,255,.35)";
                    toggle.style.borderRadius = "4px";
                    toggle.style.color = "#fff";
                    toggle.style.background = "rgba(82,177,140,.35)";
                    toggle.onclick = function() { window.sounduxToggleRandomPitch && window.sounduxToggleRandomPitch(); };
                    panel.appendChild(toggle);

                    const hotkey = document.createElement("button");
                    hotkey.id = "soundux-random-pitch-hotkey";
                    hotkey.type = "button";
                    hotkey.style.padding = "4px 10px";
                    hotkey.style.border = "1px solid rgba(255,255,255,.35)";
                    hotkey.style.borderRadius = "4px";
                    hotkey.style.color = "#fff";
                    hotkey.style.background = "rgba(255,255,255,.08)";
                    hotkey.onclick = function() {
                        hotkey.textContent = "Press keys...";
                        window.sounduxRequestRandomPitchHotkey && window.sounduxRequestRandomPitchHotkey(true);
                    };
                    panel.appendChild(hotkey);

                    const clear = document.createElement("button");
                    clear.type = "button";
                    clear.textContent = "X";
                    clear.style.padding = "4px 8px";
                    clear.style.border = "1px solid rgba(255,255,255,.35)";
                    clear.style.borderRadius = "4px";
                    clear.style.color = "#fff";
                    clear.style.background = "rgba(255,255,255,.08)";
                    clear.onclick = function() { window.sounduxClearRandomPitchHotkey && window.sounduxClearRandomPitchHotkey(); };
                    panel.appendChild(clear);
                }

                if (settingsGrid) {
                    if (panel.parentNode !== settingsGrid) {
                        settingsGrid.insertBefore(panel, settingsGrid.lastElementChild);
                    } else if (panel.nextElementSibling !== settingsGrid.lastElementChild) {
                        settingsGrid.insertBefore(panel, settingsGrid.lastElementChild);
                    }
                } else if (panel.parentNode !== parent) {
                    parent.appendChild(panel);
                }

                const toggle = document.getElementById("soundux-random-pitch-toggle");
                if (toggle) {
                    const toggleText = enabled ? "ON" : "OFF";
                    if (toggle.textContent !== toggleText) {
                        toggle.textContent = toggleText;
                    }
                }
                const hotkey = document.getElementById("soundux-random-pitch-hotkey");
                if (hotkey) {
                    const hotkeyText = sequence || "Set Hotkey";
                    if (hotkey.textContent !== hotkeyText) {
                        hotkey.textContent = hotkeyText;
                    }
                }
            };

            window.sounduxInstallRandomPitchObserver = function() {
                if (window.sounduxRandomPitchObserverInstalled) {
                    return;
                }
                window.sounduxRandomPitchObserverInstalled = true;
                const observer = new MutationObserver(function() {
                    const state = window.sounduxRandomPitchState;
                    if (state) {
                        window.sounduxUpdateRandomPitchUi(state.enabled, state.sequence);
                    }
                });
                observer.observe(document.documentElement, { childList: true, subtree: true });
                window.setInterval(function() {
                    const state = window.sounduxRandomPitchState;
                    if (state && document.querySelector(".settings-grid") &&
                        !document.getElementById("soundux-random-pitch-settings")) {
                        window.sounduxUpdateRandomPitchUi(state.enabled, state.sequence);
                    }
                }, 500);
            };
            window.sounduxInstallRandomPitchObserver();

        )js");

        webview->injectCode(R"js(
            window.sounduxUpdateRecorderUi = function(status, path, sequence) {
                window.sounduxRecorderState = { status: status || "Off", path: path || "", sequence: sequence || "" };
                const displayId = "soundux-recorder-ui";
                let display = document.getElementById(displayId);
                if (!display) {
                    display = document.createElement("div");
                    display.id = displayId;
                    display.style.position = "fixed";
                    display.style.top = "27px";
                    display.style.left = "430px";
                    display.style.zIndex = "2147483647";
                    display.style.padding = "4px 10px";
                    display.style.borderRadius = "4px";
                    display.style.font = "500 14px Roboto, Arial, sans-serif";
                    display.style.background = "rgba(33, 33, 33, 0.88)";
                    display.style.color = "#fff";
                    display.style.pointerEvents = "none";
                    display.style.boxShadow = "0 1px 4px rgba(0,0,0,.25)";
                    document.body.appendChild(display);
                }
                if (display.textContent !== status) {
                    display.textContent = status;
                }

                const existing = document.getElementById("soundux-recorder-settings");
                const settingsGrid = document.querySelector(".settings-grid");
                const activeDialog = document.querySelector(".v-dialog__content--active .v-card-text") ||
                                     document.querySelector(".v-dialog .v-card-text");
                const parent = settingsGrid || activeDialog;
                if (!parent) {
                    window.setTimeout(function() {
                        const state = window.sounduxRecorderState;
                        if (state && window.sounduxUpdateRecorderUi) {
                            window.sounduxUpdateRecorderUi(state.status, state.path, state.sequence);
                        }
                    }, 100);
                    return;
                }

                let panel = existing;
                if (!panel) {
                    panel = document.createElement("div");
                    panel.id = "soundux-recorder-settings";
                    panel.style.display = "flex";
                    panel.style.alignItems = "center";
                    panel.style.gap = "8px";
                    panel.style.margin = "0";
                    panel.style.flexWrap = "wrap";
                    panel.style.minHeight = "32px";

                    const pathLabel = document.createElement("span");
                    pathLabel.textContent = "Rec Path:";
                    pathLabel.style.font = "500 14px Roboto, Arial, sans-serif";
                    panel.appendChild(pathLabel);

                    const input = document.createElement("input");
                    input.id = "soundux-recorder-path";
                    input.type = "text";
                    input.placeholder = "Recording folder";
                    input.style.minWidth = "180px";
                    input.style.maxWidth = "290px";
                    input.style.flex = "1 1 180px";
                    input.style.padding = "4px 8px";
                    input.style.border = "1px solid rgba(255,255,255,.35)";
                    input.style.borderRadius = "4px";
                    input.style.color = "#fff";
                    input.style.background = "rgba(255,255,255,.08)";
                    input.onchange = function() {
                        window.sounduxSetRollingRecordingPath &&
                            window.sounduxSetRollingRecordingPath(input.value || "");
                    };
                    panel.appendChild(input);

                    const hotkeyLabel = document.createElement("span");
                    hotkeyLabel.textContent = "Rec Save:";
                    hotkeyLabel.style.font = "500 14px Roboto, Arial, sans-serif";
                    panel.appendChild(hotkeyLabel);

                    const hotkey = document.createElement("button");
                    hotkey.id = "soundux-recorder-hotkey";
                    hotkey.type = "button";
                    hotkey.style.padding = "4px 10px";
                    hotkey.style.border = "1px solid rgba(255,255,255,.35)";
                    hotkey.style.borderRadius = "4px";
                    hotkey.style.color = "#fff";
                    hotkey.style.background = "rgba(255,255,255,.08)";
                    hotkey.onclick = function() {
                        hotkey.textContent = "Press keys...";
                        window.sounduxRequestRollingRecordingHotkey &&
                            window.sounduxRequestRollingRecordingHotkey(true);
                    };
                    panel.appendChild(hotkey);

                    const clear = document.createElement("button");
                    clear.type = "button";
                    clear.textContent = "X";
                    clear.style.padding = "4px 8px";
                    clear.style.border = "1px solid rgba(255,255,255,.35)";
                    clear.style.borderRadius = "4px";
                    clear.style.color = "#fff";
                    clear.style.background = "rgba(255,255,255,.08)";
                    clear.onclick = function() {
                        window.sounduxClearRollingRecordingHotkey &&
                            window.sounduxClearRollingRecordingHotkey();
                    };
                    panel.appendChild(clear);
                }

                if (settingsGrid) {
                    if (panel.parentNode !== settingsGrid) {
                        settingsGrid.insertBefore(panel, settingsGrid.lastElementChild);
                    } else if (panel.nextElementSibling !== settingsGrid.lastElementChild) {
                        settingsGrid.insertBefore(panel, settingsGrid.lastElementChild);
                    }
                } else if (panel.parentNode !== parent) {
                    parent.appendChild(panel);
                }

                const input = document.getElementById("soundux-recorder-path");
                if (input && document.activeElement !== input && input.value !== (path || "")) {
                    input.value = path || "";
                }
                const hotkey = document.getElementById("soundux-recorder-hotkey");
                if (hotkey) {
                    const hotkeyText = sequence || "Set Hotkey";
                    if (hotkey.textContent !== hotkeyText) {
                        hotkey.textContent = hotkeyText;
                    }
                }
            };

            window.sounduxInstallRecorderObserver = function() {
                if (window.sounduxRecorderObserverInstalled) {
                    return;
                }
                window.sounduxRecorderObserverInstalled = true;
                const observer = new MutationObserver(function() {
                    const state = window.sounduxRecorderState;
                    if (state) {
                        window.sounduxUpdateRecorderUi(state.status, state.path, state.sequence);
                    }
                });
                observer.observe(document.documentElement, { childList: true, subtree: true });
                window.setInterval(function() {
                    const state = window.sounduxRecorderState;
                    if (state && document.querySelector(".settings-grid") &&
                        !document.getElementById("soundux-recorder-settings")) {
                        window.sounduxUpdateRecorderUi(state.status, state.path, state.sequence);
                    }
                }, 500);
            };
            window.sounduxInstallRecorderObserver();
        )js");

        webview->setCloseCallback([this]() { return onClose(); });
        webview->setResizeCallback([this](int width, int height) { onResize(width, height); });

#if defined(IS_EMBEDDED)
#if defined(__linux__)
        webview->setUrl("embedded://" + path.string());
#elif defined(_WIN32)
        webview->setUrl("file:///embedded/" + path.string());
#endif
#else
        webview->setUrl("file://" + path.string());
#endif
    }
    void WebView::show()
    {
        webview->show();
    }
    void WebView::exposeFunctions()
    {
        webview->expose(Webview::Function("getSettings", []() { return Globals::gSettings; }));
        webview->expose(Webview::Function("sounduxNativeDiagLog",
                                          [](const std::string &message) { Helpers::logTiming(message); }));
        webview->expose(Webview::Function("getHotkeyLayout", []() { return Globals::gSettings.hotkeyLayout; }));
        webview->expose(Webview::Function("isLinux", []() {
#if defined(__linux__)
            return true;
#else
            return false;
#endif
        }));
        webview->expose(Webview::Function("addTab", [this]() { return (addTab()); }));
        webview->expose(Webview::Function("getTabs", []() { return Globals::gData.getTabs(); }));
        webview->expose(Webview::Function("playSound", [this](std::uint32_t id) { return playSound(id); }));
        webview->expose(Webview::Function("stopSound", [this](std::uint32_t id) { return stopSound(id); }));
        webview->expose(Webview::Function(
            "seekSound", [this](std::uint32_t id, std::uint64_t seekTo) { return seekSound(id, seekTo); }));
        webview->expose(Webview::AsyncFunction("pauseSound", [this](const Webview::Promise &promise, std::uint32_t id) {
            auto sound = pauseSound(id);
            if (sound)
            {
                promise.resolve(*sound);
            }
            else
            {
                promise.discard();
            }
        }));
        webview->expose(
            Webview::AsyncFunction("resumeSound", [this](const Webview::Promise &promise, std::uint32_t id) {
                auto sound = resumeSound(id);
                if (sound)
                {
                    promise.resolve(*sound);
                }
                else
                {
                    promise.discard();
                }
            }));
        webview->expose(Webview::Function("repeatSound",
                                          [this](std::uint32_t id, bool repeat) { return repeatSound(id, repeat); }));
        webview->expose(Webview::Function("stopSounds", [this]() { stopSounds(); }));
        webview->expose(Webview::Function("changeSettings", [this](const nlohmann::json &newSettingsJson) {
            auto newSettings = Globals::gSettings;
            newSettingsJson.get_to(newSettings);
            return changeSettings(newSettings);
        }));
        const auto requestCapture = [this](bool state) {
            Globals::gHotKeys.shouldNotify(state);
#if defined(__linux__)
            if (Globals::gHotKeys.usesWayland())
                webview->runCode(state ? "window.sounduxWaylandCapture = true;" : "window.sounduxWaylandCapture = false;");
#endif
        };
#if defined(__linux__)
        webview->expose(Webview::Function("sounduxCaptureWaylandShortcut", [](const std::vector<std::string> &keys) {
            Globals::gHotKeys.captureWaylandShortcut(keys);
        }));
#endif
        webview->expose(Webview::Function("requestHotkey", requestCapture));
        webview->expose(Webview::Function("sounduxRequestRandomPitchHotkey", [this, requestCapture](bool state) {
            capturingRandomPitchHotkey = state;
            requestCapture(state);
        }));
        webview->expose(Webview::Function("sounduxClearRandomPitchHotkey", [this, requestCapture]() {
            capturingRandomPitchHotkey = false;
            Globals::gSettings.randomPitchHotkey.clear();
            requestCapture(false);
#if defined(__linux__)
            Globals::gHotKeys.configureWaylandShortcuts();
#endif
            onSettingsChanged();
            return Globals::gSettings;
        }));
        webview->expose(Webview::Function("sounduxToggleRandomPitch", [this]() {
            Globals::gSettings.randomPitch = !Globals::gSettings.randomPitch;
            onSettingsChanged();
            return Globals::gSettings.randomPitch;
        }));
        webview->expose(Webview::Function("sounduxSetRollingRecordingPath", [this](const std::string &path) {
            Globals::gSettings.rollingRecordingPath = path;
            onSettingsChanged();
            return Globals::gSettings;
        }));
        webview->expose(Webview::Function("sounduxRequestRollingRecordingHotkey", [this, requestCapture](bool state) {
            capturingRollingRecordingHotkey = state;
            requestCapture(state);
        }));
        webview->expose(Webview::Function("sounduxClearRollingRecordingHotkey", [this, requestCapture]() {
            capturingRollingRecordingHotkey = false;
            Globals::gSettings.rollingRecordingHotkey.clear();
            requestCapture(false);
#if defined(__linux__)
            Globals::gHotKeys.configureWaylandShortcuts();
#endif
            onSettingsChanged();
            return Globals::gSettings;
        }));
        webview->expose(Webview::Function("sounduxGetRollingRecorderStatus", []() {
            if (Globals::gAudio.isSavingRollingRecording())
            {
                return std::string("🟡Saving");
            }
            return Globals::gAudio.isRollingRecording() ? std::string("🔴Recording") : std::string("⚫Off");
        }));
        webview->expose(Webview::Function("sounduxSaveRollingRecording", [this]() {
            auto savedPath = saveRollingRecording();
            onSettingsChanged();
            return savedPath.value_or(std::string());
        }));
        webview->expose(Webview::Function(
            "setHotkey", [this](std::uint32_t id, const std::vector<int> &keys) {
                auto sound = setHotkey(id, keys);
#if defined(__linux__)
                Globals::gHotKeys.configureWaylandShortcuts();
#endif
                return sound;
            }));
        webview->expose(Webview::Function("getHotkeySequence", [this](const std::vector<int> &keys) {
            return Globals::gHotKeys.getKeySequence(keys);
        }));
        webview->expose(Webview::Function("removeTab", [this](std::uint32_t id) { return removeTab(id); }));
        webview->expose(Webview::Function("refreshTab", [this](std::uint32_t id) { return refreshTab(id); }));
        webview->expose(Webview::Function(
            "setSortMode", [this](std::uint32_t id, Enums::SortMode sortMode) { return setSortMode(id, sortMode); }));
        webview->expose(Webview::Function(
            "moveTabs", [this](const std::vector<int> &newOrder) { return changeTabOrder(newOrder); }));
        webview->expose(Webview::Function("markFavorite", [this](const std::uint32_t &id, bool favorite) {
            Globals::gData.markFavorite(id, favorite);
            return Globals::gData.getFavoriteIds();
        }));
        webview->expose(Webview::Function("getFavorites", [this] { return Globals::gData.getFavoriteIds(); }));
        webview->expose(Webview::Function("isYoutubeDLAvailable", []() { return Globals::gYtdl.available(); }));
        webview->expose(
            Webview::AsyncFunction("getYoutubeDLInfo", [this](Webview::Promise promise, const std::string &url) {
                promise.resolve(Globals::gYtdl.getInfo(url));
            }));
        webview->expose(
            Webview::AsyncFunction("startYoutubeDLDownload", [this](Webview::Promise promise, const std::string &url) {
                promise.resolve(Globals::gYtdl.download(url));
            }));
        webview->expose(Webview::AsyncFunction("stopYoutubeDLDownload", [this](Webview::Promise promise) {
            std::thread killDownload([promise, this] {
                Globals::gYtdl.killDownload();
                promise.discard();
            });
            killDownload.detach();
        }));
        webview->expose(Webview::Function("getSystemInfo", []() -> std::string { return SystemInfo::getSummary(); }));
        webview->expose(Webview::AsyncFunction(
            "updateCheck", [this](Webview::Promise promise) { promise.resolve(VersionCheck::getStatus()); }));
        webview->expose(Webview::Function("isOnFavorites", [this](bool state) { setIsOnFavorites(state); }));
        webview->expose(Webview::Function("deleteSound", [this](std::uint32_t id) { return deleteSound(id); }));
        webview->expose(Webview::Function("setCustomLocalVolume",
                                          [this](const std::uint32_t &id, const std::optional<int> &volume) {
                                              return setCustomLocalVolume(id, volume);
                                          }));
        webview->expose(Webview::Function("setCustomRemoteVolume",
                                          [this](const std::uint32_t &id, const std::optional<int> &volume) {
                                              return setCustomRemoteVolume(id, volume);
                                          }));
        webview->expose(Webview::Function("toggleSoundPlayback", [this]() { return toggleSoundPlayback(); }));

#if !defined(__linux__)
        webview->expose(Webview::Function("getOutputs", [this]() {
            Helpers::logTiming("AUDIO_DEVICE_DIAG bridge getOutputs called");
            auto outputs = getOutputs();
            Helpers::logTiming("AUDIO_DEVICE_DIAG bridge getOutputs returning count=" + std::to_string(outputs.size()));
            for (std::size_t i = 0; i < outputs.size(); ++i)
            {
                Helpers::logTiming("AUDIO_DEVICE_DIAG bridge output index=" + std::to_string(i) +
                                   " name=" + outputs.at(i).name +
                                   " default=" + std::to_string(outputs.at(i).isDefault));
            }
            return outputs;
        }));
#endif
#if defined(_WIN32)
        webview->expose(Webview::Function("openUrl", [](const std::string &url) {
            ShellExecuteA(nullptr, nullptr, url.c_str(), nullptr, nullptr, SW_SHOW);
        }));
        webview->expose(Webview::Function("openFolder", [](const std::uint32_t &id) {
            auto tab = Globals::gData.getTab(id);
            if (tab)
            {
                ShellExecuteW(nullptr, nullptr, Helpers::widen(tab->path).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            else
            {
                Fancy::fancy.logTime().warning() << "Failed to find tab with id " << id << std::endl;
            }
        }));
        webview->expose(Webview::Function("restartAsAdmin", [this] {
            Globals::gGuard.reset();
            wchar_t selfPath[MAX_PATH];
            GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
            ShellExecuteW(nullptr, L"runas", selfPath, nullptr, nullptr, SW_SHOWNORMAL);

            webview->exit();
        }));
        webview->expose(Webview::Function("isVBCableProperlySetup", [] {
            if (Globals::gWinSound)
            {
                return Globals::gWinSound->isVBCableProperlySetup();
            }

            Fancy::fancy.logTime().failure() << "Windows Sound Backend not found" << std::endl;
            return false;
        }));
        webview->expose(Webview::Function("setupVBCable", [](const std::string &micOverride) {
            if (Globals::gWinSound)
            {
                return Globals::gWinSound->setupVBCable(Globals::gWinSound->getRecordingDevice(micOverride));
            }

            Fancy::fancy.logTime().failure() << "Windows Sound Backend not found" << std::endl;
            return false;
        }));
        webview->expose(Webview::Function(
            "getRecordingDevices", []() -> std::pair<std::vector<RecordingDevice>, std::optional<RecordingDevice>> {
                if (Globals::gWinSound)
                {
                    auto devices = Globals::gWinSound->getRecordingDevices();
                    for (auto it = devices.begin(); it != devices.end();)
                    {
                        if (it->getName().find("VB-Audio") != std::string::npos)
                        {
                            it = devices.erase(it);
                        }
                        else
                        {
                            ++it;
                        }
                    }

                    return std::make_pair(devices, Globals::gWinSound->getMic());
                }

                Fancy::fancy.logTime().failure() << "Windows Sound Backend not found" << std::endl;
                return {};
            }));
#endif
#if defined(__linux__)
        webview->expose(Webview::Function("openUrl", [](const std::string &url) {
            if (system(("xdg-open \"" + url + "\"").c_str()) != 0) // NOLINT
            {
                Fancy::fancy.logTime().warning() << "Failed to open url " << url << std::endl;
            }
        }));
        webview->expose(Webview::Function("openFolder", [](const std::uint32_t &id) {
            auto tab = Globals::gData.getTab(id);
            if (tab)
            {
                if (system(("xdg-open \"" + tab->path + "\"").c_str()) != 0) // NOLINT
                {
                    Fancy::fancy.logTime().warning() << "Failed to open folder " << tab->path << std::endl;
                }
            }
            else
            {
                Fancy::fancy.logTime().warning() << "Failed to find tab with id " << id << std::endl;
            }
        }));
        webview->expose(Webview::Function("getOutputs", [this]() { return getOutputs(); }));
        webview->expose(Webview::Function("getPlayback", [this]() { return getPlayback(); }));
        webview->expose(
            Webview::Function("startPassthrough", [this](const std::string &app) { return startPassthrough(app); }));
        webview->expose(
            Webview::Function("stopPassthrough", [this](const std::string &name) { stopPassthrough(name); }));
        webview->expose(Webview::Function("unloadSwitchOnConnect", []() {
            auto pulseBackend =
                std::dynamic_pointer_cast<Soundux::Objects::PulseAudio>(Soundux::Globals::gAudioBackend);
            if (pulseBackend)
            {
                pulseBackend->unloadSwitchOnConnect();
                pulseBackend->loadModules();
                Globals::gAudio.setup();
            }
            else
            {
                Fancy::fancy.logTime().failure()
                    << "unloadSwitchOnConnect was called but no pulse backend was detected!" << std::endl;
            }
        }));
#endif
    }
    bool WebView::onClose()
    {
        if (Globals::gSettings.minimizeToTray)
        {
            tray->getEntries().at(1)->setText(translations.show);
            webview->hide();
            return true;
        }
        webviewRunning = false;
        webviewLoaded = false;
        return false;
    }
    void WebView::onResize(int width, int height)
    {
        Globals::gData.width = width;
        Globals::gData.height = height;
    }
    void WebView::fetchTranslations()
    {
        webview->setNavigateCallback([this]([[maybe_unused]] const std::string &url) {
            webviewLoaded = true;
            updateHotkeyLayoutUi();
            static bool once = false;
            if (!once)
            {
#if defined(__linux__)
                Globals::gHotKeys.configureWaylandShortcuts();
                if (auto pulseBackend = std::dynamic_pointer_cast<PulseAudio>(Globals::gAudioBackend); pulseBackend)
                {
                    //* We have to call this so that we can trigger an event in the frontend that switchOnConnect was
                    //* found becausepreviously the UI was not initialized.
                    pulseBackend->switchOnConnectPresent();
                }
#endif

                auto future = std::make_shared<std::future<void>>();
                *future = std::async(std::launch::async, [future, this] {
                    translations.settings = webview
                                                ->callFunction<std::string>(Webview::JavaScriptFunction(
                                                    "window.getTranslation", "settings.title"))
                                                .get();
                    translations.tabHotkeys = webview
                                                  ->callFunction<std::string>(Webview::JavaScriptFunction(
                                                      "window.getTranslation", "settings.tabHotkeysOnly"))
                                                  .get();
                    translations.muteDuringPlayback = webview
                                                          ->callFunction<std::string>(Webview::JavaScriptFunction(
                                                              "window.getTranslation", "settings.muteDuringPlayback"))
                                                          .get();
                    translations.show = webview
                                            ->callFunction<std::string>(
                                                Webview::JavaScriptFunction("window.getTranslation", "tray.show"))
                                            .get();
                    translations.hide = webview
                                            ->callFunction<std::string>(
                                                Webview::JavaScriptFunction("window.getTranslation", "tray.hide"))
                                            .get();
                    translations.exit = webview
                                            ->callFunction<std::string>(
                                                Webview::JavaScriptFunction("window.getTranslation", "tray.exit"))
                                            .get();

                    setupTray();
                });

                recorderStartup = std::thread([this] {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
                    if (webviewLoaded)
                    {
                        Globals::gAudio.startRollingRecording();
                        updateHotkeyLayoutUi();
                    }
                });

                once = true;
            }
        });
    }
    void WebView::setupTray()
    {
        tray->addEntry(Tray::Button(translations.exit, [this]() {
            tray->exit();
            webview->exit();
        }));

        tray->addEntry(Tray::Button(webview->isHidden() ? translations.show : translations.hide, [this]() {
            if (!webview->isHidden())
            {
                webview->hide();
                tray->getEntries().at(1)->setText(translations.show);
            }
            else
            {
                webview->show();
                tray->getEntries().at(1)->setText(translations.hide);
            }
        }));

        auto settings = tray->addEntry(Tray::Submenu(translations.settings));
        settings->addEntries(Tray::SyncedToggle(translations.muteDuringPlayback, Globals::gSettings.muteDuringPlayback,
                                                [this]([[maybe_unused]] bool state) {
                                                    changeSettings(Globals::gSettings);
                                                    onSettingsChanged();
                                                }),
                             Tray::SyncedToggle(translations.tabHotkeys, Globals::gSettings.tabHotkeysOnly,
                                                [this]([[maybe_unused]] bool state) {
                                                    changeSettings(Globals::gSettings);
                                                    onSettingsChanged();
                                                }));
    }
    void WebView::mainLoop()
    {
        webviewRunning = true;
        webview->run();
        webviewRunning = false;
        webviewLoaded = false;
        if (recorderStartup.joinable())
            recorderStartup.join();
        if (tray)
        {
            tray->exit();
        }
        Fancy::fancy.logTime().message() << "UI exited" << std::endl;
    }
    void WebView::onHotKeyReceived(const std::vector<int> &keys)
    {
#if defined(__linux__)
        if (Globals::gHotKeys.usesWayland())
            webview->runCode("window.sounduxWaylandCapture = false;");
#endif
        if (capturingRandomPitchHotkey.exchange(false))
        {
            Globals::gSettings.randomPitchHotkey = keys;
            Globals::gHotKeys.shouldNotify(false);
#if defined(__linux__)
            Globals::gHotKeys.configureWaylandShortcuts();
#endif
            updateHotkeyLayoutUi();
            return;
        }
        if (capturingRollingRecordingHotkey.exchange(false))
        {
            Globals::gSettings.rollingRecordingHotkey = keys;
            Globals::gHotKeys.shouldNotify(false);
#if defined(__linux__)
            Globals::gHotKeys.configureWaylandShortcuts();
#endif
            updateHotkeyLayoutUi();
            return;
        }

        Window::onHotKeyReceived(keys);

        std::string hotkeySequence;
        for (const auto &key : keys)
        {
            hotkeySequence += Globals::gHotKeys.getKeyName(key) + " + ";
        }
        webview->callFunction<void>(Webview::JavaScriptFunction(
            "window.hotkeyReceived", hotkeySequence.substr(0, hotkeySequence.length() - 3), keys));
    }
    void WebView::onSoundFinished(const PlayingSound &sound)
    {
        Window::onSoundFinished(sound);
        if (sound.playbackDevice.isDefault)
        {
            webview->callFunction<void>(Webview::JavaScriptFunction("window.finishSound", sound));
        }
    }
    void WebView::onSoundPlayed(const PlayingSound &sound)
    {
        webview->callFunction<void>(Webview::JavaScriptFunction("window.onSoundPlayed", sound));
    }
    void WebView::onSoundProgressed(const PlayingSound &sound)
    {
        webview->callFunction<void>(Webview::JavaScriptFunction("window.updateSound", sound));
    }
    std::string WebView::getRandomPitchHotkeySequence() const
    {
        return Globals::gHotKeys.getKeySequence(Globals::gSettings.randomPitchHotkey);
    }
    std::string WebView::getRollingRecordingHotkeySequence() const
    {
        return Globals::gHotKeys.getKeySequence(Globals::gSettings.rollingRecordingHotkey);
    }
    void WebView::updateHotkeyLayoutUi()
    {
        if (!webview || !webviewRunning || !webviewLoaded)
        {
            return;
        }

        const auto settingsJson = nlohmann::json(Globals::gSettings).dump();
        const auto tabsJson = nlohmann::json(Globals::gData.getTabs()).dump();
        const auto layout = std::to_string(Globals::gSettings.hotkeyLayout);
        const auto randomPitch = Globals::gSettings.randomPitch ? std::string("true") : std::string("false");
        const auto randomPitchHotkeyJson = nlohmann::json(getRandomPitchHotkeySequence()).dump();
        const auto rollingRecorderStatus =
            Globals::gAudio.isSavingRollingRecording()
                ? std::string("Saving")
                : (Globals::gAudio.isRollingRecording() ? std::string("Recording") : std::string("Off"));
        const auto rollingRecorderStatusJson = nlohmann::json(rollingRecorderStatus).dump();
        const auto rollingRecordingPathJson = nlohmann::json(Globals::gSettings.rollingRecordingPath).dump();
        const auto rollingRecordingHotkeyJson = nlohmann::json(getRollingRecordingHotkeySequence()).dump();

        webview->runCode("(function(){"
                         "var store = window.getStore && window.getStore();"
                         "if (store) {"
                         "store.commit('setSettings'," +
                         settingsJson +
                         ");"
                         "store.commit('setTabs'," +
                         tabsJson +
                         ");"
                         "}"
                         "if (window.sounduxUpdateHotkeyLayoutIndicator) {"
                         "window.sounduxUpdateHotkeyLayoutIndicator(" +
                         layout +
                         ");"
                         "}"
                         "if (window.sounduxUpdateRandomPitchUi) {"
                         "window.sounduxUpdateRandomPitchUi(" +
                         randomPitch + "," + randomPitchHotkeyJson +
                         ");"
                         "}"
                         "if(window.sounduxUpdateRecorderUi){window.sounduxUpdateRecorderUi(" +
                         rollingRecorderStatusJson + "," + rollingRecordingPathJson + "," + rollingRecordingHotkeyJson +
                         ");}"
                         "})();");
    }
    void WebView::onDownloadProgressed(float progress, const std::string &eta)
    {
        webview->callFunction<void>(Webview::JavaScriptFunction("window.downloadProgressed", progress, eta));
    }
    void WebView::onError(const Enums::ErrorCode &error)
    {
        webview->callFunction<void>(Webview::JavaScriptFunction("window.onError", static_cast<std::uint8_t>(error)));
    }
    Settings WebView::changeSettings(Settings newSettings)
    {
        auto rtn = Window::changeSettings(newSettings);
#if defined(__linux__)
        Globals::gHotKeys.configureWaylandShortcuts();
#endif
        tray->update();

        return rtn;
    }
    void WebView::onSettingsChanged()
    {
        updateHotkeyLayoutUi();
    }
    void WebView::onAllSoundsFinished()
    {
        Window::onAllSoundsFinished();
        webview->callFunction<void>(Webview::JavaScriptFunction("window.getStore().commit", "clearCurrentlyPlaying"));
    }
    void WebView::onSwitchOnConnectDetected(bool state)
    {
        webview->callFunction<void>(
            Webview::JavaScriptFunction("window.getStore().commit", "setSwitchOnConnectLoaded", state));
    }
    void WebView::onAdminRequired()
    {
        webview->callFunction<void>(
            Webview::JavaScriptFunction("window.getStore().commit", "setAdministrativeModal", true));
    }
} // namespace Soundux::Objects
