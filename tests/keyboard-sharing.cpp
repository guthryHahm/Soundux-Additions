// Synthetic inputs only. Does not need Polkit or access to a keyboard.
#include "../src/core/hotkeys/linux/shortcut_protocol.hpp"
#include <cassert>

using namespace Soundux::Shortcuts;

int main()
{
    Matcher matcher;
    Update update{};
    std::set<int> allowed;
    assert(!matcher.configure(update, allowed));
    update.generation = 1;
    update.count = maxBindings + 1;
    assert(!matcher.configure(update, allowed));
    update.count = 1;
    update.chords[0] = {BTN_LEFT};
    assert(!matcher.configure(update, allowed));

    constexpr int codes[] = {KEY_LEFTBRACE, KEY_RIGHTBRACE, KEY_F1, KEY_1, KEY_KP1,
                             KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_KP7, KEY_HOME};
    update.count = 0;
    for (int code : codes)
        update.chords[update.count++] = {static_cast<uint16_t>(code)};
    update.chords[update.count++] = {KEY_LEFTALT, KEY_KP1};
    update.chords[update.count++] = {KEY_RIGHTALT, KEY_KP1};
    assert(matcher.configure(update, allowed));
    assert(!allowed.count(KEY_A));
    Match result{};
    bool extraHeld = false;
    auto key = [&](int code, int value) {
        input_event event{};
        event.type = EV_KEY;
        event.code = code;
        event.value = value;
        return matcher.match(event, result, [&] { return extraHeld; });
    };
    unsigned action = 0;
    for (int code : codes)
    {
        assert(allowed.count(code));
        assert(key(code, 1) == ++action);
        assert(!key(code, 2));
        assert(!key(code, 1));
        assert(!key(code, 0));
    }
    assert(!key(KEY_A, 1));
    for (auto alt : {KEY_LEFTALT, KEY_RIGHTALT})
    {
        assert(!key(alt, 1));
        assert(key(KEY_KP1, 1) == ++action);
        assert(!key(KEY_KP1, 0));
        assert(!key(alt, 0));
    }
    // Exact key chooses the first duplicate. A superset must go through
    // the focused matcher's tie-breaking, even if both keys are bound.
    assert(key(KEY_1, 1) == 4 && !result.includes(3));
    assert(matcher.listenForExtras());
    assert(key(KEY_A, 1) == 4 && result.includes(3));
    assert(!key(KEY_A, 2));
    assert(!key(KEY_A, 0));
    assert(key(KEY_F1, 1) && result.includes(2) && result.includes(3));
    assert(!key(KEY_F1, 2));
    assert(!key(KEY_F1, 0));
    assert(key(KEY_LEFTALT, 1) == 4 && result.includes(3));
    assert(!key(KEY_LEFTALT, 0));
    assert(!key(KEY_1, 0));

    assert(!matcher.listenForExtras());
    // The idle filter never delivered the original unbound key press.
    // Holding it across multiple taps must never select the exact binding.
    extraHeld = true;
    for (int tap = 0; tap < 5; ++tap)
    {
        assert(key(KEY_1, 1) == 4 && result.includes(3));
        assert(!key(KEY_1, 0));
        assert(!matcher.listenForExtras());
    }
    extraHeld = false;
    assert(key(KEY_1, 1) == 4 && !result.includes(3));
    assert(!key(KEY_1, 0));
    update.chords[update.count++] = {KEY_1, KEY_F1};
    assert(matcher.configure(update, allowed));
    assert(key(KEY_1, 1) == 4);
    assert(key(KEY_F1, 1) == update.count && !result.includes(update.count - 1));
    assert(!key(KEY_1, 0));
    assert(key(KEY_1, 1) && result.includes(update.count - 1));
    assert(!key(KEY_F1, 0));
    assert(!key(KEY_1, 0));

    ++update.generation;
    update.count = 1;
    update.chords[0] = {KEY_F12};
    allowed.clear();
    assert(matcher.configure(update, allowed));
    assert(allowed == std::set<int>{KEY_F12});
    assert(!key(KEY_F1, 1));
    assert(key(KEY_F12, 1) == 1);
}
