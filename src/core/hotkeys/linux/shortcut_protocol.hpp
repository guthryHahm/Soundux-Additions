#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <linux/input.h>
#include <set>
#include <vector>

namespace Soundux::Shortcuts
{
    constexpr auto helper = "/usr/local/libexec/soundux-shortcuts";
    constexpr unsigned offset = 8;
    constexpr unsigned maxBindings = 2048;
    constexpr std::array<int, 10> keypad{KEY_KP0, KEY_KP1, KEY_KP2, KEY_KP3, KEY_KP4,
                                        KEY_KP5, KEY_KP6, KEY_KP7, KEY_KP8, KEY_KP9};

    // One local SOCK_SEQPACKET message per update. Zero terminates shorter chords.
    using Chord = std::array<std::uint16_t, 16>;
    struct Update
    {
        std::uint32_t generation, count;
        Chord chords[maxBindings];
    };
    struct Match
    {
        std::uint32_t generation, action; // Zero acknowledges the filter. Actions are one-based.
    };

    class Matcher
    {
        std::vector<Chord> chords;
        std::set<int> held;

      public:
        bool configure(const Update &update, std::set<int> &allowed)
        {
            if (!update.count || update.count > maxBindings || !update.generation)
                return false;
            for (unsigned i = 0; i < update.count; ++i)
            {
                const auto &chord = update.chords[i];
                if (!chord.front())
                    return false;
                for (auto code : chord)
                {
                    if (!code)
                        break;
                    if (code >= BTN_MISC)
                        return false;
                    allowed.insert(code);
                }
            }
            chords.assign(update.chords, update.chords + update.count);
            held.clear();
            return true;
        }

        unsigned match(const input_event &event)
        {
            if (event.type == EV_SYN && event.code == SYN_DROPPED)
                held.clear();
            if (event.type != EV_KEY)
                return 0;
            if (event.value == 0)
                held.erase(event.code);
            if (event.value != 1 || !held.insert(event.code).second)
                return 0;
            unsigned best = 0;
            std::size_t length = 0;
            for (unsigned i = 0; i < chords.size(); ++i)
            {
                const auto &c = chords[i];
                const auto end = std::find(c.begin(), c.end(), 0);
                const auto size = static_cast<std::size_t>(end - c.begin());
                if (size > length && *(end - 1) == event.code &&
                    std::all_of(c.begin(), end, [&](int key) { return held.count(key); }))
                {
                    length = size;
                    best = i + 1;
                }
            }
            return best;
        }
    };
}
