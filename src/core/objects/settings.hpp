#pragma once
#include <core/enums/enums.hpp>
#include <cstdint>
#include <string>
#include <optional>
#include <vector>

namespace Soundux
{
    namespace Objects
    {
        struct Settings
        {
            Enums::BackendType audioBackend = Enums::BackendType::PulseAudio;
            Enums::ViewMode viewMode = Enums::ViewMode::List;
            Enums::Theme theme = Enums::Theme::System;
            std::optional<std::string> language;

            std::vector<int> pushToTalkKeys;
            std::vector<int> stopHotkey;
            std::vector<int> randomPitchHotkey;
            std::vector<int> rollingRecordingHotkey;
            std::uint32_t hotkeyLayout = 0;
            std::string rollingRecordingPath;

            std::vector<std::string> outputs;
            std::uint32_t selectedTab = 0;

            int remoteVolume = 100;
            int localVolume = 50;
            bool syncVolumes = false;

            bool allowMultipleOutputs = false;
            bool hideVirtualSink = false;
            bool requireWaylandKeyboard = false;
            bool useAsDefaultDevice = false;
            bool muteDuringPlayback = false;
            bool allowOverlapping = true;
            bool minimizeToTray = false;
            bool tabHotkeysOnly = false;
            bool deleteToTrash = true;
            bool randomPitch = false;
        };
    } // namespace Objects
} // namespace Soundux
