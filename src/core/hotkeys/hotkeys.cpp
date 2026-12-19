#include "hotkeys.hpp"
#include <core/global/globals.hpp>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fancy.hpp>
#include <helper/misc/misc.hpp>
#if defined(_WIN32)
#include <Windows.h>
#endif

namespace Soundux
{
    namespace traits
    {
        template <typename T> struct is_pair
        {
          private:
            static std::uint8_t test(...);
            template <typename O>
            static auto test(O *) -> decltype(std::declval<O>().first, std::declval<O>().second, std::uint16_t{});

          public:
            static const bool value = sizeof(test(reinterpret_cast<T *>(0))) == sizeof(std::uint16_t);
        };
    } // namespace traits
    namespace Objects
    {
        const std::vector<int> &getLayoutHotkeys(const Sound &sound)
        {
            const auto layout = std::min<std::size_t>(Globals::gSettings.hotkeyLayout, HotkeyLayoutCount - 1);
            if (sound.hotkeyLayouts.size() > layout)
            {
                return sound.hotkeyLayouts.at(layout);
            }

            return sound.hotkeys;
        }

        void Hotkeys::init()
        {
            listener = std::thread([this] { listen(); });
        }
        void Hotkeys::shouldNotify(bool status)
        {
            pressedKeys.clear();
            notify = status;
        }
        void Hotkeys::onKeyUp(int key)
        {
            if (notify && !pressedKeys.empty() &&
                std::find(pressedKeys.begin(), pressedKeys.end(), key) != pressedKeys.end())
            {
                auto capturedKeys = pressedKeys;
                Globals::gGui->onHotKeyReceived(capturedKeys);
                pressedKeys.clear();
            }
            else
            {
                pressedKeys.erase(std::remove_if(pressedKeys.begin(), pressedKeys.end(),
                                                 [key](const auto &item) { return key == item; }),
                                  pressedKeys.end());
            }
        }
        bool isCloseMatch(const std::vector<int> &pressedKeys, const std::vector<int> &keys)
        {
            if (pressedKeys.size() >= keys.size())
            {
                bool allMatched = true;
                for (const auto &key : keys)
                {
                    if (std::find(pressedKeys.begin(), pressedKeys.end(), key) == pressedKeys.end())
                    {
                        allMatched = false;
                    }
                }
                return allMatched;
            }
            return false;
        }
        template <typename T> std::optional<Sound> getBestMatch(const T &list, const std::vector<int> &pressedKeys)
        {
            std::optional<Sound> rtn;

            for (const auto &_sound : list)
            {
                const auto &sound = [&] {
                    if constexpr (traits::is_pair<std::decay_t<decltype(_sound)>>::value)
                    {
                        return _sound.second.get();
                    }
                    else
                    {
                        return _sound;
                    }
                }();

                const auto &hotkeys = getLayoutHotkeys(sound);
                if (hotkeys.empty())
                    continue;

                if (hotkeys == pressedKeys)
                {
                    rtn = sound;
                    break;
                }

                if (rtn && getLayoutHotkeys(*rtn).size() > hotkeys.size())
                {
                    continue;
                }

                if (isCloseMatch(pressedKeys, hotkeys))
                {
                    rtn = sound;
                }
            }
            return rtn;
        }
        void Hotkeys::onKeyDown(int key)
        {
            if (std::find(keysToPress.begin(), keysToPress.end(), key) != keysToPress.end())
            {
                return;
            }
            if (std::find(pressedKeys.begin(), pressedKeys.end(), key) == pressedKeys.end())
            {
                pressedKeys.emplace_back(key);
            }
            else
            {
                return;
            }

            if (notify)
            {
                return;
            }

#if defined(_WIN32)
            if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9 &&
                (std::find(pressedKeys.begin(), pressedKeys.end(), VK_LMENU) != pressedKeys.end() ||
                 std::find(pressedKeys.begin(), pressedKeys.end(), VK_RMENU) != pressedKeys.end() ||
                 std::find(pressedKeys.begin(), pressedKeys.end(), VK_MENU) != pressedKeys.end()))
            {
                Globals::gSettings.hotkeyLayout = static_cast<std::uint32_t>(key - VK_NUMPAD0);
                Globals::gGui->onSettingsChanged();
                return;
            }
#elif defined(__linux__)
            if (const auto layout = getLayoutShortcut(key); layout >= 0)
            {
                Globals::gSettings.hotkeyLayout = static_cast<std::uint32_t>(layout);
                Globals::gGui->onSettingsChanged();
                return;
            }
#endif

            activateKeys(pressedKeys);
        }

        void Hotkeys::activateKeys(const std::vector<int> &pressedKeys)
        {
            const auto keyDownStart = std::chrono::steady_clock::now();
            if (!Globals::gSettings.stopHotkey.empty() && (pressedKeys == Globals::gSettings.stopHotkey ||
                                                           isCloseMatch(pressedKeys, Globals::gSettings.stopHotkey)))
            {
                Globals::gGui->stopSounds();
                return;
            }
            if (!Globals::gSettings.randomPitchHotkey.empty() &&
                (pressedKeys == Globals::gSettings.randomPitchHotkey ||
                 isCloseMatch(pressedKeys, Globals::gSettings.randomPitchHotkey)))
            {
                Globals::gSettings.randomPitch = !Globals::gSettings.randomPitch;
                Globals::gGui->onSettingsChanged();
                return;
            }
            if (!Globals::gSettings.rollingRecordingHotkey.empty() &&
                (pressedKeys == Globals::gSettings.rollingRecordingHotkey ||
                 isCloseMatch(pressedKeys, Globals::gSettings.rollingRecordingHotkey)))
            {
                Globals::gGui->saveRollingRecording();
                Globals::gGui->onSettingsChanged();
                return;
            }

            std::optional<Sound> bestMatch;

            const auto matchStart = std::chrono::steady_clock::now();
            if (Globals::gSettings.tabHotkeysOnly)
            {
                if (Globals::gData.isOnFavorites)
                {
                    auto sounds = Globals::gData.getFavorites();
                    bestMatch = getBestMatch(sounds, pressedKeys);
                }
                else
                {
                    auto tab = Globals::gData.getTab(Globals::gSettings.selectedTab);
                    if (tab)
                    {
                        bestMatch = getBestMatch(tab->sounds, pressedKeys);
                    }
                }
            }
            else
            {
                auto scopedSounds = Globals::gSounds.scoped();
                bestMatch = getBestMatch(*scopedSounds, pressedKeys);
            }
            const auto matchEnd = std::chrono::steady_clock::now();
            Helpers::logTiming(
                "Hotkey match took " +
                std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(matchEnd - matchStart).count()) +
                "us, total keydown pre-play took " +
                std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(matchEnd - keyDownStart).count()) +
                "us");

            Fancy::fancy.logTime().message()
                << "Hotkey match took "
                << std::chrono::duration_cast<std::chrono::microseconds>(matchEnd - matchStart).count()
                << "us, total keydown pre-play took "
                << std::chrono::duration_cast<std::chrono::microseconds>(matchEnd - keyDownStart).count() << "us"
                << std::endl;

            if (bestMatch)
            {
                const auto playStart = std::chrono::steady_clock::now();
                auto pSound = Globals::gGui->playSound(bestMatch->id);
                const auto playEnd = std::chrono::steady_clock::now();
                Helpers::logTiming("Hotkey playSound call took " +
                                   std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(playEnd -
                                                                                                         playStart)
                                                      .count()) +
                                   "us");
                Fancy::fancy.logTime().message()
                    << "Hotkey playSound call took "
                    << std::chrono::duration_cast<std::chrono::microseconds>(playEnd - playStart).count() << "us"
                    << std::endl;
                if (pSound)
                {
                    const auto notifyStart = std::chrono::steady_clock::now();
                    Globals::gGui->onSoundPlayed(*pSound);
                    const auto notifyEnd = std::chrono::steady_clock::now();
                    Helpers::logTiming("Hotkey onSoundPlayed notification took " +
                                       std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
                                                          notifyEnd - notifyStart)
                                                          .count()) +
                                       "us");
                }
            }
        }
        std::string Hotkeys::getKeySequence(const std::vector<int> &keys)
        {
            std::string rtn;
            for (const auto &key : keys)
            {
                rtn += getKeyName(key) + " + ";
            }
            if (!rtn.empty())
            {
                return rtn.substr(0, rtn.length() - 3);
            }
            return "";
        }
    } // namespace Objects
} // namespace Soundux
