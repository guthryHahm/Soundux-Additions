#pragma once
#include <core/enums/enums.hpp>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace Soundux
{
    namespace Objects
    {
        constexpr std::size_t HotkeyLayoutCount = 10;

        struct AudioDevice;

        struct Sound
        {
            std::uint32_t id;
            std::string name;
            std::string path;
            bool isFavorite = false;

            std::vector<int> hotkeys;
            std::vector<std::vector<int>> hotkeyLayouts;
            std::uint64_t modifiedDate;

            std::optional<int> localVolume;
            std::optional<int> remoteVolume;
        };

        struct Tab
        {
            std::uint32_t id; //* Equal to index
            std::string name;
            std::string path;

            std::vector<Sound> sounds;
            bool unavailable = false;
            Enums::SortMode sortMode = Enums::SortMode::ModifiedDate_Descending;
        };
    } // namespace Objects
} // namespace Soundux
