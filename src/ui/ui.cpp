#include "ui.hpp"
#if defined(__linux__)
#include <core/hotkeys/linux/passthrough.hpp>
#endif
#include <core/global/globals.hpp>
#include <chrono>
#include <cstdint>
#include <fancy.hpp>
#include <filesystem>
#include <helper/audio/linux/backend.hpp>
#include <helper/audio/linux/pipewire/pipewire.hpp>
#include <helper/audio/linux/pulseaudio/pulseaudio.hpp>
#include <helper/misc/misc.hpp>
#include <helper/misc/mounts.hpp>
#include <nfd.hpp>
#include <optional>

namespace Soundux::Objects
{
    void Window::setup()
    {
        NFD::Init();
#if !defined(__linux__)
        Globals::gHotKeys.init();
#endif
        for (auto &tab : Globals::gData.getTabs())
        {
            tab.sounds = getTabContent(tab);
            Globals::gData.setTab(tab.id, tab);
        }
    }
    Window::~Window()
    {
        NFD::Quit();
        Globals::gHotKeys.stop();
    }
    std::vector<Sound> Window::getTabContent(Tab &tab) const try
    {
#if defined(_WIN32)
        const auto path = Helpers::widen(tab.path);
#else
        const auto &path = tab.path;
#endif

        if (std::filesystem::is_directory(path) && Helpers::mountAvailable(path))
        {
            std::vector<Sound> rtn;
            for (const auto &entry : std::filesystem::directory_iterator(path))
            {
                std::filesystem::path file = entry;
                if (entry.is_symlink())
                {
                    file = std::filesystem::read_symlink(entry);
                    if (file.has_relative_path())
                    {
                        file = std::filesystem::canonical(path / file);
                    }
                }

                auto extension = file.extension().u8string();
                std::transform(extension.begin(), extension.end(), extension.begin(),
                               [](char c) { return std::tolower(c); });
                if (extension != ".mp3" && extension != ".wav" && extension != ".flac")
                {
                    continue;
                }

                Sound sound;

                std::error_code ec;
                auto writeTime = std::filesystem::last_write_time(file, ec);
                if (!ec)
                {
                    sound.modifiedDate = writeTime.time_since_epoch().count();
                }
                else
                {
                    Fancy::fancy.logTime().warning() << "Failed to read lastWriteTime of " << file << std::endl;
                }

                sound.path = file.u8string();
#if defined(_WIN32)
                std::transform(sound.path.begin(), sound.path.end(), sound.path.begin(),
                               [](char c) { return c == '\\' ? '/' : c; });
#endif
                sound.name = file.stem().u8string();

                auto oldSound = std::find_if(tab.sounds.begin(), tab.sounds.end(),
                                             [&sound](const auto &item) { return item.path == sound.path; });

                if (oldSound != tab.sounds.end())
                {
                    sound.id = oldSound->id;
                    sound.hotkeys = oldSound->hotkeys;
                    sound.hotkeyLayouts = oldSound->hotkeyLayouts;
                    sound.isFavorite = oldSound->isFavorite;
                    sound.localVolume = oldSound->localVolume;
                    sound.remoteVolume = oldSound->remoteVolume;
                }
                else
                {
                    sound.id = ++Globals::gData.soundIdCounter;
                }

                rtn.emplace_back(sound);
            }

            switch (tab.sortMode)
            {
            case Enums::SortMode::ModifiedDate_Descending:
                std::sort(rtn.begin(), rtn.end(), [](const auto &first, const auto &second) {
                    return first.modifiedDate > second.modifiedDate;
                });
                break;
            case Enums::SortMode::ModifiedDate_Ascending:
                std::sort(rtn.begin(), rtn.end(), [](const auto &first, const auto &second) {
                    return first.modifiedDate < second.modifiedDate;
                });
                break;
            case Enums::SortMode::Alphabetical_Descending:
                std::sort(rtn.begin(), rtn.end(),
                          [](const auto &first, const auto &second) { return first.name > second.name; });
                break;
            case Enums::SortMode::Alphabetical_Ascending:
                std::sort(rtn.begin(), rtn.end(),
                          [](const auto &first, const auto &second) { return first.name < second.name; });
                break;
            }

            tab.unavailable = false;
            return rtn;
        }

        Fancy::fancy.logTime().warning() << "Keeping cached sounds for unavailable folder " << tab.path << std::endl;
        tab.unavailable = true;
        return tab.sounds;
    }
    catch (const std::filesystem::filesystem_error &error)
    {
        Fancy::fancy.logTime().warning() << "Keeping cached sounds after scan error: " << error.what() << std::endl;
        tab.unavailable = true;
        return tab.sounds;
    }
    std::vector<Tab> Window::addTab()
    {
#if defined(_WIN32)
        static std::wstring lastPath = Helpers::widen(std::getenv("USERPROFILE")); // NOLINT
#else
        static std::string lastPath = std::getenv("HOME"); // NOLINT
#endif

        nfdnchar_t *outpath = {};
        auto result = NFD::PickFolder(outpath, lastPath.empty() ? nullptr : lastPath.c_str());

        if (result == NFD_OKAY)
        {
#if defined(_WIN32)
            std::wstring path(outpath);
            std::transform(path.begin(), path.end(), path.begin(), [](wchar_t c) { return c == '\\' ? '/' : c; });
#else
            std::string path(outpath);
#endif
            NFD_FreePathN(outpath);

            if (std::filesystem::is_directory(path) && Helpers::mountAvailable(path))
            {
#if defined(_WIN32)
                auto rootPath = Helpers::narrow(path);
#else
                const auto &rootPath = path;
#endif
                std::vector<Tab> tabs;
                lastPath = std::filesystem::path(path).parent_path();
#if defined(_WIN32)
                std::transform(lastPath.begin(), lastPath.end(), lastPath.begin(),
                               [](wchar_t c) { return c == '/' ? '\\' : c; });
#endif

                if (!Globals::gData.doesTabExist(rootPath))
                {
                    Tab rootTab;
                    rootTab.path = rootPath;
                    rootTab.sounds = getTabContent(rootTab);
                    rootTab.name = std::filesystem::path(rootPath).filename().u8string();

                    tabs.emplace_back(Globals::gData.addTab(std::move(rootTab)));
                }

                for (const auto &entry : std::filesystem::directory_iterator(path))
                {
                    if (entry.is_directory())
                    {
                        auto path = entry.path().u8string();
                        std::transform(path.begin(), path.end(), path.begin(),
                                       [](char c) { return c == '\\' ? '/' : c; });

                        const std::filesystem::path &subFolder(path);

                        if (!subFolder.empty() && !Globals::gData.doesTabExist(path))
                        {
                            Tab subFolderTab;
                            subFolderTab.path = path;
                            subFolderTab.sounds = getTabContent(subFolderTab);
                            subFolderTab.name = subFolder.filename().u8string();

                            if (!subFolderTab.sounds.empty())
                            {
                                tabs.emplace_back(Globals::gData.addTab(std::move(subFolderTab)));
                            }
                        }
                    }
                }

                return tabs;
            }
            Fancy::fancy.logTime().warning() << "Selected Folder does not exist!" << std::endl;
            onError(Enums::ErrorCode::FolderDoesNotExist);
        }

        return {};
    }
#if defined(__linux__)
    std::optional<PlayingSound> Window::playSound(const std::uint32_t &id)
    {
        if (keyboardPlaybackBlocked())
            return std::nullopt;
        const auto playSoundStart = std::chrono::steady_clock::now();
        const auto lookupStart = std::chrono::steady_clock::now();
        auto sound = Globals::gData.getSound(id);
        const auto lookupEnd = std::chrono::steady_clock::now();
        Helpers::logTiming("playSound(" + std::to_string(id) + ") lookup took " +
                           std::to_string(
                               std::chrono::duration_cast<std::chrono::microseconds>(lookupEnd - lookupStart).count()) +
                           "us");
        Fancy::fancy.logTime().message()
            << "playSound(" << id << ") lookup took "
            << std::chrono::duration_cast<std::chrono::microseconds>(lookupEnd - lookupStart).count() << "us"
            << std::endl;
        if (sound)
        {
            const auto pitchFactor = Audio::createRandomPitchFactor();
            if (!Globals::gSettings.allowOverlapping)
            {
                stopSounds(true);
            }
            const auto routeOutputs = [&] {
                const auto routingStart = std::chrono::steady_clock::now();
                bool moveSuccess = false;
                bool available = false;
                for (const auto &outputApp : Globals::gSettings.outputs)
                {
                    auto app = Globals::gAudioBackend->getRecordingApp(outputApp);
                    if (!app)
                        continue;
                    available = true;
                    if (Globals::gAudioBackend->inputSoundTo(app))
                    {
                        moveSuccess = true;
                    }
                }
                const auto routingEnd = std::chrono::steady_clock::now();
                Helpers::logTiming("playSound(" + std::to_string(id) + ") routing took " +
                                   std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
                                                      routingEnd - routingStart)
                                                      .count()) +
                                   "us");
                Fancy::fancy.logTime().message()
                    << "playSound(" << id << ") routing took "
                    << std::chrono::duration_cast<std::chrono::microseconds>(routingEnd - routingStart).count()
                    << "us" << std::endl;
                return !available || moveSuccess;
            };
            const bool routeFirst = Globals::gAudioBackend && !Globals::gSettings.outputs.empty() &&
                                    Globals::gSettings.audioBackend == Enums::BackendType::PipeWire;
            if (routeFirst && !routeOutputs())
            {
                onError(Enums::ErrorCode::FailedToMoveToSink);
                return std::nullopt;
            }

            if (Globals::gSettings.muteDuringPlayback)
            {
                if (Globals::gAudioBackend)
                {
                    if (!Globals::gAudioBackend->muteInput(true))
                    {
                        onError(Enums::ErrorCode::FailedToMute);
                    }
                }
            }
            if (!Globals::gSettings.pushToTalkKeys.empty())
            {
                Globals::gHotKeys.pressKeys(Globals::gSettings.pushToTalkKeys);
            }

            const auto localPlayStart = std::chrono::steady_clock::now();
            auto playingSound = Globals::gAudio.play(*sound, std::nullopt, pitchFactor);
            const auto localPlayEnd = std::chrono::steady_clock::now();
            Helpers::logTiming("playSound(" + std::to_string(id) + ") local gAudio.play took " +
                               std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(localPlayEnd -
                                                                                                     localPlayStart)
                                                  .count()) +
                               "us");
            Fancy::fancy.logTime().message()
                << "playSound(" << id << ") local gAudio.play took "
                << std::chrono::duration_cast<std::chrono::microseconds>(localPlayEnd - localPlayStart).count()
                << "us" << std::endl;
            const auto remotePlayStart = std::chrono::steady_clock::now();
            auto remotePlayingSound = Globals::gAudio.play(*sound, Globals::gAudio.nullSink, pitchFactor);
            const auto remotePlayEnd = std::chrono::steady_clock::now();
            Helpers::logTiming("playSound(" + std::to_string(id) + ") remote gAudio.play took " +
                               std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(remotePlayEnd -
                                                                                                     remotePlayStart)
                                                  .count()) +
                               "us");
            Fancy::fancy.logTime().message()
                << "playSound(" << id << ") remote gAudio.play took "
                << std::chrono::duration_cast<std::chrono::microseconds>(remotePlayEnd - remotePlayStart).count()
                << "us" << std::endl;

            if (playingSound && remotePlayingSound)
            {
                groupedSounds->insert({playingSound->id, remotePlayingSound->id});
                if (Globals::gSettings.outputs.empty() && playingSound)
                {
                    const auto playSoundEnd = std::chrono::steady_clock::now();
                    Helpers::logTiming("playSound(" + std::to_string(id) + ") total took " +
                                       std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
                                                          playSoundEnd - playSoundStart)
                                                          .count()) +
                                       "us");
                    Fancy::fancy.logTime().message()
                        << "playSound(" << id << ") total took "
                        << std::chrono::duration_cast<std::chrono::microseconds>(playSoundEnd - playSoundStart).count()
                        << "us" << std::endl;
                    return *playingSound;
                }
                if (!Globals::gSettings.outputs.empty() && Globals::gAudioBackend)
                {
                    if (!routeFirst && !routeOutputs())
                    {
                        if (playingSound)
                            stopSound(playingSound->id);
                        if (remotePlayingSound)
                            stopSound(remotePlayingSound->id);

                        onError(Enums::ErrorCode::FailedToMoveToSink);
                        return std::nullopt;
                    }

                    const auto playSoundEnd = std::chrono::steady_clock::now();
                    Helpers::logTiming("playSound(" + std::to_string(id) + ") total took " +
                                       std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
                                                          playSoundEnd - playSoundStart)
                                                          .count()) +
                                       "us");
                    Fancy::fancy.logTime().message()
                        << "playSound(" << id << ") total took "
                        << std::chrono::duration_cast<std::chrono::microseconds>(playSoundEnd - playSoundStart).count()
                        << "us" << std::endl;
                    return *playingSound;
                }
            }
            if (playingSound)
                Globals::gAudio.stop(playingSound->id);
            if (remotePlayingSound)
                Globals::gAudio.stop(remotePlayingSound->id);
            if (Globals::gAudio.getPlayingSounds().empty())
                onAllSoundsFinished();
        }
        else
        {
            Fancy::fancy.logTime().failure() << "Sound " << id << " not found" << std::endl;
            onError(Enums::ErrorCode::SoundNotFound);
            return std::nullopt;
        }

        Fancy::fancy.logTime().failure() << "Failed to play sound " << id << std::endl;
        onError(Enums::ErrorCode::FailedToPlay);
        return std::nullopt;
    }
#else
    std::optional<AudioDevice> Window::getCachedOutputDevice(const std::string &name)
    {
        if (cachedOutputName && cachedOutputDevice && *cachedOutputName == name)
        {
            return cachedOutputDevice;
        }

        cachedOutputName = name;
        cachedOutputDevice = Globals::gAudio.getAudioDevice(name);
        return cachedOutputDevice;
    }
    void Window::clearCachedOutputDevice()
    {
        cachedOutputName.reset();
        cachedOutputDevice.reset();
    }
    std::optional<PlayingSound> Window::playSound(const std::uint32_t &id)
    {
        const auto playSoundStart = std::chrono::steady_clock::now();
        long long lookupUs = 0;
        long long stopUs = 0;
        long long muteUs = 0;
        long long pttUs = 0;
        long long localPlayUs = 0;
        long long outputLookupUs = 0;
        long long remotePlayUs = 0;
        long long remoteRetryUs = 0;
        long long groupedSoundsUs = 0;
        auto logPlaySummary = [&](const char *result) {
            const auto playSoundEnd = std::chrono::steady_clock::now();
            const auto totalUs = std::chrono::duration_cast<std::chrono::microseconds>(playSoundEnd - playSoundStart)
                                     .count();
            Helpers::logTiming("PERF playSound(" + std::to_string(id) + ") summary result=" + result +
                               " lookup=" + std::to_string(lookupUs) + "us stop=" + std::to_string(stopUs) +
                               "us mute=" + std::to_string(muteUs) + "us ptt=" + std::to_string(pttUs) +
                               "us localPlay=" + std::to_string(localPlayUs) +
                               "us outputLookup=" + std::to_string(outputLookupUs) +
                               "us remotePlay=" + std::to_string(remotePlayUs) +
                               "us remoteRetry=" + std::to_string(remoteRetryUs) +
                               "us groupedSounds=" + std::to_string(groupedSoundsUs) +
                               "us total=" + std::to_string(totalUs) + "us");
            return playSoundEnd;
        };
        const auto lookupStart = std::chrono::steady_clock::now();
        auto sound = Globals::gData.getSound(id);
        const auto lookupEnd = std::chrono::steady_clock::now();
        lookupUs = std::chrono::duration_cast<std::chrono::microseconds>(lookupEnd - lookupStart).count();
        Helpers::logTiming("playSound(" + std::to_string(id) + ") lookup took " +
                           std::to_string(
                               std::chrono::duration_cast<std::chrono::microseconds>(lookupEnd - lookupStart).count()) +
                           "us");
        Fancy::fancy.logTime().message()
            << "playSound(" << id << ") lookup took "
            << std::chrono::duration_cast<std::chrono::microseconds>(lookupEnd - lookupStart).count() << "us"
            << std::endl;
        if (sound)
        {
            const auto pitchFactor = Audio::createRandomPitchFactor();
            if (!Globals::gSettings.allowOverlapping)
            {
                const auto stopStart = std::chrono::steady_clock::now();
                stopSounds();
                const auto stopEnd = std::chrono::steady_clock::now();
                stopUs = std::chrono::duration_cast<std::chrono::microseconds>(stopEnd - stopStart).count();
                Helpers::logTiming("playSound(" + std::to_string(id) + ") stopSounds took " +
                                   std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(stopEnd -
                                                                                                         stopStart)
                                                      .count()) +
                                   "us");
            }
            if (Globals::gSettings.muteDuringPlayback)
            {
                const auto muteStart = std::chrono::steady_clock::now();
                if (Globals::gWinSound && Globals::gWinSound->getMic())
                {
                    if (!Globals::gWinSound->getMic()->mute(true))
                    {
                        onError(Enums::ErrorCode::FailedToMute);
                    }
                }
                const auto muteEnd = std::chrono::steady_clock::now();
                muteUs = std::chrono::duration_cast<std::chrono::microseconds>(muteEnd - muteStart).count();
                Helpers::logTiming("playSound(" + std::to_string(id) + ") muteDuringPlayback took " +
                                   std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(muteEnd -
                                                                                                         muteStart)
                                                      .count()) +
                                   "us");
            }
            if (!Globals::gSettings.pushToTalkKeys.empty())
            {
                const auto pttStart = std::chrono::steady_clock::now();
                Globals::gHotKeys.pressKeys(Globals::gSettings.pushToTalkKeys);
                const auto pttEnd = std::chrono::steady_clock::now();
                pttUs = std::chrono::duration_cast<std::chrono::microseconds>(pttEnd - pttStart).count();
                Helpers::logTiming("playSound(" + std::to_string(id) + ") push-to-talk pressKeys took " +
                                   std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(pttEnd -
                                                                                                         pttStart)
                                                      .count()) +
                                   "us");
            }

            if (Globals::gSettings.outputs.empty() && !Globals::gSettings.useAsDefaultDevice)
            {
                const auto localPlayStart = std::chrono::steady_clock::now();
                auto playingSound = Globals::gAudio.play(*sound, std::nullopt, pitchFactor);
                const auto localPlayEnd = std::chrono::steady_clock::now();
                localPlayUs = std::chrono::duration_cast<std::chrono::microseconds>(localPlayEnd - localPlayStart)
                                  .count();
                Helpers::logTiming("playSound(" + std::to_string(id) + ") local gAudio.play took " +
                                   std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
                                                      localPlayEnd - localPlayStart)
                                                      .count()) +
                                   "us");
                Fancy::fancy.logTime().message()
                    << "playSound(" << id << ") local gAudio.play took "
                    << std::chrono::duration_cast<std::chrono::microseconds>(localPlayEnd - localPlayStart).count()
                    << "us" << std::endl;
                const auto playSoundEnd = logPlaySummary(playingSound ? "local-only-ok" : "local-only-failed");
                Helpers::logTiming("playSound(" + std::to_string(id) + ") total took " +
                                   std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
                                                      playSoundEnd - playSoundStart)
                                                      .count()) +
                                   "us");
                Fancy::fancy.logTime().message()
                    << "playSound(" << id << ") total took "
                    << std::chrono::duration_cast<std::chrono::microseconds>(playSoundEnd - playSoundStart).count()
                    << "us" << std::endl;
                return playingSound;
            }

            const auto localPlayStart = std::chrono::steady_clock::now();
            auto playingSound = Globals::gAudio.play(*sound, std::nullopt, pitchFactor);
            const auto localPlayEnd = std::chrono::steady_clock::now();
            localPlayUs = std::chrono::duration_cast<std::chrono::microseconds>(localPlayEnd - localPlayStart).count();
            Helpers::logTiming("playSound(" + std::to_string(id) + ") local gAudio.play took " +
                               std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(localPlayEnd -
                                                                                                     localPlayStart)
                                                  .count()) +
                               "us");
            Fancy::fancy.logTime().message()
                << "playSound(" << id << ") local gAudio.play took "
                << std::chrono::duration_cast<std::chrono::microseconds>(localPlayEnd - localPlayStart).count()
                << "us" << std::endl;
            const auto deviceLookupStart = std::chrono::steady_clock::now();
            auto playbackDevice = getCachedOutputDevice(Globals::gSettings.outputs.front());
            const auto deviceLookupEnd = std::chrono::steady_clock::now();
            outputLookupUs =
                std::chrono::duration_cast<std::chrono::microseconds>(deviceLookupEnd - deviceLookupStart).count();
            Helpers::logTiming("playSound(" + std::to_string(id) + ") output device lookup took " +
                               std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
                                                  deviceLookupEnd - deviceLookupStart)
                                                  .count()) +
                               "us");
            Fancy::fancy.logTime().message()
                << "playSound(" << id << ") output device lookup took "
                << std::chrono::duration_cast<std::chrono::microseconds>(deviceLookupEnd - deviceLookupStart).count()
                << "us" << std::endl;

            if (playbackDevice && !playbackDevice->isDefault)
            {
                const auto remotePlayStart = std::chrono::steady_clock::now();
                auto remotePlayingSound = Globals::gAudio.play(*sound, playbackDevice, pitchFactor);
                if (!remotePlayingSound)
                {
                    const auto retryStart = std::chrono::steady_clock::now();
                    clearCachedOutputDevice();
                    playbackDevice = getCachedOutputDevice(Globals::gSettings.outputs.front());
                    if (playbackDevice && !playbackDevice->isDefault)
                    {
                        remotePlayingSound = Globals::gAudio.play(*sound, playbackDevice, pitchFactor);
                    }
                    const auto retryEnd = std::chrono::steady_clock::now();
                    remoteRetryUs = std::chrono::duration_cast<std::chrono::microseconds>(retryEnd - retryStart)
                                        .count();
                    Helpers::logTiming("playSound(" + std::to_string(id) + ") remote retry took " +
                                       std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(retryEnd -
                                                                                                             retryStart)
                                                          .count()) +
                                       "us");
                }
                const auto remotePlayEnd = std::chrono::steady_clock::now();
                remotePlayUs =
                    std::chrono::duration_cast<std::chrono::microseconds>(remotePlayEnd - remotePlayStart).count();
                Helpers::logTiming("playSound(" + std::to_string(id) + ") remote gAudio.play took " +
                                   std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
                                                      remotePlayEnd - remotePlayStart)
                                                      .count()) +
                                   "us");
                Fancy::fancy.logTime().message()
                    << "playSound(" << id << ") remote gAudio.play took "
                    << std::chrono::duration_cast<std::chrono::microseconds>(remotePlayEnd - remotePlayStart).count()
                    << "us" << std::endl;
                if (playingSound && remotePlayingSound)
                {
                    const auto groupStart = std::chrono::steady_clock::now();
                    groupedSounds->insert({playingSound->id, remotePlayingSound->id});
                    const auto groupEnd = std::chrono::steady_clock::now();
                    groupedSoundsUs =
                        std::chrono::duration_cast<std::chrono::microseconds>(groupEnd - groupStart).count();
                    Helpers::logTiming("playSound(" + std::to_string(id) + ") groupedSounds insert took " +
                                       std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(groupEnd -
                                                                                                             groupStart)
                                                          .count()) +
                                       "us");
                    const auto playSoundEnd = logPlaySummary("local-remote-ok");
                    Helpers::logTiming("playSound(" + std::to_string(id) + ") total took " +
                                       std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
                                                          playSoundEnd - playSoundStart)
                                                          .count()) +
                                       "us");
                    Fancy::fancy.logTime().message()
                        << "playSound(" << id << ") total took "
                        << std::chrono::duration_cast<std::chrono::microseconds>(playSoundEnd - playSoundStart).count()
                        << "us" << std::endl;
                    return *playingSound;
                }

                if (playingSound)
                    stopSound(playingSound->id);

                if (remotePlayingSound)
                    stopSound(remotePlayingSound->id);

                Fancy::fancy.logTime().failure() << "Failed to play sound " << id << std::endl;
                onError(Enums::ErrorCode::FailedToPlay);
                logPlaySummary("local-remote-failed");
                return std::nullopt;
            }

            const auto playSoundEnd = logPlaySummary(playingSound ? "local-default-ok" : "local-default-failed");
            Helpers::logTiming("playSound(" + std::to_string(id) + ") total took " +
                               std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(playSoundEnd -
                                                                                                     playSoundStart)
                                                  .count()) +
                               "us");
            Fancy::fancy.logTime().message()
                << "playSound(" << id << ") total took "
                << std::chrono::duration_cast<std::chrono::microseconds>(playSoundEnd - playSoundStart).count()
                << "us" << std::endl;
            return *playingSound;
        }

        Fancy::fancy.logTime().failure() << "Sound " << id << " not found" << std::endl;
        onError(Enums::ErrorCode::SoundNotFound);
        logPlaySummary("sound-not-found");
        return std::nullopt;
    }
#endif
    std::optional<PlayingSound> Window::pauseSound(const std::uint32_t &id)
    {
        std::optional<std::uint32_t> remoteSoundId;
        if (!Globals::gSettings.outputs.empty() && !Globals::gSettings.useAsDefaultDevice)
        {
            auto scoped = groupedSounds.scoped();
            if (scoped->find(id) == scoped->end())
            {
                if (!Globals::gSettings.outputs.empty() || !Globals::gSettings.useAsDefaultDevice)
                {
                    Fancy::fancy.logTime().warning() << "Failed to find remoteSound of sound " << id << std::endl;
                }
            }
            else
            {
                remoteSoundId = scoped->at(id);
            }
        }
        auto playingSound = Globals::gAudio.pause(id);
        if (remoteSoundId)
        {
            Globals::gAudio.pause(*remoteSoundId);
        }

        if (playingSound)
        {
            return *playingSound;
        }

        Fancy::fancy.logTime().warning() << "Failed to pause sound " << id << std::endl;
        onError(Enums::ErrorCode::FailedToPause);
        return std::nullopt;
    }
    std::optional<PlayingSound> Window::resumeSound(const std::uint32_t &id)
    {
        std::optional<std::uint32_t> remoteSoundId;
        if (!Globals::gSettings.outputs.empty() && !Globals::gSettings.useAsDefaultDevice)
        {
            auto scoped = groupedSounds.scoped();
            if (scoped->find(id) == scoped->end())
            {
                if (!Globals::gSettings.outputs.empty() || !Globals::gSettings.useAsDefaultDevice)
                {
                    Fancy::fancy.logTime().warning() << "Failed to find remoteSound of sound " << id << std::endl;
                }
            }
            else
            {
                remoteSoundId = scoped->at(id);
            }
        }
        auto playingSound = Globals::gAudio.resume(id);
        if (remoteSoundId)
        {
            Globals::gAudio.resume(*remoteSoundId);
        }

        if (playingSound)
        {
            return *playingSound;
        }

        Fancy::fancy.logTime().warning() << "Failed to resume sound " << id << std::endl;
        onError(Enums::ErrorCode::FailedToResume);
        return std::nullopt;
    }
    std::optional<PlayingSound> Window::seekSound(const std::uint32_t &id, std::uint64_t seekTo)
    {
        std::optional<std::uint32_t> remoteSoundId;
        if (!Globals::gSettings.outputs.empty() && !Globals::gSettings.useAsDefaultDevice)
        {
            auto scoped = groupedSounds.scoped();
            if (scoped->find(id) == scoped->end())
            {
                if (!Globals::gSettings.outputs.empty() || !Globals::gSettings.useAsDefaultDevice)
                {
                    Fancy::fancy.logTime().warning() << "Failed to find remoteSound of sound " << id << std::endl;
                }
            }
            else
            {
                remoteSoundId = scoped->at(id);
            }
        }
        auto playingSound = Globals::gAudio.seek(id, seekTo);
        if (remoteSoundId)
        {
            Globals::gAudio.seek(*remoteSoundId, seekTo);
        }

        if (playingSound)
        {
            return *playingSound;
        }

        Fancy::fancy.logTime().warning() << "Failed to seek sound " << id << " to " << seekTo << std::endl;
        onError(Enums::ErrorCode::FailedToSeek);
        return std::nullopt;
    }
    std::optional<PlayingSound> Window::repeatSound(const std::uint32_t &id, bool shouldRepeat)
    {
        std::optional<std::uint32_t> remoteSoundId;
        if (!Globals::gSettings.outputs.empty() && !Globals::gSettings.useAsDefaultDevice)
        {
            auto scoped = groupedSounds.scoped();
            if (scoped->find(id) == scoped->end())
            {
                if (!Globals::gSettings.outputs.empty() || !Globals::gSettings.useAsDefaultDevice)
                {
                    Fancy::fancy.logTime().warning() << "Failed to find remoteSound of sound " << id << std::endl;
                }
            }
            else
            {
                remoteSoundId = scoped->at(id);
            }
        }
        auto playingSound = Globals::gAudio.repeat(id, shouldRepeat);
        if (remoteSoundId)
        {
            Globals::gAudio.repeat(*remoteSoundId, shouldRepeat);
        }

        if (playingSound)
        {
            return *playingSound;
        }

        Fancy::fancy.logTime().failure() << "Failed to set repeat-state of sound " << id << " to " << shouldRepeat
                                         << std::endl;
        onError(Enums::ErrorCode::FailedToRepeat);
        return std::nullopt;
    }
    std::vector<Tab> Window::removeTab(const std::uint32_t &id)
    {
        Globals::gData.removeTabById(id);
        return Globals::gData.getTabs();
    }
    bool Window::stopSound(const std::uint32_t &id)
    {
        std::optional<std::uint32_t> remoteSoundId;
        if (!Globals::gSettings.outputs.empty() && !Globals::gSettings.useAsDefaultDevice)
        {
            auto scoped = groupedSounds.scoped();
            if (scoped->find(id) == scoped->end())
            {
                Fancy::fancy.logTime().warning() << "Failed to find remoteSound of sound " << id << std::endl;
                return false;
            }

            remoteSoundId = scoped->at(id);
        }

        auto status = Globals::gAudio.stop(id);
        if (remoteSoundId)
        {
            Globals::gAudio.stop(*remoteSoundId);
            groupedSounds->erase(id);
        }

        if (Globals::gAudio.getPlayingSounds().empty())
        {
            onAllSoundsFinished();
        }

        return status;
    }
    std::optional<std::string> Window::saveRollingRecording()
    {
        auto currentTab = Globals::gData.getTab(Globals::gSettings.selectedTab);
        std::filesystem::path fallbackPath = currentTab ? std::filesystem::path(currentTab->path) : std::filesystem::current_path();
        std::filesystem::path savePath = Globals::gSettings.rollingRecordingPath;
        if (savePath.empty())
            savePath = fallbackPath;
        std::error_code pathError;
        if (!std::filesystem::is_directory(savePath, pathError) || !Helpers::mountAvailable(savePath))
        {
            Fancy::fancy.logTime().failure() << "Recording folder unavailable: " << savePath << std::endl;
            return std::nullopt;
        }

        auto savedPath = Globals::gAudio.saveRollingRecording(savePath);
        std::error_code equivalentError;
        if (savedPath && currentTab && std::filesystem::equivalent(savePath, fallbackPath, equivalentError))
        {
            refreshTab(Globals::gSettings.selectedTab);
        }

        return savedPath;
    }
    void Window::stopSounds(bool sync)
    {
        if (!sync)
        {
            Globals::gQueue.push_unique(0, []() { Globals::gAudio.stopAll(); });
        }
        else
        {
            Globals::gAudio.stopAll();
        }

        onAllSoundsFinished();
        groupedSounds->clear();

#if defined(__linux__)
        if (Globals::gAudioBackend)
        {
            if (!Globals::gAudioBackend->finishSoundInput())
            {
                onError(Enums::ErrorCode::FailedToMoveBack);
            }
            if (!Globals::gAudioBackend->stopAllPassthrough())
            {
                onError(Enums::ErrorCode::FailedToMoveBackPassthrough);
            }
        }
#endif
    }
    std::optional<Sound> Window::setCustomLocalVolume(const std::uint32_t &id, const std::optional<int> &localVolume)
    {
        auto sound = Globals::gData.getSound(id);
        if (sound)
        {
            sound->get().localVolume = localVolume;

            for (auto &playingSound : Globals::gAudio.getPlayingSounds())
            {
                if (playingSound.sound.id == sound->get().id && playingSound.playbackDevice.isDefault)
                {
                    playingSound.raw.device.load()->masterVolumeFactor =
                        static_cast<float>(localVolume ? *localVolume : Globals::gSettings.localVolume) / 100.f;
                }
            }

            return *sound;
        }

        Fancy::fancy.logTime().failure() << "Failed to set custom local volume for sound " << id
                                         << ", sound does not exist" << std::endl;
        onError(Enums::ErrorCode::FailedToSetCustomVolume);
        return std::nullopt;
    }
    std::optional<Sound> Window::setCustomRemoteVolume(const std::uint32_t &id, const std::optional<int> &remoteVolume)
    {
        auto sound = Globals::gData.getSound(id);
        if (sound)
        {
            sound->get().remoteVolume = remoteVolume;

            for (auto &playingSound : Globals::gAudio.getPlayingSounds())
            {
                if (playingSound.sound.id == sound->get().id && !playingSound.playbackDevice.isDefault)
                {
                    playingSound.raw.device.load()->masterVolumeFactor =
                        static_cast<float>(remoteVolume ? *remoteVolume : Globals::gSettings.remoteVolume) / 100.f;
                }
            }

            return *sound;
        }

        Fancy::fancy.logTime().failure() << "Failed to set custom remote volume for sound " << id
                                         << ", sound does not exist" << std::endl;
        onError(Enums::ErrorCode::FailedToSetCustomVolume);
        return std::nullopt;
    }
    Settings Window::changeSettings(Settings settings)
    {
        auto oldSettings = Globals::gSettings;
        Globals::gSettings = settings;

        if ((settings.localVolume != oldSettings.localVolume || settings.remoteVolume != oldSettings.remoteVolume) &&
            !Globals::gAudio.getPlayingSounds().empty())
        {
            for (const auto &playingSound : Globals::gAudio.getPlayingSounds())
            {
                int newVolume = 0;
                const auto &sound = playingSound.sound;

                if (playingSound.playbackDevice.isDefault)
                {
                    newVolume = sound.localVolume ? *sound.localVolume : Globals::gSettings.localVolume;
                }
                else
                {
                    newVolume = sound.remoteVolume ? *sound.remoteVolume : Globals::gSettings.remoteVolume;
                }

                playingSound.raw.device.load()->masterVolumeFactor = static_cast<float>(newVolume) / 100.f;
            }
        }

#if defined(__linux__)
        if (settings.audioBackend != oldSettings.audioBackend)
        {
            stopSounds(true);

            if (Globals::gAudioBackend)
            {
                Globals::gAudioBackend->destroy();
            }

            Globals::gAudioBackend = AudioBackend::createInstance(settings.audioBackend);
            Globals::gAudio.setup();
        }
        if (Globals::gAudioBackend)
        {
            if (!Globals::gAudio.getPlayingSounds().empty())
            {
                if (settings.muteDuringPlayback && !oldSettings.muteDuringPlayback)
                {
                    if (!Globals::gAudioBackend->muteInput(true))
                    {
                        onError(Enums::ErrorCode::FailedToMute);
                    }
                }
                else if (!settings.muteDuringPlayback && oldSettings.muteDuringPlayback)
                {
                    if (!Globals::gAudioBackend->muteInput(false))
                    {
                        onError(Enums::ErrorCode::FailedToMute);
                    }
                }
            }
            if (!settings.useAsDefaultDevice && oldSettings.useAsDefaultDevice)
            {
                if (!Globals::gAudioBackend->revertDefault())
                {
                    onError(Enums::ErrorCode::FailedToRevertDefaultSource);
                }
            }
            else if (settings.useAsDefaultDevice && !oldSettings.useAsDefaultDevice)
            {
                Globals::gSettings.outputs.clear();
                if (!Globals::gAudioBackend->stopSoundInput())
                {
                    onError(Enums::ErrorCode::FailedToMoveBack);
                }
                if (!Globals::gAudioBackend->useAsDefault())
                {
                    onError(Enums::ErrorCode::FailedToSetDefaultSource);
                }
            }
            if (settings.outputs != oldSettings.outputs)
            {
                if (!settings.allowMultipleOutputs && settings.outputs.size() > 1)
                {
                    Fancy::fancy.logTime().warning() << "Allow Multiple Outputs is off but got multiple output apps, "
                                                        "falling back to first output in list"
                                                     << std::endl;

                    settings.outputs = {settings.outputs.front()};
                }

                if (!Globals::gAudioBackend->stopSoundInput())
                {
                    onError(Enums::ErrorCode::FailedToMoveBack);
                }

                for (const auto &outputApp : settings.outputs)
                {
                    if ((!settings.useAsDefaultDevice && Globals::gAudioBackend->privateMixer()) ||
                        !Globals::gAudio.getPlayingSounds().empty())
                    {
                        auto app = Globals::gAudioBackend->getRecordingApp(outputApp);
                        if (app && !Globals::gAudioBackend->inputSoundTo(app))
                        {
                            onError(Enums::ErrorCode::FailedToMoveToSink);
                        }
                    }
                }
            }
        }
#elif defined(_WIN32)
        if (settings.outputs != oldSettings.outputs || settings.useAsDefaultDevice != oldSettings.useAsDefaultDevice)
        {
            clearCachedOutputDevice();
        }
        if (Globals::gWinSound)
        {
            if (!Globals::gAudio.getPlayingSounds().empty())
            {
                if (settings.muteDuringPlayback && !oldSettings.muteDuringPlayback)
                {
                    if (Globals::gWinSound->getMic())
                    {
                        if (!Globals::gWinSound->getMic()->mute(true))
                        {
                            onError(Enums::ErrorCode::FailedToMute);
                        }
                    }
                }
                else if (!settings.muteDuringPlayback && oldSettings.muteDuringPlayback)
                {
                    if (Globals::gWinSound->getMic())
                    {
                        if (!Globals::gWinSound->getMic()->mute(false))
                        {
                            onError(Enums::ErrorCode::FailedToMute);
                        }
                    }
                }
            }
        }
#endif
        return Globals::gSettings;
    }
    void Window::onHotKeyReceived([[maybe_unused]] const std::vector<int> &keys)
    {
        Globals::gHotKeys.shouldNotify(false);
    }
    std::optional<Tab> Window::refreshTab(const std::uint32_t &id)
    {
        auto tab = Globals::gData.getTab(id);
        if (tab)
        {
            tab->sounds = getTabContent(*tab);
            auto newTab = Globals::gData.setTab(id, *tab);
            if (newTab)
            {
                return newTab;
            }
        }
        Fancy::fancy.logTime().failure() << "Failed to refresh tab " << id << " tab does not exist" << std::endl;
        onError(Enums::ErrorCode::TabDoesNotExist);
        return std::nullopt;
    }
    std::optional<Tab> Window::setSortMode(const std::uint32_t &id, Enums::SortMode sortMode)
    {
        auto tab = Globals::gData.getTab(id);
        if (tab)
        {
            tab->sortMode = sortMode;
            tab->sounds = getTabContent(*tab);
            auto newTab = Globals::gData.setTab(id, *tab);
            if (newTab)
            {
                return newTab;
            }
        }

        Fancy::fancy.logTime().failure() << "Failed to change sortMode for tab " << id << " tab does not exist"
                                         << std::endl;
        onError(Enums::ErrorCode::TabDoesNotExist);
        return std::nullopt;
    }
    std::optional<Sound> Window::setHotkey(const std::uint32_t &id, const std::vector<int> &hotkeys)
    {
        auto sound = Globals::gData.getSound(id);
        if (sound)
        {
            auto &realSound = sound->get();
            realSound.hotkeyLayouts.resize(HotkeyLayoutCount);
            realSound.hotkeyLayouts.at(Globals::gSettings.hotkeyLayout) = hotkeys;
            realSound.hotkeys = realSound.hotkeyLayouts.front();
            return sound->get();
        }
        Fancy::fancy.logTime().failure() << "Failed to set hotkey for sound " << id << ", sound does not exist"
                                         << std::endl;
        onError(Enums::ErrorCode::FailedToSetHotkey);
        return std::nullopt;
    }
    std::vector<Tab> Window::changeTabOrder(const std::vector<int> &newOrder)
    {
        std::vector<Tab> newTabs;
        newTabs.reserve(newOrder.size());

        for (auto tabId : newOrder)
        {
            newTabs.emplace_back(*Globals::gData.getTab(tabId));
        }
        Globals::gData.setTabs(newTabs);
        return Globals::gData.getTabs();
    }
#if defined(__linux__)
    std::vector<std::shared_ptr<IconRecordingApp>> Window::getOutputs()
    {
        // Use the same ID as the saved preference, even if a stream changes its display name.

        std::vector<std::shared_ptr<IconRecordingApp>> uniqueStreams;

        if (Globals::gAudioBackend)
        {
            auto streams = Globals::gAudioBackend->getRecordingApps();
            for (auto &stream : streams)
            {
                if (!stream || stream->application.empty() || stream->application.find("soundux") != std::string::npos)
                {
                    continue;
                }

                auto item = std::find_if(std::begin(uniqueStreams), std::end(uniqueStreams),
                                         [&](const auto &_stream) { return stream->application == _stream->application; });
                if (item == std::end(uniqueStreams))
                {
                    auto iconStream = std::make_shared<IconRecordingApp>(*stream);
                    if (Globals::gIcons)
                    {
                        if (auto pulseApp = std::dynamic_pointer_cast<PulseRecordingApp>(stream); pulseApp)
                        {
                            auto icon = Soundux::Globals::gIcons->getIcon(static_cast<int>(pulseApp->pid));
                            if (icon)
                            {
                                iconStream->appIcon = *icon;
                            }
                        }
                        else if (auto pipeWireApp = std::dynamic_pointer_cast<PipeWireRecordingApp>(stream);
                                 pipeWireApp)
                        {
                            auto icon = Soundux::Globals::gIcons->getIcon(static_cast<int>(pipeWireApp->pid));
                            if (icon)
                            {
                                iconStream->appIcon = *icon;
                            }
                        }
                    }

                    uniqueStreams.emplace_back(iconStream);
                }
            }
        }

        return uniqueStreams;
    }
    std::vector<std::shared_ptr<IconPlaybackApp>> Window::getPlayback()
    {
        std::vector<std::shared_ptr<IconPlaybackApp>> uniqueStreams;

        if (Globals::gAudioBackend)
        {
            auto streams = Globals::gAudioBackend->getPlaybackApps();

            for (auto &stream : streams)
            {
                if (stream->application.find("soundux") != std::string::npos)
                {
                    continue;
                }

                auto item = std::find_if(std::begin(uniqueStreams), std::end(uniqueStreams),
                                         [&](const auto &_stream) { return stream->name == _stream->name; });
                if (stream && item == std::end(uniqueStreams))
                {
                    auto iconStream = std::make_shared<IconPlaybackApp>(*stream);

                    if (Globals::gIcons)
                    {
                        if (auto pulseApp = std::dynamic_pointer_cast<PulsePlaybackApp>(stream); pulseApp)
                        {
                            auto icon = Soundux::Globals::gIcons->getIcon(static_cast<int>(pulseApp->pid));
                            if (icon)
                            {
                                iconStream->appIcon = *icon;
                            }
                        }
                        if (auto pipeWireApp = std::dynamic_pointer_cast<PipeWirePlaybackApp>(stream); pipeWireApp)
                        {
                            auto icon = Soundux::Globals::gIcons->getIcon(static_cast<int>(pipeWireApp->pid));
                            if (icon)
                            {
                                iconStream->appIcon = *icon;
                            }
                        }
                    }

                    uniqueStreams.emplace_back(iconStream);
                }
            }
        }

        return uniqueStreams;
    }
    bool Window::startPassthrough(const std::string &name)
    {
        bool success = true;
        if (Globals::gAudioBackend && !Globals::gSettings.outputs.empty())
        {
            for (const auto &outputApp : Globals::gSettings.outputs)
            {
                auto app = Globals::gAudioBackend->getRecordingApp(outputApp);
                if (app && !Globals::gAudioBackend->inputSoundTo(app))
                {
                    onError(Enums::ErrorCode::FailedToMoveToSink);
                    success = false;
                }
            }

            if (success)
            {
                if (!Globals::gAudioBackend->passthroughFrom(Globals::gAudioBackend->getPlaybackApp(name)))
                {
                    success = false;
                }
            }

            if (!success)
            {
                onError(Enums::ErrorCode::FailedToStartPassthrough);
            }
        }

        return success;
    }
    void Window::stopPassthrough(const std::string &name)
    {
        if (Globals::gAudioBackend)
        {
            if (!Globals::gAudioBackend->privateMixer() && Globals::gAudio.getPlayingSounds().empty() &&
                Globals::gAudioBackend->currentlyPassedThrough().size() == 1)
            {
                if (!Globals::gAudioBackend->stopSoundInput())
                {
                    onError(Enums::ErrorCode::FailedToMoveBack);
                }
            }

            if (!Globals::gAudioBackend->stopPassthrough(name))
            {
                onError(Enums::ErrorCode::FailedToMoveBackPassthrough);
            }
        }
    }
#else
    std::vector<AudioDevice> Window::getOutputs()
    {
        Helpers::logTiming("AUDIO_DEVICE_DIAG Window::getOutputs begin");
        auto outputs = Globals::gAudio.getAudioDevices();
        Helpers::logTiming("AUDIO_DEVICE_DIAG Window::getOutputs returned=" + std::to_string(outputs.size()));
        return outputs;
    }
#endif
    void Window::onSoundFinished(const PlayingSound &sound)
    {
        auto scoped = groupedSounds.scoped();
        if (scoped->find(sound.id) != scoped->end())
        {
            scoped->erase(sound.id);
        }
        scoped.unlock();

        if (Globals::gAudio.getPlayingSounds().size() == 1)
        {
            onAllSoundsFinished();
        }
    }
    void Window::onAllSoundsFinished()
    {
        if (!Globals::gSettings.pushToTalkKeys.empty())
        {
            Globals::gHotKeys.releaseKeys(Globals::gSettings.pushToTalkKeys);
        }

#if defined(__linux__)
        if (Globals::gAudioBackend)
        {
            if (Globals::gSettings.muteDuringPlayback)
            {
                if (!Globals::gAudioBackend->muteInput(false))
                {
                    onError(Enums::ErrorCode::FailedToMute);
                }
            }
            if (Globals::gAudioBackend->currentlyPassedThrough().empty())
            {
                if (!Globals::gAudioBackend->finishSoundInput())
                {
                    onError(Enums::ErrorCode::FailedToMoveBack);
                }
            }
        }
#elif defined(_WIN32)
        if (Globals::gSettings.muteDuringPlayback)
        {
            if (Globals::gWinSound && Globals::gWinSound->getMic())
            {
                if (!Globals::gWinSound->getMic()->mute(false))
                {
                    onError(Enums::ErrorCode::FailedToMute);
                }
            }
        }
#endif
    }
    void Window::onSoundPlayed([[maybe_unused]] const PlayingSound &sound)
    {
        if (!Globals::gSettings.pushToTalkKeys.empty())
        {
            Globals::gHotKeys.pressKeys(Globals::gSettings.pushToTalkKeys);
        }
    }
    void Window::setIsOnFavorites(bool state)
    {
        Globals::gData.isOnFavorites = state;
    }
    bool Window::deleteSound(const std::uint32_t &id)
    {
        auto sound = Globals::gData.getSound(id);
        if (sound)
        {
            if (!Helpers::deleteFile(sound->get().path, Globals::gSettings.deleteToTrash))
            {
                onError(Enums::ErrorCode::FailedToDelete);
                return false;
            }
            return true;
        }

        Fancy::fancy.logTime().failure() << "Sound " << id << " not found" << std::endl;
        onError(Enums::ErrorCode::SoundNotFound);
        return false;
    }
    bool Window::toggleSoundPlayback()
    {
        bool shouldPause = true;
        for (const auto &sound : Globals::gAudio.getPlayingSounds())
        {
            if (sound.paused)
            {
                shouldPause = false;
                break;
            }
        }

        auto soundsCopy = groupedSounds.copy();
        for (const auto &[local, remote] : soundsCopy)
        {
            if (shouldPause)
            {
                pauseSound(local);
            }
            else
            {
                resumeSound(local);
            }
        }

        return shouldPause;
    }
#if defined(__linux__)
    IconRecordingApp::IconRecordingApp(const RecordingApp &base)
    {
        name = base.name;
        application = base.application;
    }
    IconPlaybackApp::IconPlaybackApp(const PlaybackApp &base)
    {
        name = base.name;
        application = base.application;
    }
#endif
} // namespace Soundux::Objects
