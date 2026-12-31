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
        // An exact match needs only its ID. Otherwise report all matching
        // bindings so the app can apply its own layout, tab and tie rules.
        std::array<std::uint32_t, maxBindings / 32> subsets{};
        bool includes(unsigned i) const { return subsets[i / 32] & (1u << (i % 32)); }
    };

    class Matcher
    {
        std::vector<Chord> chords;
        std::vector<int> held;
        std::set<int> configured;
        bool listening = false;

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
            listening = false;
            configured = allowed;
            return true;
        }

        bool listenForExtras() const { return listening; }

        template <typename ExtraKeysDown>
        unsigned match(const input_event &event, Match &result, ExtraKeysDown extraKeysDown)
        {
            result.action = 0;
            result.subsets.fill(0);
            if (event.type == EV_SYN && event.code == SYN_DROPPED)
            {
                held.clear();
                listening = false;
            }
            if (event.type != EV_KEY || !event.code || event.code >= BTN_MISC || event.value == 2)
                return 0;
            const bool press = event.value == 1;
            if (configured.count(event.code))
            {
                const auto key = std::find(held.begin(), held.end(), event.code);
                if (press)
                {
                    if (key != held.end())
                        return 0;
                    held.push_back(event.code);
                }
                else if (key != held.end())
                    held.erase(key);
            }
            else if (!listening || !press)
                return 0;
            listening = false;
            unsigned exact = 0;
            for (unsigned i = 0; i < chords.size(); ++i)
            {
                const auto &c = chords[i];
                const auto end = std::find(c.begin(), c.end(), 0);
                if (!std::all_of(c.begin(), end, [&](int code) {
                        return std::find(held.begin(), held.end(), code) != held.end();
                    }))
                    continue;

                // GTK consumes Alt+numpad only on the keypad press.
                if ((c[0] == KEY_LEFTALT || c[0] == KEY_RIGHTALT) && !c[2] &&
                    std::find(keypad.begin(), keypad.end(), c[1]) != keypad.end())
                {
                    if (press && event.code == c[1])
                    {
                        result.subsets.fill(0);
                        listening = true;
                        result.action = i + 1;
                        return result.action;
                    }
                    continue;
                }
                listening = true;
                if (std::equal(c.begin(), end, held.begin(), held.end()))
                    exact = i + 1;
                result.subsets[i / 32] |= 1u << (i % 32);
                result.action = i + 1;
            }
            if (!press)
            {
                result.action = 0;
                return 0;
            }
            // An unbound press always makes this a subset. For a bound
            // press, also check keys held before the filter opened.
            if (exact && configured.count(event.code) && !extraKeysDown())
            {
                result.subsets.fill(0);
                result.action = exact;
            }
            return result.action;
        }
    };
}
